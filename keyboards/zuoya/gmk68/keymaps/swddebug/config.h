// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* Debug build: GPIO3 (SWCLK) and GPIO4 (SWDIO) are left out of the matrix so
 * that SWD works while the firmware runs. The Up/Down and Left columns are
 * dead in this build. */
#undef MATRIX_COL_PINS
#define MATRIX_COL_PINS { GP37, GP36, GP21, GP22, GP0, GP14, GP13, GP12, GP31, GP35, GP34, GP33, GP32, GP15, NO_PIN, NO_PIN, GP2 }
