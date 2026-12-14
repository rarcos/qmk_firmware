// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* Where reports go: USB, 2.4 GHz with the stock dongle (36b0:3002, the link
 * in gmk68_2p4g_link.c) or Bluetooth LE (gmk68_ble.c), each built when
 * enabled (post_rules.mk); the protocols and how they were found are in
 * wireless.md.
 *
 * Modes:
 *  - Auto (at start-up): USB while a host has configured the keyboard;
 *    otherwise the last wireless mode chosen (2.4 GHz, or a Bluetooth slot;
 *    kept in EEPROM in builds with Bluetooth): when no USB host shows up
 *    within GMK68_WIRELESS_AUTO_DELAY_MS of start-up (on battery), or when
 *    USB is suspended and a key press doesn't wake it (unplugged while
 *    running), until a USB host configures the keyboard again.
 *  - USB only, 2.4 GHz only, Bluetooth only (also with USB connected).
 *
 * Keys (the Fn keys work whatever the keymap has there; define
 * GMK68_WIRELESS_NO_FN_KEYS to leave them to the keymap). Held for 3 s, a
 * wireless key pairs, as on the stock firmware:
 *  - Fn + Q / W / E: Bluetooth slot 1 / 2 / 3. Held: the slot pairs with a
 *    new host (its old host is forgotten once the new one bonds).
 *  - Fn + R: 2.4 GHz. Held: pairing; then plug in (or replug) the dongle.
 *  - Fn + T: auto.
 *  - OU_AUTO, OU_USB, OU_2P4G, OU_BT, OU_NEXT, OU_PREV: the modes.
 *  - BT_PRF1-3, BT_NEXT, BT_PREV: Bluetooth slots.
 *  - QK_KB_0 (VIA: 0x7E00): pair the current wireless mode.
 *  - BT_UNPR: forget the current wireless mode's host or dongle.
 *
 * The LED of the mode's key (R, or the slot's Q / W / E) shows the link
 * while the lighting is on: blue blinking slowly while looking for the
 * dongle or host, solid for 2 s once connected, blinking fast while pairing,
 * red blinking with nothing paired, solid red if the radio can't start,
 * white blinking while it starts. */

#include "quantum.h"
#include "usb_main.h"
#include "suspend.h"
#include "gmk68_wireless.h"
#include "gmk68_power.h"
#ifdef GMK68_2P4G_ENABLE
#    include "gmk68_2p4g_link.h"
#endif
#ifdef GMK68_BLE_ENABLE
#    include "gmk68_ble.h"
#endif
#if defined(GMK68_2P4G_ENABLE) && defined(GMK68_BLE_ENABLE)
#    include "eeprom.h"
#    include "nvm_eeconfig.h"
#    include "nvm_eeprom_eeconfig_internal.h"
#endif
#include "gmk68_store.h"

#ifndef GMK68_WIRELESS_AUTO_DELAY_MS
#    define GMK68_WIRELESS_AUTO_DELAY_MS 5000
#endif
#ifndef GMK68_WIRELESS_PAIR_HOLD_MS
#    define GMK68_WIRELESS_PAIR_HOLD_MS 3000
#endif
/* Auto: how long a suspended USB host may take to wake up after a key
 * press before the keyboard counts as unplugged. */
#ifndef GMK68_WIRELESS_UNPLUG_MS
#    define GMK68_WIRELESS_UNPLUG_MS 2000
#endif
#ifndef GMK68_WIRELESS_FN_LAYER
#    define GMK68_WIRELESS_FN_LAYER 1
#endif
#define KEY_ROW 1
#define KEY_COL_BT1 1 /* Q, W, E */
#define KEY_COL_R 4
#define KEY_COL_T 5

#ifndef USB_GETSTATUS_REMOTE_WAKEUP_ENABLED
#    define USB_GETSTATUS_REMOTE_WAKEUP_ENABLED (2U)
#endif

typedef enum { MODE_AUTO, MODE_USB, MODE_2P4G, MODE_BT } mode_t_;
typedef enum { T_USB, T_2P4G, T_BT } transport_t;

