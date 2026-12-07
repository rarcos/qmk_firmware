// Copyright 2026 QMK Community
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H

// Layer order is fixed: kn85.c selects layer 0 (Windows) or 2 (Mac) from the Win/Mac switch.
enum layers { WIN_BASE, WIN_FN, MAC_BASE, MAC_FN };

// clang-format off
const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
/*
 * ┌───┐ ┌───┬───┬───┬───┐ ┌───┬───┬───┬───┐ ┌───┬───┬───┬───┐ ┌───┬───┐
 * │Esc│ │F1 │F2 │F3 │F4 │ │F5 │F6 │F7 │F8 │ │F9 │F10│F11│F12│ │PSc│Pau│
 * └───┘ └───┴───┴───┴───┘ └───┴───┴───┴───┘ └───┴───┴───┴───┘ └───┴───┘
 * ┌───┬───┬───┬───┬───┬───┬───┬───┬───┬───┬───┬───┬───┬───────┐ ┌───┬───┐
 * │ ` │ 1 │ 2 │ 3 │ 4 │ 5 │ 6 │ 7 │ 8 │ 9 │ 0 │ - │ = │ Bksp  │ │Ins│Hom│
 * ├───┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─────┤ ├───┼───┤
 * │ Tab │ Q │ W │ E │ R │ T │ Y │ U │ I │ O │ P │ [ │ ] │  \  │ │Del│End│
 * ├─────┴┬──┴┬──┴┬──┴┬──┴┬──┴┬──┴┬──┴┬──┴┬──┴┬──┴┬──┴┬──┴─────┤ ├───┼───┤
 * │ Caps │ A │ S │ D │ F │ G │ H │ J │ K │ L │ ; │ ' │  Enter │ │PgU│PgD│
 * ├──────┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴─┬─┴────────┤ └───┴───┘
 * │ Shift  │ Z │ X │ C │ V │ B │ N │ M │ , │ . │ / │   Shift  │   ┌───┐
 * ├────┬───┴┬──┴─┬─┴───┴───┴───┴───┴───┴──┬┴───┼───┴┬────┬────┘   │ ↑ │
 * │Ctrl│GUI │Alt │         Space          │Alt │ Fn │Ctrl│    ┌───┼───┼───┐
 * └────┴────┴────┴────────────────────────┴────┴────┴────┘    │ ← │ ↓ │ → │
 *                                                             └───┴───┴───┘
 */
    [WIN_BASE] = LAYOUT(
        KC_ESC,           KC_F1,   KC_F2,   KC_F3,   KC_F4,   KC_F5,   KC_F6,   KC_F7,   KC_F8,   KC_F9,   KC_F10,  KC_F11,  KC_F12,           KC_PSCR, KC_PAUS,
        KC_GRV,  KC_1,    KC_2,    KC_3,    KC_4,    KC_5,    KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_MINS, KC_EQL,  KC_BSPC,          KC_INS,  KC_HOME,
        KC_TAB,  KC_Q,    KC_W,    KC_E,    KC_R,    KC_T,    KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_LBRC, KC_RBRC, KC_BSLS,          KC_DEL,  KC_END,
        KC_CAPS, KC_A,    KC_S,    KC_D,    KC_F,    KC_G,    KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT,          KC_ENT,           KC_PGUP, KC_PGDN,
        KC_LSFT,          KC_Z,    KC_X,    KC_C,    KC_V,    KC_B,    KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH,          KC_RSFT,          KC_UP,
        KC_LCTL, KC_LGUI, KC_LALT,                            KC_SPC,                             KC_RALT, MO(WIN_FN), KC_RCTL,          KC_LEFT, KC_DOWN, KC_RGHT
    ),
