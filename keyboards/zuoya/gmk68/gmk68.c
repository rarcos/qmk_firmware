// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quantum.h"
#include "usb_main.h"
#include "platform_api.h"
#include "ing916_rescue.h"
#include "peripheral_sysctrl.h"
#include "gmk68_keyscan.h"
#ifdef GMK68_WIRELESS_ENABLE
#    include "gmk68_wireless.h"
#    include "gmk68_power.h"
#endif

/* How far bootloader_jump() got, for a debugger: 1 started, 2 off the bus
 * (PHY off), 3 core reconnected with the PHY still off, 4 jumping. */
volatile uint32_t gmk68_boot_jump_step;

/* QK_BOOT and bootmagic (hold Esc while plugging in) start the keyboard's
 * vendor USB bootloader (36b0:33ff), which gmk68flash.py and the vendor
 * updater flash.
 *
 * The host must see a real detach, or it keeps talking to the QMK device
 * that is gone and never enumerates the bootloader. The core's
 * soft-disconnect bit alone does not reliably do that: the bootloader
 * then writes the same PHY setting QMK used, so D+ never drops. So the
 * PHY (and with it the D+ pull-up) is turned off for 500 ms, well past the
 * host's debounce time. The core is left connected (soft-disconnect
 * clear) with its interrupts masked; the bootloader turns the PHY back on
 * and the host sees a new device. */
void bootloader_jump(void) {
    gmk68_boot_jump_step = 1;
#if defined(ING916_RESCUE_STOP) && ING916_RESCUE_STOP == TRUE
    /* Debug builds: record the request (it tells a bootmagic or QK_BOOT
     * jump apart from a crash), then jump as usual. */
    ing916RescueRecord(ING916_CRASH_BOOTLOADER, NULL, NULL, 0);
#endif
    if (USB_DRIVER.state != USB_STOP) {
        usbDisconnectBus(&USB_DRIVER);
        USB_DRIVER.otg->GAHBCFG &= ~GAHBCFG_GINTMSK;
        SYSCTRL_USBPhyConfig(0, 0);
        gmk68_boot_jump_step = 2;
        wait_ms(500);
        usbConnectBus(&USB_DRIVER);
        gmk68_boot_jump_step = 3;
    }
    gmk68_boot_jump_step = 4;
    ing916JumpToBootloader();
}

void mcu_reset(void) {
    platform_reset();
}

/* The matrix's settle time after each column. QMK's default uses wait_us(),
 * which on ChibiOS counts DWT cycles, and the DWT counter only runs while
 * DEMCR.TRCENA is set. Anything that clears it leaves the scan stuck in its
 * next wait, a keyboard that types nothing while USB stays up: pyOCD does
 * exactly that when it detaches from a running core (it writes DEMCR = 0).
 * This counts instructions instead, sized for the highest core clock, so it
 * lasts at least MATRIX_IO_DELAY microseconds at any clock and does not
 * depend on debug hardware. */
#ifndef MATRIX_IO_DELAY
#    define MATRIX_IO_DELAY 30
#endif
void matrix_io_delay(void) {
    for (uint32_t us = 0; us < MATRIX_IO_DELAY; us++) {
        wait_cpuclock(CPU_CLOCK / 1000000U);
    }
}

/* LED chain power, as the stock firmware drives it: GPIO27 is set at start
 * and GPIO18 before LED frames; both go low when the lights are off. Data is
 * on GPIO28 (ws2812.pin, the ING916 vendor driver). The LEDs are powered
 * while the keyboard is awake and switched off in USB suspend; on battery
 * (wireless builds), also whenever nothing is lit (gmk68_power.c): even
 * dark, the 68 LEDs draw several tens of mA. */
#define GMK68_LED_PWR_A GP27
#define GMK68_LED_PWR_B GP18

static void led_power(bool on) {
    gpio_write_pin(GMK68_LED_PWR_A, on);
    gpio_write_pin(GMK68_LED_PWR_B, on);
}