static mode_t_        mode = MODE_AUTO;
static uint8_t        wireless; /* GMK68_WIRELESS_2P4G or GMK68_WIRELESS_BT(slot) */
static bool           latched;  /* auto: USB looked unplugged */
static bool           usb_seen; /* a USB host configured the keyboard since start-up */
static transport_t    active = T_USB;
static host_driver_t *usb_driver;
static uint32_t       boot_time;
static uint32_t       connected_since;
static bool           was_connected;
static bool           radio_sleep;   /* gmk68_wireless_set_sleep() */
static int8_t         held_col = -1; /* a wireless key held on the Fn layer */
static bool           held_fired;
static uint32_t       held_since;

#if defined(GMK68_2P4G_ENABLE) && defined(GMK68_BLE_ENABLE)
#    define HAVE_BOTH
#endif

static bool wireless_is_bt(void) {
#if defined(HAVE_BOTH)
    return wireless != GMK68_WIRELESS_2P4G;
#elif defined(GMK68_BLE_ENABLE)
    return true;
#else
    return false;
#endif
}

/*===========================================================================*/
/* Storage.                                                                  */
/*===========================================================================*/

#if defined(GMK68_2P4G_ENABLE) && defined(GMK68_BLE_ENABLE)
/* QMK sets up the datablock when it isn't valid: a build without it kept
 * the dongle's address in the keyboard word the datablock's version takes
 * over, so carry it over. */
void eeconfig_init_kb_datablock(void) {
    uint32_t old = eeprom_read_dword(EECONFIG_KEYBOARD);

    nvm_eeconfig_init_kb_datablock();
    if (old != 0U && old != 0xffffffffU) {
        eeconfig_update_kb_datablock(&old, offsetof(gmk68_store_t, bond_2p4g), sizeof old);
    }
}
#endif

#if defined(GMK68_2P4G_ENABLE) && defined(GMK68_BLE_ENABLE)
static uint32_t load_bond_2p4g(void) {
    uint32_t v = 0;

    eeconfig_read_kb_datablock(&v, offsetof(gmk68_store_t, bond_2p4g), sizeof v);
    return v;
}

static void save_bond_2p4g(uint32_t v) {
    eeconfig_update_kb_datablock(&v, offsetof(gmk68_store_t, bond_2p4g), sizeof v);
}
#elif defined(GMK68_2P4G_ENABLE)
static uint32_t load_bond_2p4g(void) {
    return eeconfig_read_kb();
}

static void save_bond_2p4g(uint32_t v) {
    eeconfig_update_kb(v);
}
#endif

#ifdef GMK68_BLE_ENABLE
static void load_wireless(void) {
    eeconfig_read_kb_datablock(&wireless, offsetof(gmk68_store_t, wireless), sizeof wireless);
#    ifndef GMK68_2P4G_ENABLE
    if (wireless == GMK68_WIRELESS_2P4G) {
        wireless = GMK68_WIRELESS_BT(0);
    }
#    endif
    if (wireless > GMK68_WIRELESS_BT(GMK68_BLE_SLOTS - 1)) {
        wireless = GMK68_WIRELESS_2P4G;
    }
}

static void save_wireless(void) {
    eeconfig_update_kb_datablock(&wireless, offsetof(gmk68_store_t, wireless), sizeof wireless);
}
#else
static void load_wireless(void) {
    wireless = GMK68_WIRELESS_2P4G;
}

static void save_wireless(void) {}
#endif

/*===========================================================================*/
/* Host drivers.                                                             */
/*===========================================================================*/

static uint8_t clamp8(int32_t v) {
    if (v > 127) {
        v = 127;
    } else if (v < -127) {
        v = -127;
    }
    return (uint8_t)(int8_t)v;
}

static void report_keyboard_bytes(const report_keyboard_t *report, uint8_t b[8]) {
    b[0] = report->mods;
    b[1] = 0;
    memcpy(&b[2], report->keys, 6);
}

/* NKRO reports go as 6-key reports (the boot format both links take). */
static void report_nkro_bytes(const report_nkro_t *report, uint8_t b[8]) {
    uint8_t n = 0;

    memset(b, 0, 8);
    b[0] = report->mods;
    for (uint16_t code = 0; code < NKRO_REPORT_BITS * 8 && n < 6; code++) {
        if (report->bits[code >> 3] & (1 << (code & 7))) {
            b[2 + n++] = (uint8_t)code;
        }
    }
}

