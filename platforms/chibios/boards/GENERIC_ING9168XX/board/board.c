// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#include <hal.h>
#include "ing916_gen_os.h"
#include "ing916_rescue.h"

/* Runs on the platform's stack before the platform starts ChibiOS. A crash
 * (fault, platform assertion, ChibiOS halt) then ends in the vendor USB
 * bootloader, where the keyboard can be reflashed, instead of a dead board.
 * A keyboard that defines its own ing916_app_init() must call
 * ing916RescueInit() itself. */
void ing916_app_init(void) {
    ing916RescueInit();
}

/* Clocks are set up by the platform before the app starts. */
void __early_init(void) {}

void boardInit(void) {}
