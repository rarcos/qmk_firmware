// Copyright 2026 QMK Community
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * KN85 wireless driver: SN32F248B UART2 (A1 = TX, A0 = RX, 115200 8N1) <-> CH582F UART1.
 *
 * Protocol reverse-engineered from the stock firmware v1.09; see
 * stock_firmware/CH582F_UART_PROTOCOL.md; verified on hardware (2.4 GHz and Bluetooth, 2026-12-06).
 *
 * SN32 -> CH582F: CMD, payload..., CHK   with CHK = (CMD + sum(payload)) & 0xFF
 *   A1 keyboard (8)  A3 consumer (2, LE)  A4 system (1, bitmask)  A8 mouse (5)
 *   91 raw HID (32)  A6 command (1): 11 wired/idle, 30 2.4 GHz, 31..35 BT slot 1..5,
 *                    00 wake the link when it is asleep (sent without retry),
 *                    51 start pairing (stock: long press of Fn+Q/W/E/R in the matching mode)
 *   Every packet must be ACKed by the module with "a\r\n" (resent up to 3 times).
 *
 * CH582F -> SN32: "a\r\n" = ACK, or 3-byte frames TYPE, VALUE, TYPE+VALUE, which the SN32 ACKs:
 *   5A vv  host LED state (vv < 8) / 2.4 GHz link up     5C vv  battery (inferred)
 *   5B 31 pairing started   5B 32 connected   5B 33 not connected / link down (asleep)
 *   5B 34 mode change done  5B 22 status sent ~2 s after any command (not pairing)
 *   5B 42 ready (no ACK)    5B 43 ignored     (31..34 and 22 confirmed on hardware)
 *   Frames starting with 0x81 are 34-byte vendor-driver frames from the 2.4 GHz receiver (ignored).
 */

#include "kn85.h"
#include <hal.h>
#include "bluetooth.h"
#include "connection.h"
#include "usb_main.h"

#ifndef KN85_WIRELESS_ACK_TIMEOUT_MS
#    define KN85_WIRELESS_ACK_TIMEOUT_MS 10
#endif
#ifndef KN85_WIRELESS_RETRIES
#    define KN85_WIRELESS_RETRIES 3
#endif
#ifndef KN85_WIRELESS_WAKE_INTERVAL_MS
#    define KN85_WIRELESS_WAKE_INTERVAL_MS 100
#endif
#ifndef KN85_WIRELESS_RGB_IDLE_MS
#    define KN85_WIRELESS_RGB_IDLE_MS (5 * 60 * 1000UL) // RGB off after 5 min idle on wireless
#endif
#ifndef KN85_WIRELESS_STARTUP_MS
#    define KN85_WIRELESS_STARTUP_MS 200 // give the CH582F time to boot before the first packet
#endif
#define KN85_MODE_DEBOUNCE_MS 20

#define WL_SD SD2
#define WL_MODE_BT_PIN A7  // low = Bluetooth
#define WL_MODE_2G4_PIN A6 // low = 2.4 GHz, both high = wired

#define PKT_MAX 10 // A1 keyboard (CMD + 8 + CHK) is the largest queued packet; NKRO is not used
#define FIFO_LEN 8

typedef struct {
    uint8_t len;
    uint8_t data[PKT_MAX];
} wl_packet_t;

static const SerialConfig wl_serial_config = {
    115200, UART_WordLength_8b, UART_StopBits_One, UART_Parity_None, (UART_FIFO_Enable | UART_RxFIFOThreshold_1), UART_AutoBaudControl_None, UART_Oversample_16, UART_FullDuplexEnable,
};

static kn85_mode_t mode          = KN85_MODE_WIRED;
static kn85_mode_t mode_pending  = KN85_MODE_WIRED;
static uint16_t    mode_timer    = 0;
static uint8_t     bt_slot       = 0;
static bool        link_asleep   = false;
static bool        connected     = false;
static bool        pairing       = false;
static uint16_t    select_time   = 0; // channel selected (connecting indicator)
static uint16_t    connect_time  = 0; // link came up (connected indicator)
static bool        selecting     = false;
static uint16_t    pair_time     = 0;
static bool        just_connected = false;
static uint8_t     host_leds     = 0;
static uint8_t     battery       = 0;
static bool        battery_low   = false; // 5B 21 (set while unplugged) .. 5B 23 / charger plugged in
static bool        initialised   = false;
static bool        tx_enabled    = false;
static uint16_t    init_time;

