// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* The platform's BLE host thread, shared by the 2.4 GHz link (its mode
 * switches run on it) and Bluetooth. */

#pragma once

#include <stdbool.h>

/* Starts the host thread, once; any thread may call it. */
bool gmk68_radio_start(void);

/* The host is up: Bluetooth saw it reach the working state (builds with
 * Bluetooth), or 300 ms passed since the start (builds without). */
bool gmk68_radio_ready(void);

/* Called by Bluetooth when the host reaches the working state. */
void gmk68_radio_set_ready(void);