static void report_mouse_bytes(const report_mouse_t *report, uint8_t b[5]) {
    b[0] = report->buttons;
    b[1] = clamp8(report->x);
    b[2] = clamp8(report->y);
    b[3] = clamp8(report->v);
    b[4] = clamp8(report->h);
}

#ifdef RAW_ENABLE
/* VIA over a wireless link isn't supported: replies go to USB, where the
 * requests come from. */
static void drv_send_raw_hid(uint8_t *data, uint8_t length) {
    if (usb_driver != NULL && usb_driver->send_raw_hid != NULL) {
        usb_driver->send_raw_hid(data, length);
    }
}
#endif

#ifdef GMK68_2P4G_ENABLE
static uint8_t drv2_keyboard_leds(void) {
    return gmk68_link_leds();
}

static void drv2_send_keyboard(report_keyboard_t *report) {
    uint8_t b[8];

    report_keyboard_bytes(report, b);
    gmk68_link_send(GMK68_LINK_KEYBOARD, b, sizeof b);
}

/* The dongle has an NKRO report too (type 0c, report ID 6 on its interface
 * 2), not tried: define GMK68_2P4G_NKRO to send NKRO reports as they are. */
static void drv2_send_nkro(report_nkro_t *report) {
#    ifdef GMK68_2P4G_NKRO
    uint8_t b[1 + NKRO_REPORT_BITS];

    b[0] = report->mods;
    memcpy(&b[1], report->bits, NKRO_REPORT_BITS);
    gmk68_link_send(GMK68_LINK_NKRO, b, sizeof b);
#    else
    uint8_t b[8];

    report_nkro_bytes(report, b);
    gmk68_link_send(GMK68_LINK_KEYBOARD, b, sizeof b);
#    endif
}

static void drv2_send_mouse(report_mouse_t *report) {
    uint8_t b[5];

    report_mouse_bytes(report, b);
    gmk68_link_send(GMK68_LINK_MOUSE, b, sizeof b);
}

static void drv2_send_extra(report_extra_t *report) {
    uint8_t b[2] = {(uint8_t)(report->usage & 0xff), (uint8_t)(report->usage >> 8)};

    gmk68_link_send(report->report_id == REPORT_ID_SYSTEM ? GMK68_LINK_SYSTEM : GMK68_LINK_CONSUMER, b, sizeof b);
}

static host_driver_t driver_2p4g = {
    .keyboard_leds = drv2_keyboard_leds,
    .send_keyboard = drv2_send_keyboard,
    .send_nkro     = drv2_send_nkro,
    .send_mouse    = drv2_send_mouse,
    .send_extra    = drv2_send_extra,
#    ifdef RAW_ENABLE
    .send_raw_hid = drv_send_raw_hid,
#    endif
};
#endif

#ifdef GMK68_BLE_ENABLE
static uint8_t drvb_keyboard_leds(void) {
    return gmk68_ble_leds();
}

static void drvb_send_keyboard(report_keyboard_t *report) {
    uint8_t b[8];

    report_keyboard_bytes(report, b);
    gmk68_ble_send(GMK68_BLE_KEYBOARD, b, sizeof b);
}

static void drvb_send_nkro(report_nkro_t *report) {
    uint8_t b[8];

    report_nkro_bytes(report, b);
    gmk68_ble_send(GMK68_BLE_KEYBOARD, b, sizeof b);
}

static void drvb_send_mouse(report_mouse_t *report) {
    uint8_t b[5];

    report_mouse_bytes(report, b);
    gmk68_ble_send(GMK68_BLE_MOUSE, b, sizeof b);
}

static void drvb_send_extra(report_extra_t *report) {
    uint8_t b[2] = {(uint8_t)(report->usage & 0xff), (uint8_t)(report->usage >> 8)};

    gmk68_ble_send(report->report_id == REPORT_ID_SYSTEM ? GMK68_BLE_SYSTEM : GMK68_BLE_CONSUMER, b, sizeof b);
}

