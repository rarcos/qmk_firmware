// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* WS2812 driver for the INGCHIPS ING916, on its AHB SPI controller (SPI0,
 * the QSPI block) with DMA, the way the GMK68's stock firmware drives its
 * LED chain.
 *
 * Each data bit becomes four SPI bits, 1110 for a one and 1000 for a zero,
 * so one 32-bit SPI word carries one colour byte. At an SPI clock near
 * 3.2 MHz a bit lasts about 1.25 us, with a high time of a quarter (zero)
 * or three quarters (one) of it. The SPI clock source can change with the
 * platform's clock setup, so the divider is computed from the clock the SDK
 * reports when the driver starts.
 *
 * The frame goes out by DMA, so ws2812_flush() returns at once. A flush
 * that comes while the previous frame is still on the wire, or before the
 * line has been low for the reset time, waits for it: the frame buffer is
 * the DMA source and must not change during a transfer. MOSI idles low
 * (every encoded word ends in a zero), which gives the reset pulse.
 *
 * Only DI is handled here. Power to the LEDs is the keyboard's business.
 */

#include "ws2812.h"
#include "gpio.h"
#include "timer.h"
#include "util.h"

#include "peripheral_dma.h"
#include "peripheral_pinctrl.h"
#include "peripheral_ssp.h"
#include "peripheral_sysctrl.h"

#ifndef WS2812_DI_PIN
#    error "WS2812_DI_PIN is not defined"
#endif

/* DMA channel used for the LED frames (the stock firmware uses 1). */
#ifndef WS2812_ING916_DMA_CHANNEL
#    define WS2812_ING916_DMA_CHANNEL 1
#endif

/* Target SPI clock: four SPI bits per WS2812 bit of WS2812_TIMING ns. */
#define WS2812_SPI_HZ (4000000000ULL / WS2812_TIMING)

#if defined(WS2812_RGBW)
#    define WS2812_CHANNELS 4
#else
#    define WS2812_CHANNELS 3
#endif

#define WS2812_WORDS (WS2812_LED_COUNT * WS2812_CHANNELS)

/* The SPI transfer count is 9 bits wide. */
_Static_assert(WS2812_WORDS <= 512, "too many LEDs for one SPI transfer");

ws2812_led_t ws2812_leds[WS2812_LED_COUNT];

static uint32_t       frame[WS2812_WORDS];
static DMA_Descriptor dma_desc __attribute__((aligned(8)));
static bool           started;
static uint32_t       last_start;

/* Chip pad number of a PAL line (GPIO1 holds the pads from 21 up). */
static uint8_t chip_pad(pin_t pin) {
    return (uint8_t)(PAL_PAD(pin) + ((PAL_PORT(pin) == IOPORT2) ? ING916_GPIO1_FIRST_PAD : 0U));
}

static uint32_t encode(uint8_t value) {
    uint32_t word = 0;
    for (int bit = 7; bit >= 0; bit--) {
        word = (word << 4) | (((value >> bit) & 1U) ? 0xEU : 0x8U);
    }
    return word;
}

/* Waits for the previous frame to leave the wire and for the reset time.
 * A frame of WS2812_WORDS words at WS2812_SPI_HZ takes 32 / WS2812_SPI_HZ s
 * a word: 2.2 ms for 68 LEDs. */
static void wait_previous_frame(void) {
    if (!started) {
        return;
    }
    const uint32_t frame_ms = (uint32_t)((WS2812_WORDS * 32ULL * 1000ULL) / WS2812_SPI_HZ) + 1U;
    while (apSSP_GetSPIActiveStatus(AHB_SSP0) && timer_elapsed32(last_start) <= frame_ms + 2U) {
    }
    /* At least one full millisecond after the frame for the reset pulse
     * (WS2812_TRST_US, 280 us by default). */
    while (timer_elapsed32(last_start) < frame_ms + 1U + (WS2812_TRST_US + 999U) / 1000U) {
    }
}

