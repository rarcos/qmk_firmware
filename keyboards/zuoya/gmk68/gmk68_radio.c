// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ch.h"
#include "ing916_gen_os.h"
#include "gmk68_radio.h"

/* Without Bluetooth nothing reports the host's state: the 2.4 GHz link
 * waited this long in its tests. With it, this is only a fallback. */
#ifdef GMK68_BLE_ENABLE
#    define READY_DELAY_MS 2000
#else
#    define READY_DELAY_MS 300
#endif

static bool          started;
static volatile bool failed;
static volatile bool ready;
static systime_t     start_time;

bool gmk68_radio_start(void) {
    bool first;

    chSysLock();
    first = !started;
    if (first) {
        started    = true;
        start_time = chVTGetSystemTimeX();
    }
    chSysUnlock();
    if (first && !ing916BleStart()) {
        failed = true;
    }
    return !failed;
}

bool gmk68_radio_ready(void) {
    if (ready) {
        return true;
    }
    if (started && !failed && TIME_I2MS(chVTTimeElapsedSinceX(start_time)) >= READY_DELAY_MS) {
        ready = true;
    }
    return ready;
}

void gmk68_radio_set_ready(void) {
    ready = true;
}
