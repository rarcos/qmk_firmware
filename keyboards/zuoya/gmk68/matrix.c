// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* Key matrix read by the ING916's key scanner (KEYSCAN), as the stock
 * firmware reads it, instead of QMK driving the rows itself.
 *
 * The scanner drives the rows high in turn, reads the pulled-down columns
 * (ROW2COL), debounces in hardware, and pushes one FIFO entry per pressed
 * key on every scan cycle (column in bits 0-4, row in bits 5-9, scanner
 * indices), then an entry with bit 10 set that ends the cycle. A cycle is
 * the whole matrix, so the matrix is rebuilt from each complete cycle; a
 * FIFO that overflowed is drained and the next complete cycle is used.
 *
 * The rows and columns are QMK's MATRIX_ROW_PINS / MATRIX_COL_PINS; each pad
 * can only be a given scanner row or column, from the stock firmware's
 * tables below. A column that is NO_PIN is not scanned (the swddebug build
 * leaves GPIO3/4 to SWD that way).
 *
 * Built unless the keymap sets GMK68_KEYSCAN = no (post_rules.mk); then
 * QMK scans the GPIOs. */

#include <string.h>
#include "quantum.h"
#include "matrix.h"
#include "gmk68_keyscan.h"

#include "peripheral_keyscan.h"
#include "peripheral_pinctrl.h"
#include "peripheral_sysctrl.h"
#include "peripheral_gpio.h"

/* Scanner clock: the slow clock (24 MHz) divided by this. */
#ifndef GMK68_KEYSCAN_CLK_DIV
#    define GMK68_KEYSCAN_CLK_DIV 2
#endif
/* Scan interval, in scanner clocks (the stock firmware uses 4800, and 12000
 * with more than 6 keys down). */
#ifndef GMK68_KEYSCAN_INTERVAL
#    define GMK68_KEYSCAN_INTERVAL 12000
#endif
/* Release time and debounce count: the stock firmware's values (its
 * release time, 0x12C0, is cut to the field's 11 bits). */
#ifndef GMK68_KEYSCAN_RELEASE_TIME
#    define GMK68_KEYSCAN_RELEASE_TIME 0x2C0
#endif
#ifndef GMK68_KEYSCAN_DEBOUNCE
#    define GMK68_KEYSCAN_DEBOUNCE 220
#endif
/* Scanning before QMK's first read, so that keys held at power-up have
 * passed the scanner's debounce (bootmagic reads them at once). */
#ifndef GMK68_KEYSCAN_STARTUP_MS
#    define GMK68_KEYSCAN_STARTUP_MS 50
#endif
/* No end of cycle for this long: the matrix is taken as all released. */
#ifndef GMK68_KEYSCAN_TIMEOUT_MS
#    define GMK68_KEYSCAN_TIMEOUT_MS 50
#endif

#define KEYSCAN_END_OF_CYCLE 0x400U
#define KEYSCAN_NONE 0xFFU

gmk68_keyscan_stats_t gmk68_keyscan_stats;

static const pin_t row_pins[MATRIX_ROWS] = MATRIX_ROW_PINS;
static const pin_t col_pins[MATRIX_COLS] = MATRIX_COL_PINS;

/* Scanner index to matrix index. */
static uint8_t row_of[KEY_OUT_ROW_NUMBER];
static uint8_t col_of[KEY_IN_COL_NUMBER];

static matrix_row_t pending[MATRIX_ROWS];
static matrix_row_t scanned[MATRIX_ROWS];
static bool         in_cycle;
static uint8_t      entries;
static uint32_t     last_end;

static uint8_t chip_pad(pin_t pin) {
    return (uint8_t)(PAL_PAD(pin) + ((PAL_PORT(pin) == IOPORT2) ? ING916_GPIO1_FIRST_PAD : 0U));
}

/* Scanner row / column of a pad, as the stock GMK68 firmware assigns them. */
static int scanner_row(uint8_t pad) {
    switch (pad) {
        case 7:
        case 8:
        case 9:
        case 10:
            return pad;
        case 38:
            return 12;
        case 39:
            return 13;
        default:
            return -1;
    }
}

static int scanner_col(uint8_t pad) {
    switch (pad) {
        case 0:
        case 1:
        case 2:
        case 3:
        case 4:
        case 12:
        case 13:
        case 14:
        case 15:
            return pad;
        case 31:
            return 5;
        case 32:
            return 6;
        case 33:
            return 7;
        case 34:
            return 8;
        case 35:
            return 9;
        case 36:
            return 10;
        case 37:
            return 11;
        case 21:
            return 18;
        case 22:
            return 19;
        default:
            return -1;
    }
}