/*
 * Fn layers, modelled on the stock firmware's Fn table:
 *   F1/F2 screen brightness, F7..F9 media, F10 mute, F11 volume up, F12 volume down,
 *   Fn+LGUI = GUI lock (Windows only),
 *   Fn+Up/Down RGB brightness, Fn+Left/Right RGB speed,
 *   Fn+Ins next RGB effect, Fn+Del RGB hue, Fn+Home RGB on/off.
 *   Fn+Q = 2.4 GHz reconnect, Fn+W/E/R = Bluetooth host 1/2/3 (only in that switch position).
 *   Fn+Esc = enter the Sonix bootloader (for reflashing).
 */
    [WIN_FN] = LAYOUT(
        QK_BOOT,          KC_BRID, KC_BRIU, _______, _______, _______, _______, KC_MPRV, KC_MPLY, KC_MNXT, KC_MUTE, KC_VOLU, KC_VOLD,          _______, KC_SCRL,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,          RM_NEXT, RM_TOGG,
        _______, KN_2G4,  KN_BT1,  KN_BT2,  KN_BT3,  _______, _______, _______, _______, _______, _______, _______, _______, _______,          RM_HUEU, RM_SATU,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,          _______,          RM_PREV, RM_SATD,
        _______,          _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,          _______,          RM_VALU,
        _______, GU_TOGG, _______,                            _______,                            _______, _______, _______,          RM_SPDD, RM_VALD, RM_SPDU
    ),
/*
 * Mac base: Ctrl, Option, Command on the left; Command on the right.
 */
    [MAC_BASE] = LAYOUT(
        KC_ESC,           KC_F1,   KC_F2,   KC_F3,   KC_F4,   KC_F5,   KC_F6,   KC_F7,   KC_F8,   KC_F9,   KC_F10,  KC_F11,  KC_F12,           KC_PSCR, KC_PAUS,
        KC_GRV,  KC_1,    KC_2,    KC_3,    KC_4,    KC_5,    KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_MINS, KC_EQL,  KC_BSPC,          KC_INS,  KC_HOME,
        KC_TAB,  KC_Q,    KC_W,    KC_E,    KC_R,    KC_T,    KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_LBRC, KC_RBRC, KC_BSLS,          KC_DEL,  KC_END,
        KC_CAPS, KC_A,    KC_S,    KC_D,    KC_F,    KC_G,    KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT,          KC_ENT,           KC_PGUP, KC_PGDN,
        KC_LSFT,          KC_Z,    KC_X,    KC_C,    KC_V,    KC_B,    KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH,          KC_RSFT,          KC_UP,
        KC_LCTL, KC_LOPT, KC_LCMD,                            KC_SPC,                             KC_RCMD, MO(MAC_FN), KC_RCTL,       KC_LEFT, KC_DOWN, KC_RGHT
    ),
/* Mac Fn: as Windows Fn, plus F3 Mission Control and F4 Launchpad. */
    [MAC_FN] = LAYOUT(
        QK_BOOT,          KC_BRID, KC_BRIU, KC_MCTL, KC_LPAD, _______, _______, KC_MPRV, KC_MPLY, KC_MNXT, KC_MUTE, KC_VOLU, KC_VOLD,          _______, KC_SCRL,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,          RM_NEXT, RM_TOGG,
        _______, KN_2G4,  KN_BT1,  KN_BT2,  KN_BT3,  _______, _______, _______, _______, _______, _______, _______, _______, _______,          RM_HUEU, RM_SATU,
        _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,          _______,          RM_PREV, RM_SATD,
        _______,          _______, _______, _______, _______, _______, _______, _______, _______, _______, _______,          _______,          RM_VALU,
        _______, _______, _______,                            _______,                            _______, _______, _______,          RM_SPDD, RM_VALD, RM_SPDU
    )
};
// clang-format on

// Debug keymap: logs matrix changes and reports to the QMK console (hid_listen / qmk console).
void keyboard_post_init_user(void) {
    debug_enable   = true;
    debug_matrix   = false;
    debug_keyboard = false;
}

void kn85_wireless_debug_set_uart_priority(uint8_t prio);

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    // Fn+P toggles the UART2 IRQ priority between 3 (default) and 1 (above the PWM/matrix ISR).
    if (keycode == KC_P && record->event.pressed && (IS_LAYER_ON(WIN_FN) || IS_LAYER_ON(MAC_FN))) {
        static uint8_t prio = 3;
        prio = prio == 3 ? 1 : 3;
        kn85_wireless_debug_set_uart_priority(prio);
        return false;
    }
    return true;
}