static wl_packet_t fifo[FIFO_LEN];
static uint8_t     fifo_head = 0, fifo_count = 0;
static bool        in_flight = false;
static uint8_t     retries_left;
static uint16_t    sent_at;
static uint16_t    wake_at;

static uint8_t  rx[3];
static uint8_t  rx_len  = 0;
static uint8_t  rx_skip = 0;

/* ------------------------------------------------------------------------- */
/* UART                                                                      */

#ifdef CONSOLE_ENABLE
static uint16_t dbg_overrun, dbg_framing, dbg_stray, dbg_frames, dbg_acks, dbg_retries;
#    define DBG(x) (x)
#else
#    define DBG(x)
#endif

static bool uart_write(const uint8_t *data, uint8_t len) {
    osalSysLock();
    size_t room = oqGetEmptyI(&WL_SD.oqueue);
    osalSysUnlock();
    if (room < len) {
        return false; // never write half a frame
    }
    sdWriteTimeout(&WL_SD, data, len, TIME_IMMEDIATE);
    return true;
}

static void send_ack(void) {
    static const uint8_t ack[] = {'a', '\r', '\n'};
    uart_write(ack, sizeof(ack));
}

/* ------------------------------------------------------------------------- */
/* Packet queue with ACK / retry                                             */

static void queue_packet(uint8_t cmd, const uint8_t *payload, uint8_t len) {
    if (!initialised || len + 2 > PKT_MAX) {
        return;
    }

    wl_packet_t pkt;
    uint8_t     sum = cmd;
    pkt.data[0]     = cmd;
    for (uint8_t i = 0; i < len; i++) {
        pkt.data[1 + i] = payload[i];
        sum += payload[i];
    }
    pkt.data[1 + len] = sum;
    pkt.len           = len + 2;

    // While the link is asleep only the newest state of each report type matters
    // (the stock firmware behaves the same way): replace a queued packet of the same type.
    if (link_asleep) {
        for (uint8_t i = in_flight ? 1 : 0; i < fifo_count; i++) {
            wl_packet_t *q = &fifo[(fifo_head + i) % FIFO_LEN];
            if (q->data[0] == cmd) {
                *q = pkt;
                return;
            }
        }
    }

    if (fifo_count == FIFO_LEN) {
        // Full: drop the oldest packet that is not on the wire.
        uint8_t drop = in_flight ? 1 : 0;
        for (uint8_t i = drop; i + 1 < fifo_count; i++) {
            fifo[(fifo_head + i) % FIFO_LEN] = fifo[(fifo_head + i + 1) % FIFO_LEN];
        }
        fifo_count--;
    }
    fifo[(fifo_head + fifo_count) % FIFO_LEN] = pkt;
    fifo_count++;
}

static void pop_head(void) {
    if (fifo_count) {
        fifo_head = (fifo_head + 1) % FIFO_LEN;
        fifo_count--;
    }
    in_flight = false;
}

static void tx_task(void) {
    if (!tx_enabled) {
        if (timer_elapsed(init_time) < KN85_WIRELESS_STARTUP_MS) {
            return;
        }
        tx_enabled = true;
    }

    if (in_flight && timer_elapsed(sent_at) >= KN85_WIRELESS_ACK_TIMEOUT_MS) {
        if (retries_left) {
            wl_packet_t *p = &fifo[fifo_head];
            if (uart_write(p->data, p->len)) {
                retries_left--;
                DBG(dbg_retries++);
                sent_at = timer_read();
            }
        } else {
            pop_head(); // give up on this packet
        }
    }

    if (!in_flight && fifo_count) {
        if (link_asleep) {
            if (timer_elapsed(wake_at) >= KN85_WIRELESS_WAKE_INTERVAL_MS) {
                static const uint8_t wake[] = {0xA6, 0x00, 0xA6};
                uart_write(wake, sizeof(wake));
                wake_at = timer_read();
            }
        } else {
            wl_packet_t *p = &fifo[fifo_head];
            if (uart_write(p->data, p->len)) {
                in_flight    = true;
                retries_left = KN85_WIRELESS_RETRIES;
                sent_at      = timer_read();
            }
        }
    }
}

static void channel_selected(void) {
    selecting      = true;
    just_connected = false;
    select_time    = timer_read();
}

static void send_command(uint8_t value) {
    dprintf("kn85 tx A6 %02X t=%u\n", value, timer_read());
    queue_packet(0xA6, &value, 1);
}

/* ------------------------------------------------------------------------- */
/* Receive path                                                              */