static host_driver_t driver_ble = {
    .keyboard_leds = drvb_keyboard_leds,
    .send_keyboard = drvb_send_keyboard,
    .send_nkro     = drvb_send_nkro,
    .send_mouse    = drvb_send_mouse,
    .send_extra    = drvb_send_extra,
#    ifdef RAW_ENABLE
    .send_raw_hid = drv_send_raw_hid,
#    endif
};
#endif

/*===========================================================================*/
/* Where reports go.                                                         */
/*===========================================================================*/

static transport_t wireless_transport(void) {
    return wireless_is_bt() ? T_BT : T_2P4G;
}

static transport_t want_transport(void) {
    usbstate_t usb = USB_DRIVER.state;

    switch (mode) {
        case MODE_USB:
            return T_USB;
        case MODE_2P4G:
            return T_2P4G;
        case MODE_BT:
            return T_BT;
        default:
            if (usb == USB_ACTIVE) {
                return T_USB;
            }
            if (latched) {
                return wireless_transport();
            }
            /* Suspended after a host had configured the keyboard, cable in:
             * a sleeping host (or one that is gone, see usb_suspend()).
             * Without a host the bus may look suspended too: that is no
             * host. */
            if (usb == USB_SUSPENDED && usb_seen && gmk68_power_vbus()) {
                return T_USB;
            }
            return timer_elapsed32(boot_time) >= GMK68_WIRELESS_AUTO_DELAY_MS ? wireless_transport() : T_USB;
    }
}

static void set_transport(transport_t t) {
    host_driver_t *d = usb_driver;

    if (t == active) {
        return;
    }
    /* Release everything on the host being left. */
    clear_keyboard();
    if (active == T_USB) {
        usb_driver = host_get_driver();
    }
#ifdef GMK68_2P4G_ENABLE
    if (t == T_2P4G) {
        d = &driver_2p4g;
    }
#endif
#ifdef GMK68_BLE_ENABLE
    if (t == T_BT) {
        d = &driver_ble;
    }
#endif
    host_set_driver(d);
    active = t;
}

/* 2.4 GHz and Bluetooth share the radio: each starts once the other has let
 * it go. */
static void update_radios(void) {
#ifdef GMK68_2P4G_ENABLE
    static bool link_on;
    bool        want_link = active == T_2P4G && !radio_sleep;
#endif
#ifdef GMK68_BLE_ENABLE
    static bool ble_on;
    bool        want_ble = active == T_BT;
#endif

#ifdef GMK68_2P4G_ENABLE
#    ifdef GMK68_BLE_ENABLE
    want_link = want_link && gmk68_ble_idle();
    want_ble  = want_ble && gmk68_link_state() == GMK68_LINK_OFF && !link_on;
#    endif
    if (want_link != link_on) {
        link_on = want_link;
        gmk68_link_enable(want_link);
    }
#endif
#ifdef GMK68_BLE_ENABLE
    if (want_ble != ble_on) {
        ble_on = want_ble;
        gmk68_ble_enable(want_ble);
    }
#endif
}

/* QMK's USB suspend loop (NO_USB_STARTUP_CHECK is set in wireless builds,
 * so that it doesn't run while reports go elsewhere), with two changes:
 *  - It runs with the cable in only (VBUS, GP30), and ends when it's pulled.
 *    Without it, a remote wake-up still marks the bus active (the USB
 *    driver doesn't wait for the host), the bus suspends again, and every
 *    key press would turn the lights on and off.
 *  - In auto mode, a key press that doesn't wake the host (no remote
 *    wake-up, or no wake-up within GMK68_WIRELESS_UNPLUG_MS) counts as no
 *    host and moves to wireless: a charger, or a host that is off. */
