// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* The INGCHIPS platform calls the kernel (gen_os) from its own interrupt
 * handlers, so the kernel lock is PRIMASK and switching from ISRs goes
 * through PendSV. See the port's ing916_gen_os.c. */
#define CORTEX_SIMPLIFIED_PRIORITY TRUE

/* Periodic tick from SysTick on the 32768 Hz reference: 32768 / 32. */
#define CH_CFG_ST_FREQUENCY 1024
#define CH_CFG_ST_TIMEDELTA 0

/* gen_os allocates for the platform and starts its BLE host thread. */
#define CH_CFG_USE_HEAP TRUE
#define CH_CFG_USE_DYNAMIC TRUE
#define CH_CFG_USE_WAITEXIT TRUE
#define CH_CFG_USE_REGISTRY TRUE

/* A halt ends in the vendor USB bootloader (ing916_rescue.c). */
#define CH_CFG_SYSTEM_HALT_HOOK(reason)                  \
    {                                                    \
        extern void ing916RescueHaltHook(const char *r); \
        ing916RescueHaltHook(reason);                    \
    }

#include_next <chconf.h>