static void on_ack(void) {
    DBG(dbg_acks++);
    link_asleep = false;
    if (in_flight) {
        pop_head();
    }
}

static void on_status(uint8_t type, uint8_t value) {
    DBG(dbg_frames++);
    if (type == 0x5B && value == 0x42) { // module ready
        link_asleep = false;
        return;
    }
    if (type == 0x5B && value == 0x43) {
        return;
    }

    send_ack();

    switch (type) {
        case 0x5A:
            if (value < 8) {
                host_leds = value;
            }
            if (mode == KN85_MODE_2G4 && !connected) {
                connected      = true;
                selecting      = false;
                just_connected = true;
                connect_time   = timer_read();
            }
            break;
        case 0x5C:
            battery = value;
            break;
        case 0x5B:
            // Observed on the module (2026-12-06 log): 31 pairing started, 32 connected,
            // 33 not connected / link down, 34 mode change done, 22 sent ~2 s after any command.
            // From the stock firmware: 21 low battery, 23 battery normal again.
            switch (value) {
                case 0x31:
                    if (!pairing) pair_time = timer_read();
                    pairing   = true;
                    connected = false;
                    selecting = false;
                    break;
                case 0x32:
                    if (!connected) {
                        just_connected = true;
                        connect_time   = timer_read();
                    }
                    selecting   = false;
                    pairing     = false;
                    connected   = true;
                    link_asleep = false;
                    break;
                case 0x33:
                    connected   = false;
                    pairing     = false;
                    link_asleep = true;
                    host_leds   = 0;
                    break;
                case 0x21: // low battery (stock fw @0x45a2 only honours it while unplugged)
                    if (!kn85_charger_connected()) battery_low = true;
                    break;
                case 0x23: // battery back to normal
                    battery_low = false;
                    break;
        }
            break;
    }
}

static void rx_byte(uint8_t b) {
    tx_enabled = true; // the module is alive
    if (rx_skip) {
        rx_skip--;
        return;
    }
    if (rx_len == 0) {
        if (b == 0x81) {
            rx_skip = 33; // vendor-driver frame from the receiver: 0x81 + 32 data + checksum
            dprintf("kn85 rx 81 frame\n");
            return;
        }
        if (b != 0x61 && b != 0x5A && b != 0x5B && b != 0x5C) {
            DBG(dbg_stray++);
            return;
        }
    }
    rx[rx_len++] = b;
    if (rx_len < 3) {
        return;
    }

    if (rx[0] == 0x61 && rx[1] == '\r' && rx[2] == '\n') {
        on_ack();
    } else if (rx[0] != 0x61 && (uint8_t)(rx[0] + rx[1]) == rx[2]) {
        on_status(rx[0], rx[1]);
    } else {
        // Not a frame: drop the first byte and resynchronise on the rest.
        uint8_t b1 = rx[1], b2 = rx[2];
        rx_len     = 0;
        rx_byte(b1);
        rx_byte(b2);
        return;
    }
    rx_len = 0;
}

#ifdef CONSOLE_ENABLE
static uint16_t dbg_print_timer;
void            kn85_wireless_debug_set_uart_priority(uint8_t prio) {
    NVIC_SetPriority(SN32_UART2_NUMBER, prio);
    dprintf("kn85 dbg: UART2 IRQ priority -> %u (counters reset)\n", prio);
    dbg_overrun = dbg_framing = dbg_stray = dbg_frames = dbg_acks = dbg_retries = 0;
}
static event_listener_t dbg_listener;
static void dbg_stats(void) {
    static bool registered = false;
    if (!registered) {
        registered = true;
        chEvtRegisterMaskWithFlags(chnGetEventSource(&WL_SD), &dbg_listener, EVENT_MASK(0), (eventflags_t)-1);
    }
    eventflags_t f = chEvtGetAndClearFlags(&dbg_listener);
    if (f & SD_OVERRUN_ERROR) dbg_overrun++;
    if (f & (SD_FRAMING_ERROR | SD_PARITY_ERROR | SD_NOISE_ERROR | SD_BREAK_DETECTED)) dbg_framing++;
    if (timer_elapsed(dbg_print_timer) > 10000) {
        dbg_print_timer = timer_read();
        dprintf("kn85 dbg: frames %u acks %u retries %u stray %u overrun %u framing %u\n", dbg_frames, dbg_acks, dbg_retries, dbg_stray, dbg_overrun, dbg_framing);
    }
}
#endif