void ws2812_init(void) {
    SYSCTRL_ClearClkGateMulti((1UL << SYSCTRL_ITEM_AHB_SPI0) | (1UL << SYSCTRL_ITEM_APB_DMA) | (1UL << SYSCTRL_ITEM_APB_PinCtrl));

    /* DI low until the SPI controller drives it. */
    gpio_set_pin_output(WS2812_DI_PIN);
    gpio_write_pin_low(WS2812_DI_PIN);

    uint32_t clk = SYSCTRL_GetClk(SYSCTRL_ITEM_AHB_SPI0);
    /* SCLK = clk / (2 * (div + 1)), rounded to the nearest divider. */
    uint32_t div = (uint32_t)((clk + WS2812_SPI_HZ) / (2ULL * WS2812_SPI_HZ));
    div      = (div > 0U) ? div - 1U : 0U;
    if (div > 0xFFU) {
        div = 0xFFU;
    }

    apSSP_sDeviceControlBlock param = {
        .eSclkDiv         = (SPI_InterfaceTimingSclkDiv)div,
        .eSCLKPhase       = SPI_CPHA_ODD_SCLK_EDGES,
        .eSCLKPolarity    = SPI_CPOL_SCLK_LOW_IN_IDLE_STATES,
        .eLsbMsbOrder     = SPI_LSB_MOST_SIGNIFICANT_BIT_FIRST,
        .eDataSize        = SPI_DATALEN_32_BITS,
        .eMasterSlaveMode = SPI_SLVMODE_MASTER_MODE,
        .eReadWriteMode   = SPI_TRANSMODE_WRITE_ONLY,
        .eQuadMode        = SPI_DUALQUAD_REGULAR_MODE,
        .eWriteTransCnt   = WS2812_WORDS,
        .eReadTransCnt    = 1,
        .eAddrEn          = SPI_ADDREN_DISABLE,
        .eCmdEn           = SPI_CMDEN_DISABLE,
        .eInterruptMask   = 0,
        .TxThres          = 4,
        .RxThres          = 0,
        .SlaveDataOnly    = SPI_SLVDATAONLY_DISABLE,
        .eAddrLen         = SPI_ADDRLEN_1_BYTE,
        .eMOSI_Dir        = SPI_MOSI_UNI_DIR_MODE,
    };
    apSSP_DeviceParametersSet(AHB_SSP0, &param);
    apSSP_SetTxDmaEn(AHB_SSP0, 1);

    DMA_Reset(1);
    DMA_Reset(0);
    SYSCTRL_SelectUsedDmaItems(1UL << SYSCTRL_DMA_SPI0_TX);

    /* Hand DI to the SPI controller. */
    PINCTRL_SetPadMux(chip_pad(WS2812_DI_PIN), IO_SOURCE_SPI0_MOSI_OUT);

    started = false;
}

void ws2812_set_color(int index, uint8_t red, uint8_t green, uint8_t blue) {
    ws2812_leds[index].r = red;
    ws2812_leds[index].g = green;
    ws2812_leds[index].b = blue;
#if defined(WS2812_RGBW)
    ws2812_rgb_to_rgbw(&ws2812_leds[index]);
#endif
}

void ws2812_set_color_all(uint8_t red, uint8_t green, uint8_t blue) {
    for (int i = 0; i < WS2812_LED_COUNT; i++) {
        ws2812_set_color(i, red, green, blue);
    }
}

void ws2812_flush(void) {
    wait_previous_frame();

    /* The bytes go out in the order of ws2812_led_t, which follows
     * WS2812_BYTE_ORDER. */
    const uint8_t *src = (const uint8_t *)ws2812_leds;
    for (int i = 0; i < WS2812_WORDS; i++) {
        frame[i] = encode(src[i]);
    }

    /* No DMA interrupts: completion is read from the SPI status. */
    const uint32_t options = (1UL << DMA_DESC_OPTION_BIT_DISABLE_TERMINAL_COUNT_INT) | (1UL << DMA_DESC_OPTION_BIT_DISABLE_ERROR_INT) | (1UL << DMA_DESC_OPTION_BIT_DISABLE_ABORT_INT) | DMA_MAKE_BURST_SIZE_OPTION(2);
    if (DMA_PrepareMem2Peripheral(&dma_desc, SYSCTRL_DMA_SPI0_TX, frame, sizeof(frame), DMA_ADDRESS_INC, options) != 0) {
        return;
    }
    DMA_EnableChannel(WS2812_ING916_DMA_CHANNEL, &dma_desc);

    /* Writing the command register starts the SPI transfer. */
    apSSP_SetTransferControlWrTranCnt(AHB_SSP0, WS2812_WORDS);
    apSSP_WriteCmd(AHB_SSP0, 0, 0);

    last_start = timer_read32();
    started    = true;
}
