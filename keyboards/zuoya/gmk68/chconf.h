// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include_next <chconf.h>

#ifdef GMK68_WIRELESS_ENABLE
/* Wireless builds let the chip sleep, and deep sleep, while the keyboard
 * sleeps (gmk68_power.c): the idle thread hands its idle time to the
 * platform (the port's ing916_power.c), which does nothing until
 * ing916PowerStart(). The platform's sleep runs on the idle thread's stack. */
#    undef CH_CFG_IDLE_LOOP_HOOK
#    define CH_CFG_IDLE_LOOP_HOOK()               \
        {                                         \
            extern void ing916PowerIdle(void);    \
            ing916PowerIdle();                    \
        }
#    define PORT_IDLE_THREAD_STACK_SIZE 1024
/* The power saving's steps, into the trace that survives a reset
 * (gmk68_power.c, via_test.py trace). Expanded in ing916_power.c only. */
#    define ING916_POWER_TRACE(point, value)                     \
        do {                                                      \
            extern void gmk68_trace(uint32_t p, uint32_t v);      \
            gmk68_trace((point), (value));                        \
        } while (0)
#endif
