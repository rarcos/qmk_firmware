// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* 2.4 GHz mode with the stock dongle (36b0:3002); the radio link is in
 * gmk68_2p4g_link.c, the protocol and how it was found in wireless.md.
 *
 * Where reports go:
 *  - Auto (default at start-up): USB while a host has configured the
 *    keyboard; the dongle when no USB host shows up within
 *    GMK68_2P4G_AUTO_DELAY_MS of start-up (on battery), or when USB is
 *    suspended and a key press doesn't wake it (unplugged while running),
 *    until a USB host configures the keyboard again.
 *  - USB only, or 2.4 GHz only (also with USB connected, for power).
 *
 * Keys (the Fn keys work whatever the keymap has there; define
 * GMK68_2P4G_NO_FN_KEYS to leave them to the keymap):
 *  - Fn + R: 2.4 GHz only. Held for 3 s: pairing (as on the stock firmware):
 *    then plug the dongle in (or unplug and replug it) within 60 s.
 *  - Fn + T: auto.
 *  - OU_AUTO, OU_USB, OU_2P4G, OU_NEXT: auto, USB only, 2.4 GHz only, next.
 *  - QK_KB_0 (VIA: 0x7E00): pairing. BT_UNPR: forget the dongle.
 *
 * The R key's LED shows the 2.4 GHz state while the lighting is on: blue
 * blinking slowly while looking for the dongle, solid for 2 s once connected,
 * blinking fast while pairing, red blinking with no dongle paired, solid red
 * if the radio can't start, white blinking while it starts. */

#include "quantum.h"
#include "usb_main.h"
#include "suspend.h"
#include "gmk68_2p4g.h"
#include "gmk68_2p4g_link.h"

#ifndef GMK68_2P4G_AUTO_DELAY_MS
#    define GMK68_2P4G_AUTO_DELAY_MS 5000
#endif
#ifndef GMK68_2P4G_PAIR_HOLD_MS
#    define GMK68_2P4G_PAIR_HOLD_MS 3000
#endif
/* Auto: how long a suspended USB host may take to wake up after a key
 * press before the keyboard counts as unplugged. */
#ifndef GMK68_2P4G_UNPLUG_MS
#    define GMK68_2P4G_UNPLUG_MS 2000
#endif
#ifndef GMK68_2P4G_FN_LAYER
#    define GMK68_2P4G_FN_LAYER 1
#endif
#define KEY_ROW 1
#define KEY_COL_R 4
#define KEY_COL_T 5

#ifndef USB_GETSTATUS_REMOTE_WAKEUP_ENABLED
#    define USB_GETSTATUS_REMOTE_WAKEUP_ENABLED (2U)
#endif

typedef enum { GMK68_MODE_AUTO, GMK68_MODE_USB, GMK68_MODE_2P4G } gmk68_mode_t;

static gmk68_mode_t   mode = GMK68_MODE_AUTO;
static bool           latched; /* auto: USB looked unplugged */
static bool           usb_seen; /* a USB host configured the keyboard since start-up */
static bool           active;  /* reports go to the dongle */
static host_driver_t *usb_driver;
static uint32_t       boot_time;
static uint32_t       connected_since;
static bool           was_connected;
static bool           r_held, r_fired;
static uint32_t       r_since;

/*===========================================================================*/
/* Host driver.                                                              */
/*===========================================================================*/

static uint8_t clamp8(int32_t v) {
    if (v > 127) {
        v = 127;
    } else if (v < -127) {
        v = -127;
    }
    return (uint8_t)(int8_t)v;
}

static uint8_t drv_keyboard_leds(void) {
    return gmk68_link_leds();
}

static void drv_send_keyboard(report_keyboard_t *report) {
    uint8_t b[8];

    b[0] = report->mods;
    b[1] = 0;
    memcpy(&b[2], report->keys, 6);
    gmk68_link_send(GMK68_LINK_KEYBOARD, b, sizeof b);
}

/* The dongle has an NKRO report too (type 0c, report ID 6 on its interface 2),
 * not tried yet: by default NKRO reports go as 6-key boot reports, which are.
 * Define GMK68_2P4G_NKRO to send them as they are. */
static void drv_send_nkro(report_nkro_t *report) {
#ifdef GMK68_2P4G_NKRO
    uint8_t b[1 + NKRO_REPORT_BITS];

    b[0] = report->mods;
    memcpy(&b[1], report->bits, NKRO_REPORT_BITS);
    gmk68_link_send(GMK68_LINK_NKRO, b, sizeof b);
#else
    uint8_t b[8] = {0};
    uint8_t n    = 0;

    b[0] = report->mods;
    for (uint16_t code = 0; code < NKRO_REPORT_BITS * 8 && n < 6; code++) {
        if (report->bits[code >> 3] & (1 << (code & 7))) {
            b[2 + n++] = (uint8_t)code;
        }
    }
    gmk68_link_send(GMK68_LINK_KEYBOARD, b, sizeof b);
#endif
}

