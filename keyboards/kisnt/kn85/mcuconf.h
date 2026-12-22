// Copyright 2026 Ricardo Arcos (@rarcos)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include_next <mcuconf.h>

/* UART2 (A1 TX, A0 RX) talks to the CH582F radio */
#undef SN32_SERIAL_USE_UART2
#define SN32_SERIAL_USE_UART2 TRUE

/* The CH582F link must preempt the shared-matrix PWM ISR (CT16B1, priority 2): at the
 * default priority 3, UART RX overran on ~1/3 of packets while typing (measured 2026-12-06). */
#undef SN32_SERIAL_UART2_PRIORITY
#define SN32_SERIAL_UART2_PRIORITY 1
