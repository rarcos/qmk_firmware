// Copyright 2026 Ricardo Arcos (@rarcos)
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Deep sleep on battery.
 *
 * After KN85_SLEEP_TIMEOUT_MS without input, in a wireless mode and with no USB power, the MCU
 * turns every LED off, arms GPIO wake-up interrupts and stops, the same way the stock firmware
 * does (@0x0a10 / 0x0bd4 / 0x0c36):
 *   - matrix rows D6..D11 driven low, key/LED columns pulled up -> any key pulls a column low
 *     (the direction QMK scans in; stock's rows-pulled-up variant reads all rows low here),
 *   - wake on: a key (columns), the mode / Win-Mac switches (A4, A6, A7, both edges) and USB
 *     power being plugged in (B11, both edges),
 *   - system clock moved to the internal low-speed RC, PMU sleep mode, WFI.
 * On wake-up the MCU is simply reset, so nothing has to be restored; the key that woke it is
 * not sent.
 */

#include "kn85.h"
#include <hal.h>

#ifndef KN85_SLEEP_TIMEOUT_MS
#    define KN85_SLEEP_TIMEOUT_MS (10UL * 60 * 1000)
#endif

#define ROWS_MASK_D 0x0FC0u        // D6..D11: key matrix rows
#define COLS_MASK_C 0x9FFFu        // C0..C12, C15: LED/key columns
#define COLS_MASK_B 0xA000u        // B13, B15: LED/key columns
#define SINKS_MASK_A 0xFF00u       // A8..A15: LED sinks
#define SINKS_MASK_B 0x44FFu       // B0..B7, B10, B14: LED sinks (and B6, which stock also drives)
#define SINKS_MASK_D 0x0038u       // D3..D5
#define WAKE_SWITCH_MASK_A 0x00D0u // A4 Win/Mac, A6/A7 mode switch
#define WAKE_USB_MASK_B 0x0800u    // B11 USB power present

static bool sleep_allowed(void) {
    if (kn85_wireless_mode() == KN85_MODE_WIRED) return false;
    if (kn85_charger_connected()) return false;
    if (kn85_wireless_pairing()) return false;
    return last_input_activity_elapsed() >= KN85_SLEEP_TIMEOUT_MS;
}

static void __attribute__((noreturn)) kn85_deep_sleep(void) {
    __disable_irq(); // nothing runs any more; a pending wake-up IRQ still ends the WFI
    SysTick->CTRL = 0;
    NVIC->ICER[0] = 0xFFFFFFFFu;

    // LED driver off: stop the PWM timer and give the column pins back to the GPIO block.
    SN_CT16B1->TMRCTRL  = 0;
    SN_CT16B1->PWMIOENB = 0;
    SN_CT16B1->PWMENB   = 0;

    // LED sinks off (outputs, low).
    SN_GPIO0->BCLR = SINKS_MASK_A;
    SN_GPIO0->MODE |= SINKS_MASK_A;
    SN_GPIO1->BCLR = SINKS_MASK_B;
    SN_GPIO1->MODE |= SINKS_MASK_B;
    SN_GPIO3->BCLR = SINKS_MASK_D;
    SN_GPIO3->MODE |= SINKS_MASK_D;

    // Rows: outputs, low.
    SN_GPIO3->BCLR = ROWS_MASK_D;
    SN_GPIO3->MODE |= ROWS_MASK_D;

    // Columns: inputs with pull-up (CFG 00), falling-edge interrupt.
    SN_GPIO2->MODE &= ~COLS_MASK_C;
    SN_GPIO2->CFG &= ~0xC3FFFFFFu; // CFG0..CFG12, CFG15
    SN_GPIO2->IS &= ~COLS_MASK_C;
    SN_GPIO2->IBS &= ~COLS_MASK_C;
    SN_GPIO2->IEV &= ~COLS_MASK_C;
    SN_GPIO2->IE = COLS_MASK_C;
    SN_GPIO1->MODE &= ~COLS_MASK_B;
    SN_GPIO1->CFG &= ~0xCC000000u; // CFG13, CFG15
    SN_GPIO1->IS &= ~COLS_MASK_B;
    SN_GPIO1->IBS &= ~COLS_MASK_B;
    SN_GPIO1->IEV &= ~COLS_MASK_B;
    SN_GPIO3->IE = 0;

    // Switches and USB power: any edge.
    SN_GPIO0->IS &= ~WAKE_SWITCH_MASK_A;
    SN_GPIO0->IBS |= WAKE_SWITCH_MASK_A;
    SN_GPIO0->IE = WAKE_SWITCH_MASK_A;
    SN_GPIO1->IS &= ~WAKE_USB_MASK_B;
    SN_GPIO1->IBS |= WAKE_USB_MASK_B;
    SN_GPIO1->IE = WAKE_USB_MASK_B | COLS_MASK_B;

    for (volatile uint32_t i = 0; i < 2000; i++) {
    } // let the columns settle on their pull-ups
    SN_GPIO0->IC  = 0xFFFFu;
    SN_GPIO1->IC  = 0xFFFFu;
    SN_GPIO2->IC  = 0xFFFFu;
    SN_GPIO3->IC  = 0xFFFFu;
    NVIC->ICPR[0] = 0xFFFFFFFFu;
    NVIC->ISER[0] = (1u << P2_IRQn) | (1u << P1_IRQn) | (1u << P0_IRQn);

    // A key already held (column low): don't sleep, just restart.
    if ((SN_GPIO2->DATA & COLS_MASK_C) == COLS_MASK_C && (SN_GPIO1->DATA & COLS_MASK_B) == COLS_MASK_B) {
        // System clock to the internal low-speed RC, slow AHB, flash low-power mode, IHRC off (stock @0x0bd4).
        SN_SYS0->CLKCFG = 1;
        while ((SN_SYS0->CLKCFG & 0x70u) != 0x10u) {
        }
        SN_SYS0->AHBCP   = 2;
        SN_FLASH->LPCTRL = 0x5AFA0002u;
        SN_SYS0->ANBCTRL = 0;

        SN_PMU->CTRL = 4; // sleep mode, as the stock firmware
        __WFI();
    }
    NVIC_SystemReset();
    while (true) {
    }
}

void kn85_sleep_task(void) {
    if (sleep_allowed()) {
        kn85_deep_sleep();
    }
}