static void drv_send_mouse(report_mouse_t *report) {
    uint8_t b[5];

    b[0] = report->buttons;
    b[1] = clamp8(report->x);
    b[2] = clamp8(report->y);
    b[3] = clamp8(report->v);
    b[4] = clamp8(report->h);
    gmk68_link_send(GMK68_LINK_MOUSE, b, sizeof b);
}

static void drv_send_extra(report_extra_t *report) {
    uint8_t b[2] = {(uint8_t)(report->usage & 0xff), (uint8_t)(report->usage >> 8)};

    gmk68_link_send(report->report_id == REPORT_ID_SYSTEM ? GMK68_LINK_SYSTEM : GMK68_LINK_CONSUMER, b, sizeof b);
}

#ifdef RAW_ENABLE
/* VIA over the dongle (its a1 command) isn't supported yet: replies go to USB,
 * where the requests come from. */
static void drv_send_raw_hid(uint8_t *data, uint8_t length) {
    if (usb_driver != NULL && usb_driver->send_raw_hid != NULL) {
        usb_driver->send_raw_hid(data, length);
    }
}
#endif

static host_driver_t driver_2p4g = {
    .keyboard_leds = drv_keyboard_leds,
    .send_keyboard = drv_send_keyboard,
    .send_nkro     = drv_send_nkro,
    .send_mouse    = drv_send_mouse,
    .send_extra    = drv_send_extra,
#ifdef RAW_ENABLE
    .send_raw_hid = drv_send_raw_hid,
#endif
};

/*===========================================================================*/
/* Where reports go.                                                         */
/*===========================================================================*/

static void set_active(bool on) {
    if (on == active) {
        return;
    }
    /* Release everything on the host being left. */
    clear_keyboard();
    if (on) {
        usb_driver = host_get_driver();
        host_set_driver(&driver_2p4g);
    } else {
        host_set_driver(usb_driver);
    }
    active = on;
    gmk68_link_enable(on);
}

static bool want_2p4g(void) {
    usbstate_t usb = USB_DRIVER.state;

    switch (mode) {
        case GMK68_MODE_2P4G:
            return true;
        case GMK68_MODE_USB:
            return false;
        default:
            if (usb == USB_ACTIVE) {
                return false;
            }
            if (latched) {
                return true;
            }
            /* Suspended after a host had configured the keyboard: a sleeping
             * host (or unplugged, see usb_suspend()). Without a host the bus
             * may look suspended too: that is no host. */
            if (usb == USB_SUSPENDED && usb_seen) {
                return false;
            }
            return timer_elapsed32(boot_time) >= GMK68_2P4G_AUTO_DELAY_MS;
    }
}

/* QMK's USB suspend loop (NO_USB_STARTUP_CHECK is set in 2.4 GHz builds, so
 * that it doesn't run while reports go to the dongle), with one change in
 * auto mode: USB can't tell an unplugged cable from a sleeping host, so a key
 * press that doesn't wake the host (no remote wake-up, or no wake-up within
 * GMK68_2P4G_UNPLUG_MS) counts as unplugged and moves to 2.4 GHz. */
static void usb_suspend(void) {
    bool     tried = false;
    uint32_t tried_at = 0;

    while (USB_DRIVER.state == USB_SUSPENDED) {
        suspend_power_down();
        if (!suspend_wakeup_condition()) {
            continue;
        }
        if ((USB_DRIVER.status & USB_GETSTATUS_REMOTE_WAKEUP_ENABLED) && (mode == GMK68_MODE_USB || !tried)) {
            usbWakeupHost(&USB_DRIVER);
            tried    = true;
            tried_at = timer_read32();
#if USB_SUSPEND_WAKEUP_DELAY > 0
            wait_ms(USB_SUSPEND_WAKEUP_DELAY);
            update_matrix_state_after_wakeup();
#endif
        } else if (mode == GMK68_MODE_AUTO && (!tried || timer_elapsed32(tried_at) >= GMK68_2P4G_UNPLUG_MS)) {
            latched = true;
            suspend_wakeup_init();
            return;
        }
    }
}

static void select_mode(gmk68_mode_t m) {
    mode    = m;
    latched = false;
}

static void start_pairing(void) {
    select_mode(GMK68_MODE_2P4G);
    gmk68_link_pair();
}

/*===========================================================================*/
/* Interface.                                                                */
/*===========================================================================*/

