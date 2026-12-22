// Copyright 2026 Ricardo Arcos (@rarcos)
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/*
 * Kisnt KN85 (HFD1101KBA == Sonix SN32F248B)
 *
 * Everything below was recovered from the stock firmware v1.09
 * (resource 4000 of the vendor ISP updater shipped inside the
 * "Kisnt KN85 Retro Beige Driver 1.0.3.0" installer).
 *
 * LED columns are shared with the key matrix columns (CT16B1 hardware PWM,
 * channels 20..8, 23, 7, 5 -> C12..C0, C15, B15, B13; PWM mode 1 = active low).
 *
 * RGB sink pins per matrix row (from the stock scan; the list below is in driver slot order).
 *   row 0: R=A10 G=A8  B=A9
 *   row 1: R=A13 G=A11 B=A12
 *   row 2: R=B0  G=A14 B=A15
 *   row 3: R=B3  G=B1  B=B2
 *   row 4: R=B5  G=B4  B=B7
 *   row 5: R=B10 G=D3  B=B14
 * Sinks are driven active high (stock firmware sets them via GPIO BSET).
 */
/*
 * The driver scans 18 slots; slot n lights row k = (n + 1) / 3 (mod 6) with channel B, G, R for
 * n % 3 == 0, 1, 2. With SN32F2XX_PWM_RESTART_PER_ROW each slot shows its own data, so the list
 * below is in slot order: B0 G0 R1 B1 G1 R2 B2 G2 R3 B3 G3 R4 B4 G4 R5 B5 G5 R0.
 * (Without the restart, PWM values lagged one slot: each row's green sink was enabled by the row
 * below's data and the next row's red leaked in, hence stray colours and a dead row-5 green.)
 */
#define SN32F2XX_PWM_RESTART_PER_ROW
#define SN32F2XX_RGB_MATRIX_ROW_PINS {A9, A8, A13, A12, A11, B0, A15, A14, B3, B2, B1, B5, B7, B4, B10, B14, D3, A10}
