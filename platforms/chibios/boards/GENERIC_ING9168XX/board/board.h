// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/*
 * Generic INGCHIPS ING9168x board, for an app in the flash layout of the
 * ZUOYA GMK68 / PMO P75: INGCHIPS platform binary at 0x02002000, app at
 * 0x02027000, settings at 0x02069000, vendor USB bootloader at 0x02078000.
 * Pins are set up by QMK, nothing is configured here.
 */

#define BOARD_GENERIC_ING9168XX
#define BOARD_NAME "Generic INGCHIPS ING9168x"

#if !defined(_FROM_ASM_)
#    ifdef __cplusplus
extern "C" {
#    endif
void boardInit(void);
#    ifdef __cplusplus
}
#    endif
#endif /* _FROM_ASM_ */