void gmk68_2p4g_init(void) {
    uint32_t addr = eeconfig_read_kb();

    boot_time = timer_read32();
    if (addr == 0xffffffffU) {
        addr = 0;
    }
#ifdef GMK68_2P4G_DEFAULT_ADDR
    if (addr == 0) {
        addr = GMK68_2P4G_DEFAULT_ADDR;
    }
#endif
    gmk68_link_set_bond(addr);
    gmk68_link_init();
}

void gmk68_2p4g_task(void) {
    uint32_t addr;
    bool     connected;

    if (gmk68_link_take_new_bond(&addr)) {
        eeconfig_update_kb(addr);
    }
    if (r_held && !r_fired && timer_elapsed32(r_since) >= GMK68_2P4G_PAIR_HOLD_MS) {
        r_fired = true;
        start_pairing();
    }
    if (USB_DRIVER.state == USB_ACTIVE) {
        latched  = false;
        usb_seen = true;
    }
    set_active(want_2p4g());
    if (!active && USB_DRIVER.state == USB_SUSPENDED && (usb_seen || mode == GMK68_MODE_USB)) {
        usb_suspend();
        set_active(want_2p4g());
    }

    connected = gmk68_link_state() == GMK68_LINK_CONNECTED;
    if (connected && !was_connected) {
        connected_since = timer_read32();
    }
    was_connected = connected;
}

bool gmk68_2p4g_process_record(uint16_t keycode, keyrecord_t *record) {
    bool pressed = record->event.pressed;

    switch (keycode) {
        case QK_OUTPUT_AUTO:
            if (pressed) select_mode(GMK68_MODE_AUTO);
            return false;
        case QK_OUTPUT_USB:
            if (pressed) select_mode(GMK68_MODE_USB);
            return false;
        case QK_OUTPUT_2P4GHZ:
            if (pressed) select_mode(GMK68_MODE_2P4G);
            return false;
        case QK_OUTPUT_NEXT:
            if (pressed) select_mode(mode == GMK68_MODE_AUTO ? GMK68_MODE_USB : mode == GMK68_MODE_USB ? GMK68_MODE_2P4G : GMK68_MODE_AUTO);
            return false;
        case QK_OUTPUT_PREV:
            if (pressed) select_mode(mode == GMK68_MODE_AUTO ? GMK68_MODE_2P4G : mode == GMK68_MODE_2P4G ? GMK68_MODE_USB : GMK68_MODE_AUTO);
            return false;
        case QK_KB_0:
            if (pressed) start_pairing();
            return false;
        case QK_BLUETOOTH_UNPAIR:
            if (pressed) {
                eeconfig_update_kb(0);
                gmk68_link_set_bond(0);
            }
            return false;
        default:
            break;
    }

#ifndef GMK68_2P4G_NO_FN_KEYS
    if (IS_KEYEVENT(record->event) && record->event.key.row == KEY_ROW) {
        uint8_t col = record->event.key.col;

        if (col == KEY_COL_R && (r_held || (pressed && IS_LAYER_ON(GMK68_2P4G_FN_LAYER)))) {
            if (pressed) {
                r_held  = true;
                r_fired = false;
                r_since = timer_read32();
            } else {
                if (r_held && !r_fired) {
                    select_mode(GMK68_MODE_2P4G);
                }
                r_held = false;
            }
            return false;
        }
        if (col == KEY_COL_T && pressed && IS_LAYER_ON(GMK68_2P4G_FN_LAYER)) {
            select_mode(GMK68_MODE_AUTO);
            return false;
        }
    }
#endif
    return true;
}

void gmk68_2p4g_indicators(void) {
#ifdef RGB_MATRIX_ENABLE
    gmk68_link_state_t st = gmk68_link_state();
    uint8_t            led;
    uint32_t           t = timer_read32();
    uint8_t            val;
    bool               on;
    bool               r = false, g = false, b = false;

    if (!active) {
        return;
    }
    led = g_led_config.matrix_co[KEY_ROW][KEY_COL_R];
    if (led == NO_LED) {
        return;
    }
    switch (st) {
        case GMK68_LINK_CONNECTED:
            on = timer_elapsed32(connected_since) < 2000;
            b  = true;
            break;
        case GMK68_LINK_SEARCHING:
            on = (t / 500) & 1;
            b  = true;
            break;
        case GMK68_LINK_PAIRING:
            on = (t / 125) & 1;
            b  = true;
            break;
        case GMK68_LINK_NO_BOND:
            on = (t / 500) & 1;
            r  = true;
            break;
        case GMK68_LINK_ERROR:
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

bool gmk68_2p4g_active(void) {
    return active;
}
