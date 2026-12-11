// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* USB, 2.4 GHz and Bluetooth: which one reports go to, and the keys and
 * indicators for it (gmk68_wireless.c). */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "action.h"

void gmk68_wireless_init(void);
void gmk68_wireless_task(void);
bool gmk68_wireless_process_record(uint16_t keycode, keyrecord_t *record);
void gmk68_wireless_indicators(void);
