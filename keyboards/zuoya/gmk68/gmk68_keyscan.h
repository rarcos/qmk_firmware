// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Key scanner counters (matrix.c), for keymaps and debuggers. */
typedef struct {
    uint32_t cycles;      /* scan cycles read (end-of-cycle entries) */
    uint32_t entries;     /* key entries read */
    uint32_t overflows;   /* FIFO found full: a cycle was lost */
    uint32_t timeouts;    /* no end of cycle for GMK68_KEYSCAN_TIMEOUT_MS with keys held */
    uint32_t max_entries; /* most keys seen in one cycle */
} gmk68_keyscan_stats_t;

extern gmk68_keyscan_stats_t gmk68_keyscan_stats;

/* Sleep (gmk68_power.c): the matrix as a wake-up source instead of the
 * scanner, and back. */
void gmk68_matrix_sleep(void);
void gmk68_matrix_wake(void);
bool gmk68_matrix_any_pressed(void);