static void usb_suspend(void) {
    bool     tried    = false;
    uint32_t tried_at = 0;

    while (USB_DRIVER.state == USB_SUSPENDED) {
        if (!gmk68_power_vbus()) {
            suspend_wakeup_init();
            return;
        }
        suspend_power_down();
        if (!suspend_wakeup_condition()) {
            continue;
        }
        if ((USB_DRIVER.status & USB_GETSTATUS_REMOTE_WAKEUP_ENABLED) && (mode == MODE_USB || !tried)) {
            usbWakeupHost(&USB_DRIVER);
            tried    = true;
            tried_at = timer_read32();
#if USB_SUSPEND_WAKEUP_DELAY > 0
            wait_ms(USB_SUSPEND_WAKEUP_DELAY);
            update_matrix_state_after_wakeup();
#endif
        } else if (mode == MODE_AUTO && (!tried || timer_elapsed32(tried_at) >= GMK68_WIRELESS_UNPLUG_MS)) {
            latched = true;
            suspend_wakeup_init();
            return;
        }
    }
}

static void select_mode(mode_t_ m) {
    mode    = m;
    latched = false;
}

static void choose_wireless(uint8_t w) {
    if (w != wireless) {
        wireless = w;
        save_wireless();
    }
}

static void select_2p4g(void) {
#ifdef GMK68_2P4G_ENABLE
    choose_wireless(GMK68_WIRELESS_2P4G);
    select_mode(MODE_2P4G);
#endif
}

static void select_bt(uint8_t slot) {
#ifdef GMK68_BLE_ENABLE
    if (slot >= GMK68_BLE_SLOTS) {
        return;
    }
    choose_wireless(GMK68_WIRELESS_BT(slot));
    gmk68_ble_select(slot);
    select_mode(MODE_BT);
#else
    (void)slot;
#endif
}

static uint8_t current_slot(void) {
#ifdef GMK68_BLE_ENABLE
    return gmk68_ble_slot();
#else
    return 0;
#endif
}

static void pair_2p4g(void) {
#ifdef GMK68_2P4G_ENABLE
    select_2p4g();
    gmk68_link_pair();
#endif
}

static void pair_bt(uint8_t slot) {
#ifdef GMK68_BLE_ENABLE
    select_bt(slot);
    gmk68_ble_pair();
#else
    (void)slot;
#endif
}

static void pair_current(void) {
    if (wireless_is_bt()) {
        pair_bt(current_slot());
    } else {
        pair_2p4g();
    }
}

static void unpair_current(void) {
    if (wireless_is_bt()) {
#ifdef GMK68_BLE_ENABLE
        gmk68_ble_unpair();
#endif
    } else {
#ifdef GMK68_2P4G_ENABLE
        save_bond_2p4g(0);
        gmk68_link_set_bond(0);
#endif
    }
}

static mode_t_ next_mode(mode_t_ m, int dir) {
    static const mode_t_ order[] = {
        MODE_AUTO, MODE_USB,
#ifdef GMK68_2P4G_ENABLE
        MODE_2P4G,
#endif
#ifdef GMK68_BLE_ENABLE
        MODE_BT,
#endif
    };
    const int n = (int)(sizeof order / sizeof order[0]);
    int       i = 0;

    while (i < n && order[i] != m) {
        i++;
    }
    return order[((i + dir) % n + n) % n];
}

static void select_mode_key(mode_t_ m) {
    if (m == MODE_2P4G) {
        select_2p4g();
    } else if (m == MODE_BT) {
        select_bt(current_slot());
    } else {
        select_mode(m);
    }
}

/* What the wireless mode is doing, as one of the link states. */
typedef enum { LS_OFF, LS_STARTING, LS_NO_BOND, LS_SEARCHING, LS_PAIRING, LS_CONNECTED, LS_ERROR } link_status_t;

static link_status_t link_status(void) {
    switch (active) {
#ifdef GMK68_2P4G_ENABLE
        case T_2P4G:
            switch (gmk68_link_state()) {
                case GMK68_LINK_STARTING:
                    return LS_STARTING;
                case GMK68_LINK_NO_BOND:
                    return LS_NO_BOND;
                case GMK68_LINK_SEARCHING:
                    return LS_SEARCHING;
                case GMK68_LINK_CONNECTED:
                    return LS_CONNECTED;
                case GMK68_LINK_PAIRING:
                    return LS_PAIRING;
                case GMK68_LINK_ERROR:
                    return LS_ERROR;
                default:
                    return LS_STARTING; /* waiting for Bluetooth to let go */
            }
#endif
#ifdef GMK68_BLE_ENABLE
        case T_BT:
            switch (gmk68_ble_state()) {
                case GMK68_BLE_NO_BOND:
                    return LS_NO_BOND;
                case GMK68_BLE_RECONNECTING:
                    return LS_SEARCHING;
                case GMK68_BLE_PAIRING:
                    return LS_PAIRING;
                case GMK68_BLE_CONNECTED:
                    return LS_CONNECTED;
                case GMK68_BLE_ERROR:
                    return LS_ERROR;
                case GMK68_BLE_WAITING:
                    return LS_OFF; /* no LED until a key press */
                default:
                    return LS_STARTING;
            }
#endif
        default:
            return LS_OFF;
    }
}

