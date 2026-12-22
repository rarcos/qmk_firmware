// Copyright 2026 Ricardo Arcos (@rarcos)
// SPDX-License-Identifier: GPL-2.0-or-later

#include "kn85.h"

/*
 * Win/Mac slide switch on A4 (active low, internal pull-up).
 * The stock firmware clears GUI lock when A4 is grounded, so grounded = Mac.
 * Keymaps are expected to put the Windows base layer at 0 and the Mac base layer at 2.
 */
#ifdef DIP_SWITCH_ENABLE
bool dip_switch_update_kb(uint8_t index, bool active) {
    if (!dip_switch_update_user(index, active)) {
        return false;
    }
    if (index == 0) {
        last_matrix_activity_trigger(); // Win/Mac switch counts as activity
        default_layer_set(1UL << (active ? 2 : 0));
        if (active) {
            keymap_config.no_gui = false; // GUI lock makes no sense on macOS
        }
    }
    return true;
}
#endif

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record)) {
        return false;
    }
    return kn85_wireless_process_record(keycode, record);
}

/*
 * Charger status, as read by the stock firmware (@0x1d98, pins pulled up, 50-tick debounce):
 * B11 high = USB power present, A5 high = charge complete.
 */
#define KN85_CHARGER_PIN B11
#define KN85_CHARGE_FULL_PIN A5
#define KN85_CHARGER_DEBOUNCE_MS 50
static uint8_t  charger_raw    = 0;
static uint8_t  charger_stable = 0;
static uint16_t charger_time   = 0;

void keyboard_pre_init_kb(void) {
    gpio_set_pin_input_high(KN85_CHARGER_PIN);
    gpio_set_pin_input_high(KN85_CHARGE_FULL_PIN);
    keyboard_pre_init_user();
}

static void charger_task(void) {
    uint8_t raw = (gpio_read_pin(KN85_CHARGER_PIN) ? 1 : 0) | (gpio_read_pin(KN85_CHARGE_FULL_PIN) ? 2 : 0);
    if (raw != charger_raw) {
        charger_raw  = raw;
        charger_time = timer_read();
        return;
    }
    if (raw != charger_stable && timer_elapsed(charger_time) >= KN85_CHARGER_DEBOUNCE_MS) {
        if ((raw & 1) && !(charger_stable & 1)) {
            kn85_wireless_clear_battery_low(); // plugged in
        }
        if ((raw ^ charger_stable) & 1) {
            last_matrix_activity_trigger(); // plugging / unplugging counts as activity
        }
        charger_stable = raw;
    }
}

bool kn85_charger_connected(void) {
    return charger_stable & 1;
}
bool kn85_charge_full(void) {
    return charger_stable & 2;
}

#ifdef RGB_MATRIX_ENABLE
/* Pixel Rain only repaints one random LED at a time and never clears, so the previous effect's
 * colours would linger for minutes: start it from a dark board. */
static void pixel_rain_clear_task(void) {
    static uint8_t last_mode = 0;
    uint8_t        mode      = rgb_matrix_get_mode();
    if (mode != last_mode) {
        last_mode = mode;
#    ifdef ENABLE_RGB_MATRIX_PIXEL_RAIN
        if (mode == RGB_MATRIX_PIXEL_RAIN) {
            rgb_matrix_set_color_all(0, 0, 0);
        }
#    endif
    }
}
#endif

void housekeeping_task_kb(void) {
#ifdef RGB_MATRIX_ENABLE
    pixel_rain_clear_task();
#endif
    charger_task();
    kn85_wireless_housekeeping();
    kn85_sleep_task();
}

#ifdef RGB_MATRIX_ENABLE
/* While the radio is pairing, blink the key of the slot being paired (Q = 2.4 GHz, W/E/R = BT 1-3). */
bool rgb_matrix_indicators_kb(void) {
    if (!rgb_matrix_indicators_user()) {
        return false;
    }
    // Discrete indicator LEDs (spare matrix positions, LEDs 85..87): green when the lock is on.
    // Always written so the RGB effect never paints them.
    led_t   leds   = host_keyboard_led_state();
    uint8_t v      = RGB_MATRIX_MAXIMUM_BRIGHTNESS; // full brightness, independent of the RGB level
    uint8_t caps   = leds.caps_lock ? v : 0;
    uint8_t scroll = leds.scroll_lock ? v : 0;
    rgb_matrix_set_color(KN85_LED_CAPS_LOCK, 0, caps, 0); // green
    rgb_matrix_set_color(KN85_LED_SCROLL_LOCK, 0, scroll, 0);
    // Battery: green = charged, red = charging (USB power present), blinking red = low battery.
    uint8_t bat_r = 0, bat_g = 0;
    if (kn85_charger_connected()) {
        if (kn85_charge_full()) {
            bat_g = v;
        } else {
            bat_r = v;
        }
    } else if (kn85_wireless_battery_low() && (timer_read() / 500) % 2) {
        bat_r = v;
    }
    rgb_matrix_set_color(KN85_LED_BATTERY, bat_r, bat_g, 0);
    // Wireless channel key (Fn+Q = 2.4 GHz, Fn+W/E/R = BT slots): green (2.4 GHz) / blue (BT) while connecting/pairing.
    bool on;
    switch (kn85_wireless_indicator()) {
        case KN85_IND_CONNECTING:
            on = (timer_read() / 500) % 2;
            break;
        case KN85_IND_PAIRING:
            on = (timer_read() / 150) % 2;
            break;
        case KN85_IND_CONNECTED:
            on = true;
            break;
        default:
            return true;
    }
    uint8_t col = kn85_wireless_mode() == KN85_MODE_2G4 ? 1 : 2 + kn85_wireless_bt_slot();
    uint8_t led = g_led_config.matrix_co[2][col];
    if (led != NO_LED) {
        uint8_t v = on ? RGB_MATRIX_MAXIMUM_BRIGHTNESS : 0;
        if (kn85_wireless_mode() == KN85_MODE_2G4) {
            rgb_matrix_set_color(led, 0, v, 0); // 2.4 GHz: green
        } else {
            rgb_matrix_set_color(led, 0, 0, v); // Bluetooth: blue
        }
    }
    return true;
}
#endif

// Small rand()/srand() replacing newlib's: its version pulls in the reentrancy struct and the stdio FILE
// table (~390 bytes of RAM), which this 8 KB part can't spare once VIA is enabled.
static uint32_t kn85_rand_state = 0x2545F491u;
void            srand(unsigned int seed) {
    kn85_rand_state = seed ? seed : 0x2545F491u;
}
int rand(void) {
    uint32_t x = kn85_rand_state; // xorshift32
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    kn85_rand_state = x;
    return (int)(x & 0x7FFFFFFF);
}