void keyboard_pre_init_kb(void) {
    gpio_set_pin_output(GMK68_LED_PWR_A);
    gpio_set_pin_output(GMK68_LED_PWR_B);
    led_power(true);
    keyboard_pre_init_user();
}

void keyboard_post_init_kb(void) {
#ifdef GMK68_WIRELESS_ENABLE
    gmk68_power_init();
    gmk68_wireless_init();
#endif
    keyboard_post_init_user();
}

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record)) {
        return false;
    }
#ifdef GMK68_WIRELESS_ENABLE
    if (!gmk68_power_process_record(keycode, record)) {
        return false;
    }
    if (!gmk68_wireless_process_record(keycode, record)) {
        return false;
    }
#endif
    return true;
}

void suspend_power_down_kb(void) {
    suspend_power_down_user();
    led_power(false);
}

void suspend_wakeup_init_kb(void) {
    led_power(true);
    suspend_wakeup_init_user();
}

#ifdef RGB_MATRIX_ENABLE
/* Caps Lock indicator: the Caps Lock key's LED, green, or red when the
 * lighting is green: an effect drawn in the chosen colour with a green
 * colour set (hue 64-106 of 255, i.e. 90-150 degrees, and saturation from
 * 128), or Digital Rain. It is at least GMK68_CAPS_LOCK_MIN_VAL bright, so
 * it shows at low brightness. With the lighting off, RGB Matrix draws no
 * indicators, so housekeeping draws this one LED itself. */
#    ifndef GMK68_CAPS_LOCK_MIN_VAL
#        define GMK68_CAPS_LOCK_MIN_VAL 48
#    endif
#    define GMK68_CAPS_LOCK_ROW 2
#    define GMK68_CAPS_LOCK_COL 0

/* The effects that set the hue themselves; the others draw in the chosen
 * colour. */
static bool effect_uses_hue(uint8_t mode) {
    switch (mode) {
#    ifdef ENABLE_RGB_MATRIX_CYCLE_ALL
        case RGB_MATRIX_CYCLE_ALL:
#    endif
#    ifdef ENABLE_RGB_MATRIX_CYCLE_LEFT_RIGHT
        case RGB_MATRIX_CYCLE_LEFT_RIGHT:
#    endif
#    ifdef ENABLE_RGB_MATRIX_CYCLE_UP_DOWN
        case RGB_MATRIX_CYCLE_UP_DOWN:
#    endif
#    ifdef ENABLE_RGB_MATRIX_RAINBOW_MOVING_CHEVRON
        case RGB_MATRIX_RAINBOW_MOVING_CHEVRON:
#    endif
#    ifdef ENABLE_RGB_MATRIX_CYCLE_OUT_IN
        case RGB_MATRIX_CYCLE_OUT_IN:
#    endif
#    ifdef ENABLE_RGB_MATRIX_CYCLE_OUT_IN_DUAL
        case RGB_MATRIX_CYCLE_OUT_IN_DUAL:
#    endif
#    ifdef ENABLE_RGB_MATRIX_CYCLE_PINWHEEL
        case RGB_MATRIX_CYCLE_PINWHEEL:
#    endif
#    ifdef ENABLE_RGB_MATRIX_CYCLE_SPIRAL
        case RGB_MATRIX_CYCLE_SPIRAL:
#    endif
#    ifdef ENABLE_RGB_MATRIX_DUAL_BEACON
        case RGB_MATRIX_DUAL_BEACON:
#    endif
#    ifdef ENABLE_RGB_MATRIX_RAINBOW_BEACON
        case RGB_MATRIX_RAINBOW_BEACON:
#    endif
#    ifdef ENABLE_RGB_MATRIX_RAINBOW_PINWHEELS
        case RGB_MATRIX_RAINBOW_PINWHEELS:
#    endif
#    ifdef ENABLE_RGB_MATRIX_FLOWER_BLOOMING
        case RGB_MATRIX_FLOWER_BLOOMING:
#    endif
#    ifdef ENABLE_RGB_MATRIX_SPLASH
        case RGB_MATRIX_SPLASH:
#    endif
#    ifdef ENABLE_RGB_MATRIX_MULTISPLASH
        case RGB_MATRIX_MULTISPLASH:
#    endif
#    ifdef ENABLE_RGB_MATRIX_JELLYBEAN_RAINDROPS
        case RGB_MATRIX_JELLYBEAN_RAINDROPS:
#    endif
#    ifdef ENABLE_RGB_MATRIX_PIXEL_RAIN
        case RGB_MATRIX_PIXEL_RAIN:
#    endif
#    ifdef ENABLE_RGB_MATRIX_PIXEL_FLOW
        case RGB_MATRIX_PIXEL_FLOW:
#    endif
#    ifdef ENABLE_RGB_MATRIX_TYPING_HEATMAP
        case RGB_MATRIX_TYPING_HEATMAP:
#    endif
#    ifdef ENABLE_RGB_MATRIX_DIGITAL_RAIN
        case RGB_MATRIX_DIGITAL_RAIN:
#    endif
            return false;
        default:
            return true;
    }
}