/*===========================================================================*/
/* Interface.                                                                */
/*===========================================================================*/

bool gmk68_wireless_radio_quiet(void) {
#ifdef GMK68_2P4G_ENABLE
    if (gmk68_link_state() != GMK68_LINK_OFF) {
        return false;
    }
#endif
#ifdef GMK68_BLE_ENABLE
    if (!gmk68_ble_quiet()) {
        return false;
    }
#endif
    return true;
}

void gmk68_wireless_set_sleep(bool sleep) {
    if (sleep == radio_sleep) {
        return;
    }
    radio_sleep = sleep;
#ifdef GMK68_BLE_ENABLE
    if (sleep) {
        gmk68_ble_sleep();
    }
#endif
}

void gmk68_wireless_init(void) {
    boot_time = timer_read32();
    load_wireless();
#ifdef GMK68_2P4G_ENABLE
    uint32_t addr = load_bond_2p4g();

    if (addr == 0xffffffffU) {
        addr = 0;
    }
#    ifdef GMK68_2P4G_DEFAULT_ADDR
    if (addr == 0) {
        addr = GMK68_2P4G_DEFAULT_ADDR;
    }
#    endif
    gmk68_link_set_bond(addr);
    gmk68_link_init();
#endif
#ifdef GMK68_BLE_ENABLE
    gmk68_ble_init();
    if (wireless_is_bt()) {
        gmk68_ble_select((uint8_t)(wireless - GMK68_WIRELESS_BT(0)));
    }
#endif
}

void gmk68_wireless_task(void) {
    bool connected;

#ifdef GMK68_2P4G_ENABLE
    uint32_t addr;

    if (gmk68_link_take_new_bond(&addr)) {
        save_bond_2p4g(addr);
    }
#endif
#ifdef GMK68_BLE_ENABLE
    gmk68_ble_task();
#endif
    if (held_col >= 0 && !held_fired && timer_elapsed32(held_since) >= GMK68_WIRELESS_PAIR_HOLD_MS) {
        held_fired = true;
        if (held_col == KEY_COL_R) {
            pair_2p4g();
        } else {
            pair_bt((uint8_t)(held_col - KEY_COL_BT1));
        }
    }
    if (USB_DRIVER.state == USB_ACTIVE) {
        latched  = false;
        usb_seen = true;
    }
    set_transport(want_transport());
    if (active == T_USB && USB_DRIVER.state == USB_SUSPENDED && gmk68_power_vbus() && (usb_seen || mode == MODE_USB)) {
        usb_suspend();
        set_transport(want_transport());
    }
    update_radios();

    connected = link_status() == LS_CONNECTED;
    if (connected && !was_connected) {
        connected_since = timer_read32();
    }
    was_connected = connected;
}

#ifndef GMK68_WIRELESS_NO_FN_KEYS
/* A wireless key on the Fn layer: Q / W / E (Bluetooth slots, with
 * Bluetooth), R (2.4 GHz, with it). */
static bool is_wireless_col(uint8_t col) {
#    ifdef GMK68_BLE_ENABLE
    if (col >= KEY_COL_BT1 && col < KEY_COL_BT1 + GMK68_BLE_SLOTS) {
        return true;
    }
#    endif
#    ifdef GMK68_2P4G_ENABLE
    if (col == KEY_COL_R) {
        return true;
    }
#    endif
    return false;
}
#endif

