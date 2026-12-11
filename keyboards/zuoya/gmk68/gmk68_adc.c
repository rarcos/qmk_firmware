// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* The SDK's ADC driver (lib/chibios-ing916, from INGCHIPS's Apache-2.0
 * SDK), for the battery level, with one change: its calibration reads the
 * chip's factory data through eflash.c, whose getters rewrite the factory
 * data sector at 0x02001000 when they find no valid copy there. The
 * keyboard must never write that sector, so the driver gets read-only
 * getters instead: without a valid copy (the stock firmware made one), the
 * ADC runs uncalibrated and gmk68_power.c uses nominal values. */

#include <stdint.h>
#include "eflash.h"

static int gmk68_factory_data_ready(void);
static const factory_calib_data_t *gmk68_factory_calib_data(void);
static const void *gmk68_adc_calib_data(void);

#define flash_prepare_factory_data gmk68_factory_data_ready
#define flash_get_factory_calib_data gmk68_factory_calib_data
#define flash_get_adc_calib_data gmk68_adc_calib_data
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wparentheses"
#include "peripheral_adc.c"
#pragma GCC diagnostic pop
#undef flash_prepare_factory_data
#undef flash_get_factory_calib_data
#undef flash_get_adc_calib_data

/* As eflash.c lays the copy out and checks it. */
#define FACTORY_DATA_LOC (0x02000000U + 0x1000U)
#define MAGIC_0 0x494e4743U
#define MAGIC_1 0x48495053U
#define EXTRA_DATA_LEN 320U

#pragma pack(push, 1)
typedef struct {
    die_info_t           die_info;
    factory_calib_data_t calib;
} gmk68_factory_data_t;
#pragma pack(pop)

#define FT_CHECK_LEN (((sizeof(gmk68_factory_data_t) + EXTRA_DATA_LEN) + 3U) & ~4U)

static int gmk68_factory_data_ready(void) {
    const die_info_t *p   = (const die_info_t *)FACTORY_DATA_LOC;
    const uint32_t   *w   = (const uint32_t *)FACTORY_DATA_LOC;
    uint32_t          sum = 0;

    if (p->cid[0] != MAGIC_0 || p->cid[1] != MAGIC_1) {
        return 1;
    }
    for (uint32_t i = 0; i < (FT_CHECK_LEN >> 2); i++) {
        sum += w[i];
    }
    return sum == *(const uint32_t *)(FACTORY_DATA_LOC + FT_CHECK_LEN) ? 0 : 1;
}

static const factory_calib_data_t *gmk68_factory_calib_data(void) {
    return gmk68_factory_data_ready() == 0 ? &((const gmk68_factory_data_t *)FACTORY_DATA_LOC)->calib : NULL;
}

static const void *gmk68_adc_calib_data(void) {
    return gmk68_factory_data_ready() == 0 ? (const void *)(FACTORY_DATA_LOC + sizeof(gmk68_factory_data_t)) : NULL;
}

/* Whether the factory calibration is there (for the counters). */
int gmk68_adc_factory_ready(void) {
    return gmk68_factory_data_ready() == 0;
}
