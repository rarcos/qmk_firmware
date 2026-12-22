// Copyright 2026 Ricardo Arcos (@rarcos)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "quantum.h"

/* Discrete indicator LEDs on spare matrix positions (5,5), (5,7), (5,8). */
#define KN85_LED_CAPS_LOCK 85
#define KN85_LED_SCROLL_LOCK 86
#define KN85_LED_BATTERY 87

/* Wireless keycodes, matching the stock Fn+Q/W/E/R functions. */
enum kn85_keycodes {
    KN_2G4 = QK_KB_0, // 2.4 GHz mode: (re)connect to the receiver   (stock Fn+Q)
    KN_BT1,           // Bluetooth mode: switch to host slot 1         (stock Fn+W)
    KN_BT2,           // Bluetooth mode: switch to host slot 2         (stock Fn+E)
    KN_BT3,           // Bluetooth mode: switch to host slot 3         (stock Fn+R)
};

/* Position of the BT / wired / 2.4 GHz mode switch (A7 / A6). */
typedef enum {
    KN85_MODE_WIRED = 0,
    KN85_MODE_BT    = 1,
    KN85_MODE_2G4   = 2,
} kn85_mode_t;

typedef enum {
    KN85_IND_NONE = 0,
    KN85_IND_CONNECTING, // channel selected, waiting for the link: slow blink
    KN85_IND_PAIRING,    // module advertising / pairing: fast blink
    KN85_IND_CONNECTED,  // link just came up: solid for a moment
} kn85_indicator_t;

kn85_mode_t      kn85_wireless_mode(void);
kn85_indicator_t kn85_wireless_indicator(void);
bool             kn85_wireless_connected(void);
bool             kn85_wireless_pairing(void);
uint8_t          kn85_wireless_bt_slot(void);     // 0..2
uint8_t          kn85_wireless_battery(void);     // raw value reported by the CH582F (unverified)
bool             kn85_wireless_battery_low(void); // module reported low battery (5B 21)
void             kn85_wireless_clear_battery_low(void);
bool             kn85_charger_connected(void);       // USB power present (B11)
bool             kn85_charge_full(void);             // charging finished (A5)
void             last_matrix_activity_trigger(void); // quantum/keyboard.c (not in a public header)
void             kn85_sleep_task(void);              // deep sleep on battery after KN85_SLEEP_TIMEOUT_MS idle
bool             kn85_wireless_process_record(uint16_t keycode, keyrecord_t *record);
void             kn85_wireless_housekeeping(void);