bool gmk68_wireless_process_record(uint16_t keycode, keyrecord_t *record) {
    bool pressed = record->event.pressed;

    switch (keycode) {
        case QK_OUTPUT_AUTO:
            if (pressed) select_mode(MODE_AUTO);
            return false;
        case QK_OUTPUT_USB:
            if (pressed) select_mode(MODE_USB);
            return false;
        case QK_OUTPUT_2P4GHZ:
            if (pressed) select_2p4g();
            return false;
        case QK_OUTPUT_BLUETOOTH:
            if (pressed) select_bt(current_slot());
            return false;
        case QK_OUTPUT_NEXT:
            if (pressed) select_mode_key(next_mode(mode, 1));
            return false;
        case QK_OUTPUT_PREV:
            if (pressed) select_mode_key(next_mode(mode, -1));
            return false;
        case QK_BLUETOOTH_PROFILE1 ... QK_BLUETOOTH_PROFILE5:
            if (pressed) select_bt((uint8_t)(keycode - QK_BLUETOOTH_PROFILE1));
            return false;
#ifdef GMK68_BLE_ENABLE
        case QK_BLUETOOTH_PROFILE_NEXT:
            if (pressed) select_bt((uint8_t)((current_slot() + 1) % GMK68_BLE_SLOTS));
            return false;
        case QK_BLUETOOTH_PROFILE_PREV:
            if (pressed) select_bt((uint8_t)((current_slot() + GMK68_BLE_SLOTS - 1) % GMK68_BLE_SLOTS));
            return false;
#endif
        case QK_KB_0:
            if (pressed) pair_current();
            return false;
        case QK_BLUETOOTH_UNPAIR:
            if (pressed) unpair_current();
            return false;
        default:
            break;
    }

#ifndef GMK68_WIRELESS_NO_FN_KEYS
    if (IS_KEYEVENT(record->event) && record->event.key.row == KEY_ROW) {
        uint8_t col = record->event.key.col;

        /* Tap: select; held: pair (gmk68_wireless_task()). The release counts
         * after Fn is let go too. */
        if (is_wireless_col(col) && ((int8_t)col == held_col || (pressed && IS_LAYER_ON(GMK68_WIRELESS_FN_LAYER)))) {
            if (pressed) {
                held_col   = (int8_t)col;
                held_fired = false;
                held_since = timer_read32();
            } else {
                if (!held_fired) {
                    if (col == KEY_COL_R) {
                        select_2p4g();
                    } else {
                        select_bt((uint8_t)(col - KEY_COL_BT1));
                    }
                }
                held_col = -1;
            }
            return false;
        }
        if (col == KEY_COL_T && pressed && IS_LAYER_ON(GMK68_WIRELESS_FN_LAYER)) {
            select_mode(MODE_AUTO);
            return false;
        }
    }
#endif
    return true;
}

void gmk68_wireless_indicators(void) {
#ifdef RGB_MATRIX_ENABLE
    link_status_t st = link_status();
    uint8_t       col, led, val;
    uint32_t      t = timer_read32();
    bool          on;
    bool          r = false, g = false, b = false;

    if (st == LS_OFF) {
        return;
    }
    col = active == T_BT ? (uint8_t)(KEY_COL_BT1 + current_slot()) : KEY_COL_R;
    led = g_led_config.matrix_co[KEY_ROW][col];
    if (led == NO_LED) {
        return;
    }
    switch (st) {
        case LS_CONNECTED:
            on = timer_elapsed32(connected_since) < 2000;
            b  = true;
            break;
        case LS_SEARCHING:
            on = (t / 500) & 1;
            b  = true;
            break;
        case LS_PAIRING:
            on = (t / 125) & 1;
            b  = true;
            break;
        case LS_NO_BOND:
            on = (t / 500) & 1;
            r  = true;
            break;
        case LS_ERROR:
            on = true;
            r  = true;
            break;
        default:
            on = (t / 250) & 1;
            r = g = b = true;
            break;
    }
    if (!on) {
        return;
    }
    val = rgb_matrix_get_val();
    if (val < 48) {
        val = 48;
    }
    rgb_matrix_set_color(led, r ? val : 0, g ? val : 0, b ? val : 0);
#endif
}