static void rx_task(void) {
#ifdef CONSOLE_ENABLE
    dbg_stats();
#endif
    msg_t c;
    while ((c = sdGetTimeout(&WL_SD, TIME_IMMEDIATE)) >= 0) {
        rx_byte((uint8_t)c);
    }
}

/* ------------------------------------------------------------------------- */
/* Mode switch                                                               */

static kn85_mode_t read_mode_switch(void) {
    if (!gpio_read_pin(WL_MODE_BT_PIN)) return KN85_MODE_BT;
    if (!gpio_read_pin(WL_MODE_2G4_PIN)) return KN85_MODE_2G4;
    return KN85_MODE_WIRED;
}

static void apply_mode(kn85_mode_t m) {
    last_matrix_activity_trigger(); // moving the mode switch counts as activity (lights back on, no sleep)
    dprintf("kn85: mode %u\n", m);
    mode        = m;
    connected   = false;
    pairing     = false;
    link_asleep = false;
    host_leds   = 0;

    switch (m) {
        case KN85_MODE_BT:
            channel_selected();
            send_command(0x31 + bt_slot);
            connection_set_host_noeeprom(CONNECTION_HOST_BLUETOOTH);
            break;
        case KN85_MODE_2G4:
            channel_selected();
            send_command(0x30);
            connection_set_host_noeeprom(CONNECTION_HOST_BLUETOOTH);
            break;
        default:
            selecting      = false;
            just_connected = false;
            send_command(0x11);
            connection_set_host_noeeprom(CONNECTION_HOST_USB);
            break;
    }
}

static void mode_task(void) {
    kn85_mode_t raw = read_mode_switch();
    if (raw != mode_pending) {
        mode_pending = raw;
        mode_timer   = timer_read();
    } else if (raw != mode && timer_elapsed(mode_timer) >= KN85_MODE_DEBOUNCE_MS) {
        apply_mode(raw);
    }
}

/* ------------------------------------------------------------------------- */
/* QMK bluetooth driver hooks                                                */

void bluetooth_init(void) {
    gpio_set_pin_input_high(WL_MODE_BT_PIN);
    gpio_set_pin_input_high(WL_MODE_2G4_PIN);

    bt_slot = eeconfig_read_kb() & 0xFF;
    if (bt_slot > 2) {
        bt_slot = 0;
    }

    sdStart(&WL_SD, &wl_serial_config);
    init_time   = timer_read();
    initialised = true;

    wait_ms(1); // let the pull-ups settle
    mode_pending = read_mode_switch();
    apply_mode(mode_pending);
}

void bluetooth_task(void) {
    if (!initialised) return;
    rx_task();
    mode_task();
    tx_task();
}

bool bluetooth_is_connected(void) {
    return mode != KN85_MODE_WIRED;
}

bool bluetooth_can_send_nkro(void) {
    return false; // the module's NKRO (A2) layout is unknown; use 6KRO over the air
}

uint8_t bluetooth_keyboard_leds(void) {
    return host_leds;
}

void bluetooth_send_keyboard(report_keyboard_t *report) {
    uint8_t p[8] = {report->mods, 0};
    for (uint8_t i = 0; i < 6; i++) {
        p[2 + i] = report->keys[i];
    }
    queue_packet(0xA1, p, sizeof(p));
}

void bluetooth_send_nkro(report_nkro_t *report) {
    (void)report; // not used: bluetooth_can_send_nkro() returns false
}

void bluetooth_send_mouse(report_mouse_t *report) {
    uint8_t p[5] = {report->buttons, (uint8_t)report->x, (uint8_t)report->y, (uint8_t)report->v, (uint8_t)report->h};
    queue_packet(0xA8, p, sizeof(p));
}

void bluetooth_send_consumer(uint16_t usage) {
    uint8_t p[2] = {usage & 0xFF, usage >> 8};
    queue_packet(0xA3, p, sizeof(p));
}

void bluetooth_send_system(uint16_t usage) {
    // Stock system-control report is a bitmask: bit0 power down, bit1 sleep, bit2 wake up.
    uint8_t bits = (usage >= 0x81 && usage <= 0x83) ? (1 << (usage - 0x81)) : 0;
    queue_packet(0xA4, &bits, 1);
}

void bluetooth_send_raw_hid(uint8_t *data, uint8_t length) {
    // 0x91 + 32 bytes + checksum; too big for the queue, sent once without retry.
    if (!tx_enabled || link_asleep) return;
    uint8_t pkt[34] = {0x91};
    uint8_t sum     = 0x91;
    for (uint8_t i = 0; i < 32; i++) {
        pkt[1 + i] = i < length ? data[i] : 0;
        sum += pkt[1 + i];
    }
    pkt[33] = sum;
    uart_write(pkt, sizeof(pkt));
}