static bool lighting_is_green(void) {
    if (!rgb_matrix_is_enabled()) {
        return false;
    }
    uint8_t mode = rgb_matrix_get_mode();
#    ifdef ENABLE_RGB_MATRIX_DIGITAL_RAIN
    if (mode == RGB_MATRIX_DIGITAL_RAIN) {
        return true;
    }
#    endif
    if (!effect_uses_hue(mode)) {
        return false;
    }
    hsv_t hsv = rgb_matrix_get_hsv();
    return hsv.s >= 128 && hsv.h >= 64 && hsv.h <= 106;
}

static void set_caps_lock_led(void) {
    uint8_t led = g_led_config.matrix_co[GMK68_CAPS_LOCK_ROW][GMK68_CAPS_LOCK_COL];
    uint8_t val = rgb_matrix_get_val();
    if (val < GMK68_CAPS_LOCK_MIN_VAL) {
        val = GMK68_CAPS_LOCK_MIN_VAL;
    }
    if (lighting_is_green()) {
        rgb_matrix_set_color(led, val, 0, 0);
    } else {
        rgb_matrix_set_color(led, 0, val, 0);
    }
}

bool rgb_matrix_indicators_kb(void) {
    if (!rgb_matrix_indicators_user()) {
        return false;
    }
    if (host_keyboard_led_state().caps_lock) {
        set_caps_lock_led();
    }
#    ifdef GMK68_WIRELESS_ENABLE
    gmk68_wireless_indicators();
    gmk68_power_indicators();
#    endif
    return true;
}

static void caps_lock_off_task(void) {
    /* Lighting off: draw the indicator (all others off), and again every
     * 100 ms, since RGB Matrix flushes a blank frame when it turns off. The
     * battery display (wireless builds) is drawn the same way. */
    static bool     shown = false;
    static uint32_t last  = 0;
    bool            caps  = host_keyboard_led_state().caps_lock;
    bool            want  = caps;

#    ifdef GMK68_WIRELESS_ENABLE
    want = want || gmk68_power_battery_shown();
#    endif
    if (rgb_matrix_is_enabled() || rgb_matrix_get_suspend_state()) {
        shown = false;
        return;
    }
    if (!want && !shown) {
        return;
    }
    if (want == shown && timer_elapsed32(last) < 100) {
        return;
    }
    rgb_matrix_set_color_all(0, 0, 0);
    if (caps) {
        set_caps_lock_led();
    }
#    ifdef GMK68_WIRELESS_ENABLE
    gmk68_power_indicators();
#    endif
    rgb_matrix_update_pwm_buffers();
    shown = want;
    last  = timer_read32();
}
#endif

void housekeeping_task_kb(void) {
#ifdef RGB_MATRIX_ENABLE
    caps_lock_off_task();
#endif
#ifdef GMK68_WIRELESS_ENABLE
    gmk68_wireless_task();
    led_power(gmk68_power_leds_needed());
    gmk68_power_task(); /* last: on battery it lets the CPU sleep a tick */
#endif
}
