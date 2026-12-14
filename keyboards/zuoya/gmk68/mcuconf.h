// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include_next <mcuconf.h>

/* ADCD1, the SAR ADC, for the battery level (wireless builds). */
#ifdef GMK68_WIRELESS_ENABLE
#    undef ING916_ADC_USE_SADC
#    define ING916_ADC_USE_SADC TRUE
#endif