/* ------------------------------------------------------------------------- */
/* Keyboard-level helpers                                                    */

kn85_mode_t kn85_wireless_mode(void) {
    return mode;
}
bool kn85_wireless_connected(void) {
    return connected;
}
bool kn85_wireless_pairing(void) {
    return pairing;
}
#ifndef KN85_WIRELESS_CONNECTING_MS
#    define KN85_WIRELESS_CONNECTING_MS 30000 // give up blinking if the link never reports up
#endif
#ifndef KN85_WIRELESS_PAIRING_MS
#    define KN85_WIRELESS_PAIRING_MS 60000
#endif
#ifndef KN85_WIRELESS_CONNECTED_MS
#    define KN85_WIRELESS_CONNECTED_MS 2000
#endif

kn85_indicator_t kn85_wireless_indicator(void) {
    if (mode == KN85_MODE_WIRED) return KN85_IND_NONE;
    if (pairing) {
        if (timer_elapsed(pair_time) < KN85_WIRELESS_PAIRING_MS) return KN85_IND_PAIRING;
        pairing = false;
    }
    if (selecting) {
        if (timer_elapsed(select_time) < KN85_WIRELESS_CONNECTING_MS) return KN85_IND_CONNECTING;
        selecting = false;
    }
    if (just_connected) {
        if (timer_elapsed(connect_time) < KN85_WIRELESS_CONNECTED_MS) return KN85_IND_CONNECTED;
        just_connected = false;
    }
    return KN85_IND_NONE;
}

uint8_t kn85_wireless_bt_slot(void) {
    return bt_slot;
}
uint8_t kn85_wireless_battery(void) {
    return battery;
}
bool kn85_wireless_battery_low(void) {
    return battery_low;
}
void kn85_wireless_clear_battery_low(void) {
    battery_low = false;
}

#ifndef KN85_WIRELESS_PAIR_HOLD_MS
#    define KN85_WIRELESS_PAIR_HOLD_MS 3000
#endif

static uint16_t pair_keycode = 0; // wireless key being held, 0 = none
static uint16_t pair_timer;

bool kn85_wireless_process_record(uint16_t keycode, keyrecord_t *record) {
    switch (keycode) {
        case KN_2G4:
            if (record->event.pressed && mode == KN85_MODE_2G4) {
                connected = false;
                channel_selected();
                send_command(0x30);
            }
            break;
        case KN_BT1 ... KN_BT3:
            if (record->event.pressed && mode == KN85_MODE_BT) {
                bt_slot = keycode - KN_BT1;
                eeconfig_update_kb((eeconfig_read_kb() & ~0xFFUL) | bt_slot);
                connected = false;
                channel_selected();
                send_command(0x31 + bt_slot);
            }
            break;
        default:
            return true;
    }
    // A long press starts pairing, like the stock firmware (A6 51 after the hold).
    if (record->event.pressed) {
        bool active  = (keycode == KN_2G4) ? mode == KN85_MODE_2G4 : mode == KN85_MODE_BT;
        pair_keycode = active ? keycode : 0;
        pair_timer   = timer_read();
    } else if (keycode == pair_keycode) {
        pair_keycode = 0;
    }
    return false;
}

static void pair_hold_task(void) {
    if (pair_keycode && timer_elapsed(pair_timer) > KN85_WIRELESS_PAIR_HOLD_MS) {
        pair_keycode = 0;
        if (mode != KN85_MODE_WIRED) {
            connected = false;
            selecting = false;
            pairing   = true;
            pair_time = timer_read();
            send_command(0x51);
        }
    }
}

void kn85_wireless_housekeeping(void) {
    pair_hold_task();
#ifdef RGB_MATRIX_ENABLE
    // Battery saving on wireless, and the USB-suspend handling that BLUETOOTH_ENABLE
    // (NO_USB_STARTUP_CHECK) otherwise turns off in wired mode.
    static bool rgb_off = false;
    bool        off;
    if (mode == KN85_MODE_WIRED) {
        off = USB_DRIVER.state == USB_SUSPENDED;
    } else {
        off = last_input_activity_elapsed() > KN85_WIRELESS_RGB_IDLE_MS;
    }
    if (off != rgb_off) {
        rgb_off = off;
        rgb_matrix_set_suspend_state(off);
    }
#endif
}
