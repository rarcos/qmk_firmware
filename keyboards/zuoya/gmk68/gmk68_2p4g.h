// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* 2.4 GHz mode with the stock dongle (GMK68_2P4G_ENABLE): when it is used,
 * the keys that control it, pairing, and its indicator. See wireless.md. */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "action.h"

void gmk68_2p4g_init(void);
void gmk68_2p4g_task(void);
bool gmk68_2p4g_process_record(uint16_t keycode, keyrecord_t *record);
void gmk68_2p4g_indicators(void);
/* True while reports go to the dongle. */
bool gmk68_2p4g_active(void);
