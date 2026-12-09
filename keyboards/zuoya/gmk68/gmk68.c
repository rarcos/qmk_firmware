// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quantum.h"
#include "usb_main.h"
#include "platform_api.h"
#include "ing916_rescue.h"
#include "peripheral_sysctrl.h"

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
 * while the keyboard is awake and switched off in USB suspend. */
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

void suspend_power_down_kb(void) {
    suspend_power_down_user();
    led_power(false);
}

void suspend_wakeup_init_kb(void) {
    led_power(true);
    suspend_wakeup_init_user();
}