/* Reads the FIFO. Returns true when a complete cycle replaced `scanned`. */
static bool keyscan_poll(void) {
    bool done = false;

    if (KEYSCAN_GetIntStateFifoFullRaw()) {
        /* Entries were lost: the cycle being read is incomplete. */
        gmk68_keyscan_stats.overflows++;
        in_cycle = false;
    }
    /* Bounded, in case the FIFO refills as fast as it is read. */
    for (int n = 0; n < 64 && !KEYSCAN_GetIntStateFifoEmptyRaw(); n++) {
        uint16_t data = KEYSCAN_GetKeyData();
        if ((data & KEYSCAN_END_OF_CYCLE) != 0U) {
            gmk68_keyscan_stats.cycles++;
            if (in_cycle) {
                memcpy(scanned, pending, sizeof(scanned));
                done = true;
                if (entries > gmk68_keyscan_stats.max_entries) {
                    gmk68_keyscan_stats.max_entries = entries;
                }
            }
            memset(pending, 0, sizeof(pending));
            entries  = 0;
            in_cycle = true;
            last_end = timer_read32();
        } else {
            gmk68_keyscan_stats.entries++;
            entries++;
            uint8_t ri  = (data >> 5) & 0x1FU;
            uint8_t ci  = data & 0x1FU;
            uint8_t row = (ri < KEY_OUT_ROW_NUMBER) ? row_of[ri] : KEYSCAN_NONE;
            uint8_t col = (ci < KEY_IN_COL_NUMBER) ? col_of[ci] : KEYSCAN_NONE;
            if (row != KEYSCAN_NONE && col != KEYSCAN_NONE) {
                pending[row] |= (matrix_row_t)1 << col;
            }
        }
    }

    if (!done && timer_elapsed32(last_end) > GMK68_KEYSCAN_TIMEOUT_MS) {
        /* The scanner stopped reporting: don't leave keys held. */
        last_end = timer_read32();
        for (uint8_t r = 0; r < MATRIX_ROWS; r++) {
            if (scanned[r] != 0) {
                memset(scanned, 0, sizeof(scanned));
                gmk68_keyscan_stats.timeouts++;
                done = true;
                break;
            }
        }
    }
    return done;
}

static void keyscan_start(void);

void matrix_init_custom(void) {
    keyscan_start();

    /* Scan for a while before QMK's first read, so bootmagic sees the keys
     * held at power-up. */
    last_end       = timer_read32();
    uint32_t start = timer_read32();
    while (timer_elapsed32(start) < GMK68_KEYSCAN_STARTUP_MS) {
        keyscan_poll();
    }
}

static void keyscan_start(void) {
    static KEYSCAN_InColList  cols[MATRIX_COLS];
    static KEYSCAN_OutRowList rows[MATRIX_ROWS];
    int                       ncols = 0, nrows = 0;

    memset(row_of, KEYSCAN_NONE, sizeof(row_of));
    memset(col_of, KEYSCAN_NONE, sizeof(col_of));
    for (uint8_t r = 0; r < MATRIX_ROWS; r++) {
        int idx = (row_pins[r] == NO_PIN) ? -1 : scanner_row(chip_pad(row_pins[r]));
        if (idx >= 0) {
            rows[nrows++] = (KEYSCAN_OutRowList){.out_row = (KEYSCAN_OutRowIndex_t)idx, .gpio = (GIO_Index_t)chip_pad(row_pins[r])};
            row_of[idx]   = r;
        }
    }
    for (uint8_t c = 0; c < MATRIX_COLS; c++) {
        int idx = (col_pins[c] == NO_PIN) ? -1 : scanner_col(chip_pad(col_pins[c]));
        if (idx >= 0) {
            cols[ncols++] = (KEYSCAN_InColList){.in_col = (KEYSCAN_InColIndex_t)idx, .gpio = (GIO_Index_t)chip_pad(col_pins[c])};
            col_of[idx]   = c;
        }
    }

    SYSCTRL_ClearClkGateMulti((1UL << SYSCTRL_ITEM_APB_KeyScan) | (1UL << SYSCTRL_ITEM_APB_PinCtrl));
    SYSCTRL_SelectKeyScanClk((SYSCTRL_ClkMode)GMK68_KEYSCAN_CLK_DIV);

    KEYSCAN_SetStateStruct set = {
        .col               = cols,
        .col_num           = ncols,
        .row               = rows,
        .row_num           = nrows,
        .fifo_num_trig_int = 1,
        .dma_num_trig_int  = 0,
        .loop_num_trig_int = 0,
        .dma_en            = 0,
        .int_trig_en       = 0,
        .int_loop_en       = 0,
        .release_time      = GMK68_KEYSCAN_RELEASE_TIME,
        .scan_interval     = GMK68_KEYSCAN_INTERVAL,
        .debounce_counter  = GMK68_KEYSCAN_DEBOUNCE,
    };
    KEYSCAN_Initialize(&set);
}

