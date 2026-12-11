// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* GMK68_SWD_FREE (debug builds of any keymap, e.g. EXTRAFLAGS=-DGMK68_SWD_FREE):
 * leave GPIO3 (SWCLK) and GPIO4 (SWDIO) out of the matrix, as the swddebug
 * keymap does, so that SWD works while the firmware runs; Up/Down and Left
 * are dead. */
#ifdef GMK68_SWD_FREE
#    undef MATRIX_COL_PINS
#    define MATRIX_COL_PINS \
        { GP37, GP36, GP21, GP22, GP0, GP14, GP13, GP12, GP31, GP35, GP34, GP33, GP32, GP15, NO_PIN, NO_PIN, GP2 }
#endif
