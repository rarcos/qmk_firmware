// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* The battery level (gmk68_power.c, wireless builds) reads the ADC through
 * the ChibiOS port's ADC driver. */
#ifdef GMK68_WIRELESS_ENABLE
#    define HAL_USE_ADC TRUE
#endif

#include_next <halconf.h>