/* Sleep (gmk68_power.c): the scanner stops and the matrix becomes a wake-up
 * source, as the stock firmware sets it (matrix_gpio_sleep_config and
 * matrix_gpio_wake_config): every row driven high, every column an input
 * pulled down, so that any key pulls its column high. The columns raise a
 * GPIO interrupt on a rising edge (a plain sleep) and wake the chip from deep
 * sleep while high. */
void gmk68_matrix_sleep(void) {
    KEYSCAN_SetScannerEn(0);
    for (uint8_t r = 0; r < MATRIX_ROWS; r++) {
        if (row_pins[r] != NO_PIN) {
            uint8_t pad = chip_pad(row_pins[r]);
            PINCTRL_SetPadMux(pad, IO_SOURCE_GPIO);
            PINCTRL_Pull(pad, PINCTRL_PULL_DISABLE);
            GIO_WriteValue((GIO_Index_t)pad, 1);
            GIO_SetDirection((GIO_Index_t)pad, GIO_DIR_OUTPUT);
        }
    }
    for (uint8_t c = 0; c < MATRIX_COLS; c++) {
        if (col_pins[c] != NO_PIN) {
            uint8_t pad = chip_pad(col_pins[c]);
            PINCTRL_SetPadMux(pad, IO_SOURCE_GPIO);
            PINCTRL_Pull(pad, PINCTRL_PULL_DOWN);
            GIO_SetDirection((GIO_Index_t)pad, GIO_DIR_INPUT);
            GIO_ConfigIntSource((GIO_Index_t)pad, GIO_INT_EN_LOGIC_HIGH_OR_RISING_EDGE, GIO_INT_EDGE);
            GIO_EnableDeepSleepWakeupSource((GIO_Index_t)pad, 1, GIO_WAKEUP_MODE_HIGH_LEVEL, PINCTRL_PULL_DOWN);
        }
    }
}

/* A key is down (the matrix as set by gmk68_matrix_sleep()). */
bool gmk68_matrix_any_pressed(void) {
    for (uint8_t c = 0; c < MATRIX_COLS; c++) {
        if (col_pins[c] != NO_PIN && GIO_ReadValue((GIO_Index_t)chip_pad(col_pins[c]))) {
            return true;
        }
    }
    return false;
}

/* Back from sleep: the scanner again, which also takes the pads back. A key
 * held since the wake-up is seen once the scanner has debounced it. */
void gmk68_matrix_wake(void) {
    for (uint8_t c = 0; c < MATRIX_COLS; c++) {
        if (col_pins[c] != NO_PIN) {
            uint8_t pad = chip_pad(col_pins[c]);
            GIO_EnableDeepSleepWakeupSource((GIO_Index_t)pad, 0, 0, PINCTRL_PULL_DOWN);
            GIO_ConfigIntSource((GIO_Index_t)pad, 0, GIO_INT_EDGE);
        }
    }
    for (uint8_t r = 0; r < MATRIX_ROWS; r++) {
        if (row_pins[r] != NO_PIN) {
            GIO_SetDirection((GIO_Index_t)chip_pad(row_pins[r]), GIO_DIR_INPUT);
        }
    }
    keyscan_start();
    in_cycle = false;
    entries  = 0;
    last_end = timer_read32();
}

bool matrix_scan_custom(matrix_row_t current_matrix[]) {
    /* Compared every time, not only after a new cycle: the first read must
     * get what the start-up scans found. */
    keyscan_poll();
    bool changed = memcmp(current_matrix, scanned, sizeof(scanned)) != 0;
    if (changed) {
        memcpy(current_matrix, scanned, sizeof(scanned));
    }
    return changed;
}
