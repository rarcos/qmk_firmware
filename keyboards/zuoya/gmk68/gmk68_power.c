// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* Battery level and power saving, in wireless builds.
 *
 * Battery (as the stock firmware measures it, decompiled/README.md): the
 * battery voltage, halved by a divider, on ADC channel 4; 15 samples, their
 * median, times 2; 3.1 V is 0 % and 4.1 V is 100 %, linear. GPIO30 is high
 * with USB power (the charger's input), GPIO23 (pulled up) is the charger's
 * status, low once charged. The reported level only goes down on battery
 * and only up on USB power, by 1 % a measurement, so that the load and the
 * charging current don't make it jump; full charge reads 100 %.
 *
 * Power saving, on battery only (no USB power):
 *  - QMK's main loop sleeps a tick (1 ms) each time round, and the idle
 *    thread waits for interrupts (WFI), so the CPU stops between scans
 *    instead of spinning;
 *  - the LED chain's power is cut whenever nothing is lit: lighting off
 *    (and no Caps Lock indicator or battery display), or no key pressed for
 *    GMK68_LIGHTS_IDLE_MS (the lighting comes back with the next key);
 *  - after GMK68_SLEEP_IDLE_MS without keys the radio sleeps too: Bluetooth
 *    disconnects and waits for a key (gmk68_ble.c), the 2.4 GHz link stops;
 *    the next key reconnects (that key itself is lost);
 *  - once the radio is quiet too (no connection, no advertising), the chip
 *    sleeps: the key scanner stops, the matrix and the USB cable's VBUS
 *    (GPIO30) become wake-up sources, and the main loop waits for them
 *    while the platform (the port's ing916_power.c) puts the chip into deep
 *    sleep between timers. A key or the cable wakes it: the scanner, ADC,
 *    LED driver and USB start again, and the key goes through QMK as above.
 *    The stock firmware sleeps the same way (decompiled/README.md).
 *
 * Fn + B (or QK_KB_1, VIA 0x7E01) shows the level on the number row for
 * 3 s: one key per 10 %, green above 50 %, yellow above 20 %, red below;
 * blinking while charging. */

#include "quantum.h"
#include "usb_main.h"
#include "ch.h"
#include "hal.h"
#include "platform_api.h"
#include "ing916_gen_os.h"
#include "ll_api.h"
#if defined(GMK68_2P4G_ENABLE) && !defined(GMK68_2P4G_CLOSED_LIB)
#    include "ing916_2p4g.h"
#endif
#include "ing916_power.h"
#include "ing916_irq.h"
#include "peripheral_gpio.h"
#include "peripheral_pinctrl.h"
#ifdef WS2812_VENDOR
#    include "ws2812.h"
#endif
#include "gmk68_power.h"
#include "gmk68_keyscan.h"
#include "gmk68_radio.h"
#include "gmk68_wireless.h"
#ifdef GMK68_BLE_ENABLE
#    include "gmk68_ble.h"
#endif

#ifndef GMK68_LIGHTS_IDLE_MS
#    define GMK68_LIGHTS_IDLE_MS 120000U
#endif
#ifndef GMK68_SLEEP_IDLE_MS
#    define GMK68_SLEEP_IDLE_MS 600000U
#endif
#ifndef GMK68_BATTERY_PERIOD_MS
#    define GMK68_BATTERY_PERIOD_MS 20000U
#endif
#ifndef GMK68_BATTERY_EMPTY_MV
#    define GMK68_BATTERY_EMPTY_MV 3100U
#endif
#ifndef GMK68_BATTERY_FULL_MV
#    define GMK68_BATTERY_FULL_MV 4100U
#endif
#ifndef GMK68_DEEP_CHECK_MS
#    define GMK68_DEEP_CHECK_MS 1000U /* asleep: how often the main loop looks round */
#endif
#ifndef GMK68_DEEP_GRACE_MS
#    define GMK68_DEEP_GRACE_MS 2000U /* awake after a wake-up before sleeping again */
#endif
#define BATTERY_FIRST_MS 1000U /* after start-up */
#define BATTERY_SHOW_MS 3000U

#define USB_POWER_PIN GP30
#define USB_POWER_PAD 30U /* the same, as the chip numbers it */
#define CHARGE_PIN GP23
#define ADC_BATTERY_CH 4U
#define ADC_SAMPLES 15U
#define ADC_LOOP_DELAY 0x49bU /* ADC clocks between samples, as the stock firmware */
#define ADC_TIMEOUT_US 4000U

/* Fn + B, by matrix position, and the number row's keys 1-0. */
#define KEY_BATTERY_ROW 3
#define KEY_BATTERY_COL 6
#define NUMBER_ROW 0
#define NUMBER_COL_1 1

#ifndef GMK68_POWER_FN_LAYER
#    define GMK68_POWER_FN_LAYER 1
#endif

static const ADCConfig adc_cfg = {.clkdiv = 0U}; /* the port's default, 4, as the stock firmware */
static const ADCConversionGroup adc_battery = {
    .circular     = false,
    .num_channels = 1U,
    .end_cb       = NULL,
    .error_cb     = NULL,
    .channels     = 1U << ADC_BATTERY_CH,
    .loop_delay   = ADC_LOOP_DELAY,
};
static adcsample_t         adc_samples[ADC_SAMPLES];
static bool                adc_ready;
static uint8_t             adc_flags;
static uint16_t            adc_raw;
static uint16_t            battery_mv;
static uint8_t             level = GMK68_BATTERY_UNKNOWN;
static gmk68_charge_t      charge;
static uint32_t            measurements;
static uint32_t            last_measure;
static bool                show_battery;
static uint32_t            show_since;
static gmk68_power_state_t state = GMK68_POWER_ACTIVE;
static uint32_t            lights_off_count, sleep_count;
static uint32_t            main_loops;
static bool                battery_key_held;
static bool                chip_sleep_done; /* the GPIO interrupts are registered */
static uint32_t            chip_sleep_left; /* when the chip last left its sleep */
static uint32_t            chip_sleep_count, chip_sleep_ms, chip_wake_key, chip_wake_usb, chip_wake_radio;
static BSEMAPHORE_DECL(chip_wake, true);
static uint32_t            sleep_since; /* when the SLEEP state began */

/* Trace of the chip's sleep, for debugging: in .ram0, which start-up
 * doesn't clear, so that what a hang left can be read after the reset
 * (via_test.py trace). Left as found at boot; cleared and restarted each
 * time the chip goes to sleep. Each entry: point << 24 | value (24 bits).
 * Points 1-10 are the port's (ING916_POWER_TP_*), 20 and up these. */
#define TRACE_MAGIC 0x47534C50U /* "GSLP" */
#define TRACE_LEN 128U
static volatile struct {
    uint32_t magic, count, boots;
    uint32_t e[TRACE_LEN];
} chip_tr __attribute__((section(".ram0")));
static bool trace_on;

enum {
    TP_ENTER = 20,  /* value: timer ms (as are the others, unless noted) */
    TP_USB_STOPPED, /* value: the USB state before */
    TP_WAKE_SET,
    TP_STARTED,
    TP_WAIT, /* each look round */
    TP_WOKEN, /* value: 1 key, 2 USB, 3 radio */
    TP_STOPPED,
    TP_MATRIX_BACK,
    TP_USB_BACK,
    TP_GPIO_ISR, /* value: GPIO1 status << 12 | GPIO0 status (low bits) */
    TP_CB_WAKEUP, /* value: slept, pending */
};

void gmk68_trace(uint32_t point, uint32_t value) {
    if (trace_on) {
        uint32_t i = chip_tr.count;
        chip_tr.e[i % TRACE_LEN] = (point << 24) | (value & 0xFFFFFFU);
        chip_tr.count = i + 1U;
    }
}

static void trace_boot(void) {
    if (chip_tr.magic != TRACE_MAGIC) {
        chip_tr.count = 0U;
        chip_tr.boots = 0U;
        chip_tr.magic = TRACE_MAGIC;
    }
    chip_tr.boots++;
}

/* Index 0x7F: count (low 24 bits), boots since the trace began (high 8);
 * 0x80 + i: entry i of the ring (the oldest is count % TRACE_LEN once it
 * has wrapped). */
static uint32_t trace_stat(uint8_t index) {
    if (chip_tr.magic != TRACE_MAGIC) {
        return 0xffffffffU;
    }
    if (index == 0x7FU) {
        return (chip_tr.count & 0xFFFFFFU) | (chip_tr.boots << 24);
    }
    return chip_tr.e[index - 0x80U];
}

/*===========================================================================*/
/* Battery.                                                                  */
/*===========================================================================*/

static void adc_init(void) {
    /* The port's ADC driver calibrates as the stock firmware does
     * (battery_adc_init), with the chip's factory data when there is a valid
     * copy; it never writes that data. */
    adcStart(&ADCD1, &adc_cfg);
    if (ing916AdcFactoryReady()) {
        adc_flags |= 1U;
    }
    adc_ready = true;
}

static uint16_t median(uint16_t *v, unsigned n) {
    for (unsigned i = 1; i < n; i++) {
        uint16_t x = v[i];
        unsigned j = i;
        while (j > 0 && v[j - 1] > x) {
            v[j] = v[j - 1];
            j--;
        }
        v[j] = x;
    }
    return v[n / 2];
}

/* Battery voltage in mV, 0 if the ADC didn't answer. */
static uint16_t measure_mv(void) {
    uint32_t t0 = (uint32_t)platform_get_us_time();
    float    v;

    /* Started and polled rather than adcConvert(), so that an ADC that never
     * finishes can't hold up the keyboard: about 2 ms normally. */
    adcStartConversion(&ADCD1, &adc_battery, adc_samples, ADC_SAMPLES);
    while (ADCD1.state == ADC_ACTIVE) {
        if ((uint32_t)platform_get_us_time() - t0 > ADC_TIMEOUT_US) {
            adcStopConversion(&ADCD1);
            adc_flags |= 4U;
            return 0;
        }
    }
    adc_flags &= (uint8_t)~4U;
    adc_raw = median(adc_samples, ADC_SAMPLES);
    v       = adcING916ToVolts(adc_raw);
    if (v > 0.1f) {
        adc_flags |= 2U;
        return (uint16_t)(v * 2000.0f);
    }
    /* Uncalibrated: 14 bits over a nominal 3.3 V. */
    return (uint16_t)((uint32_t)adc_raw * 3300U * 2U / 16384U);
}

static uint8_t mv_to_level(uint16_t mv) {
    if (mv <= GMK68_BATTERY_EMPTY_MV) {
        return 0;
    }
    if (mv >= GMK68_BATTERY_FULL_MV) {
        return 100;
    }
    return (uint8_t)((uint32_t)(mv - GMK68_BATTERY_EMPTY_MV) * 100U / (GMK68_BATTERY_FULL_MV - GMK68_BATTERY_EMPTY_MV));
}

static void battery_update(void) {
    bool     usb = gmk68_power_usb_powered();
    uint16_t mv;
    uint8_t  measured;

    if (!adc_ready) {
        adc_init();
    }
    mv = measure_mv();
    if (mv == 0) {
        return;
    }
    measurements++;
    battery_mv = mv;
    measured   = mv_to_level(mv);
    if (level == GMK68_BATTERY_UNKNOWN) {
        level = measured;
    } else if (usb) {
        if (measured > level) {
            level++;
        }
    } else if (measured < level) {
        level--;
    }
    if (!usb) {
        charge = GMK68_CHARGE_NONE;
    } else if (!gpio_read_pin(CHARGE_PIN) && level >= 99) {
        charge = GMK68_CHARGE_FULL;
        level  = 100;
    } else {
        charge = GMK68_CHARGE_CHARGING;
    }
#ifdef GMK68_BLE_ENABLE
    gmk68_ble_set_battery(level);
#endif
}

/*===========================================================================*/
/* Power saving.                                                             */
/*===========================================================================*/

bool gmk68_power_vbus(void) {
    return gpio_read_pin(USB_POWER_PIN);
}

bool gmk68_power_usb_powered(void) {
    return gpio_read_pin(USB_POWER_PIN) || USB_DRIVER.state == USB_ACTIVE;
}

bool gmk68_power_leds_needed(void) {
    if (gmk68_power_usb_powered()) {
        return true;
    }
    if (state != GMK68_POWER_ACTIVE) {
        return show_battery;
    }
#ifdef RGB_MATRIX_ENABLE
    return rgb_matrix_is_enabled() || host_keyboard_led_state().caps_lock || show_battery;
#else
    return show_battery;
#endif
}

static void set_state(gmk68_power_state_t s) {
    if (s == state) {
        return;
    }
#ifdef RGB_MATRIX_ENABLE
    /* Stops RGB Matrix drawing while the LEDs are off. */
    if (state == GMK68_POWER_ACTIVE) {
        rgb_matrix_set_suspend_state(true);
    } else if (s == GMK68_POWER_ACTIVE) {
        rgb_matrix_set_suspend_state(false);
    }
#endif
    if (s == GMK68_POWER_LIGHTS_OFF && state == GMK68_POWER_ACTIVE) {
        lights_off_count++;
    }
    if (s == GMK68_POWER_SLEEP) {
        sleep_count++;
        sleep_since = timer_read32();
    }
    gmk68_wireless_set_sleep(s == GMK68_POWER_SLEEP);
    state = s;
}

/*===========================================================================*/
/* Chip sleep.                                                               */
/*===========================================================================*/

/* A key (columns pulled up by the rows) or VBUS: time to wake. Reads
 * registers only: also called with interrupts masked, from the platform's
 * sleep. */
static bool chip_wake_pending(void) {
    return gmk68_matrix_any_pressed() || gpio_read_pin(USB_POWER_PIN);
}

/* Interrupts masked, inside the platform's sleep procedure. The deep sleep
 * is refused while a key is down or VBUS is there (both would wake the chip
 * at once); after a sleep, deep or not, the main loop is told when either
 * is. */
static bool chip_prepare(void) {
    return !chip_wake_pending();
}

static void chip_wakeup(bool slept) {
    bool pending = chip_wake_pending();

    gmk68_trace(TP_CB_WAKEUP, (slept ? 1U : 0U) | (pending ? 2U : 0U));
    if (pending) {
        chBSemSignalI(&chip_wake);
    }
}

static const ing916_power_config_t chip_sleep_cfg = {chip_prepare, chip_wakeup};

/* A column's rising edge, or VBUS's, while the chip sleeps without deep
 * sleep (the platform chooses, by the next timer). */
static ING916_IRQ_HANDLER(chip_gpio_isr) {
    (void)user_data;
    OSAL_IRQ_PROLOGUE();
    gmk68_trace(TP_GPIO_ISR, (APB_GPIO1->IntStatus << 12) | (APB_GPIO0->IntStatus & 0xFFFU));
    GIO_ClearAllIntStatus();
    osalSysLockFromISR();
    chBSemSignalI(&chip_wake);
    osalSysUnlockFromISR();
    OSAL_IRQ_EPILOGUE();
    return 0U;
}

static bool chip_sleep_allowed(void) {
    return state == GMK68_POWER_SLEEP && timer_elapsed32(sleep_since) >= GMK68_DEEP_GRACE_MS && !show_battery && !gpio_read_pin(USB_POWER_PIN) && gmk68_radio_ready() && gmk68_wireless_radio_quiet() && timer_elapsed32(chip_sleep_left) >= GMK68_DEEP_GRACE_MS;
}

/* Main thread, in the SLEEP state with the radio quiet: sleeps until a key,
 * VBUS, or the radio wants the chip. */
static void chip_sleep(void) {
    uint32_t start = timer_read32();
    uint32_t woken = 0U;

    chip_tr.count = 0U;
    trace_on      = true;
    gmk68_trace(TP_ENTER, start);
    if (!chip_sleep_done) {
        chip_sleep_done = true;
        ing916IrqRegister(PLATFORM_CB_IRQ_GPIO0, chip_gpio_isr, NULL);
        ing916IrqRegister(PLATFORM_CB_IRQ_GPIO1, chip_gpio_isr, NULL);
    }
    chip_sleep_count++;

    /* What deep sleep powers down: stopped here, started again after. The
     * LEDs are unpowered already (gmk68_power_leds_needed()). */
    if (adc_ready) {
        adcStop(&ADCD1);
        adc_ready = false; /* started again by the next measurement */
    }
    {
        uint32_t usb_state = USB_DRIVER.state;
        usbDisconnectBus(&USB_DRIVER);
        usbStop(&USB_DRIVER);
        gmk68_trace(TP_USB_STOPPED, usb_state);
    }

    /* The wake-up sources. */
    chBSemReset(&chip_wake, true);
    gmk68_matrix_sleep();
    GIO_ConfigIntSource((GIO_Index_t)USB_POWER_PAD, GIO_INT_EN_LOGIC_HIGH_OR_RISING_EDGE, GIO_INT_EDGE);
    (void)GIO_EnableDeepSleepWakeupSource((GIO_Index_t)USB_POWER_PAD, 1, GIO_WAKEUP_MODE_RISING_EDGE, PINCTRL_PULL_DISABLE);
    GIO_ClearAllIntStatus();
    gmk68_trace(TP_WAKE_SET, timer_read32());

    /* The BLE host thread wakes up as rarely as the main loop; the clock
     * stays at full speed while the chip sleeps, as tested (ds deep, the
     * port's ING916-haltest). */
    ing916BleSetIdleTicks(TIME_MS2I(GMK68_DEEP_CHECK_MS));
    platform_config(PLATFORM_CFG_AUTO_REDUCE_CLOCK_FREQ, PLATFORM_CFG_DISABLE);
    ing916PowerStart(&chip_sleep_cfg);
    gmk68_trace(TP_STARTED, timer_read32());

    while (true) {
        gmk68_trace(TP_WAIT, timer_read32());
        if (chip_wake_pending() || chBSemWaitTimeout(&chip_wake, TIME_MS2I(GMK68_DEEP_CHECK_MS)) == MSG_OK) {
            if (gpio_read_pin(USB_POWER_PIN)) {
                chip_wake_usb++;
                woken = 2U;
            } else {
                chip_wake_key++;
                woken = 1U;
            }
            break;
        }
        if (!gmk68_wireless_radio_quiet()) {
            chip_wake_radio++;
            woken = 3U;
            break;
        }
    }
    gmk68_trace(TP_WOKEN, woken);

    ing916PowerStop();
    gmk68_trace(TP_STOPPED, timer_read32());
    platform_config(PLATFORM_CFG_AUTO_REDUCE_CLOCK_FREQ, PLATFORM_CFG_ENABLE);
    ing916BleSetIdleTicks((sysinterval_t)ING916_BLE_HOST_IDLE_TICKS);

    (void)GIO_EnableDeepSleepWakeupSource((GIO_Index_t)USB_POWER_PAD, 0, 0, PINCTRL_PULL_DISABLE);
    GIO_ConfigIntSource((GIO_Index_t)USB_POWER_PAD, 0, GIO_INT_EDGE);
    gmk68_matrix_wake();
    GIO_ClearAllIntStatus();
    gmk68_trace(TP_MATRIX_BACK, timer_read32());
#ifdef WS2812_VENDOR
    ws2812_init();
#endif
    restart_usb_driver(&USB_DRIVER);
    gmk68_trace(TP_USB_BACK, timer_read32());

    chip_sleep_ms += timer_elapsed32(start);
    chip_sleep_left = timer_read32();
}

/*===========================================================================*/
/* Interface.                                                                */
/*===========================================================================*/

void gmk68_power_init(void) {
    gpio_set_pin_input(USB_POWER_PIN);
    gpio_set_pin_input_high(CHARGE_PIN);
    trace_boot();
    last_measure = timer_read32() - GMK68_BATTERY_PERIOD_MS + BATTERY_FIRST_MS;
}

void gmk68_power_task(void) {
    uint32_t idle = last_input_activity_elapsed();
    bool     usb  = gmk68_power_usb_powered();

    main_loops++;
    if (timer_elapsed32(last_measure) >= GMK68_BATTERY_PERIOD_MS) {
        last_measure = timer_read32();
        battery_update();
    }
    if (show_battery && timer_elapsed32(show_since) >= BATTERY_SHOW_MS && !battery_key_held) {
        show_battery = false;
    }
    if (usb || idle < GMK68_LIGHTS_IDLE_MS) {
        set_state(GMK68_POWER_ACTIVE);
    } else if (idle < GMK68_SLEEP_IDLE_MS) {
        set_state(GMK68_POWER_LIGHTS_OFF);
    } else {
        set_state(GMK68_POWER_SLEEP);
    }
    if (!usb) {
        if (chip_sleep_allowed()) {
            chip_sleep();
        } else {
            /* Let the CPU stop until the next tick (or interrupt); idle
             * longer while nothing is happening. */
            chThdSleep((sysinterval_t)(state == GMK68_POWER_ACTIVE ? 1U : state == GMK68_POWER_LIGHTS_OFF ? 4U : 16U));
        }
    }
}

bool gmk68_power_process_record(uint16_t keycode, keyrecord_t *record) {
    bool fn_b = IS_KEYEVENT(record->event) && record->event.key.row == KEY_BATTERY_ROW && record->event.key.col == KEY_BATTERY_COL;

    if (keycode == QK_KB_1 || (fn_b && (battery_key_held || (record->event.pressed && IS_LAYER_ON(GMK68_POWER_FN_LAYER))))) {
        battery_key_held = record->event.pressed;
        if (record->event.pressed) {
            show_battery = true;
            show_since   = timer_read32();
            if (level == GMK68_BATTERY_UNKNOWN) {
                battery_update();
            }
        }
        return false;
    }
    return true;
}

/* The battery display, drawn over the lighting (also with it off). */
void gmk68_power_indicators(void) {
#ifdef RGB_MATRIX_ENABLE
    static bool drawn;
    uint8_t     keys, r, g, val;
    bool        blink_on = (timer_read32() / 400U) & 1U;

    if (!show_battery) {
        /* Once the display ends, blank its keys: some effects don't redraw
         * every LED (Pixel Fractal never draws the middle column, the 8 on
         * the number row), which would keep the display's colour. */
        if (drawn) {
            drawn = false;
            for (uint8_t i = 0; i < 10; i++) {
                uint8_t led = g_led_config.matrix_co[NUMBER_ROW][NUMBER_COL_1 + i];
                if (led != NO_LED) {
                    rgb_matrix_set_color(led, 0, 0, 0);
                }
            }
        }
        return;
    }
    drawn = true;
    if (level == GMK68_BATTERY_UNKNOWN) {
        keys = 1;
        r = g = 1;
    } else {
        keys = (uint8_t)((level + 9U) / 10U);
        if (keys == 0) {
            keys = 1;
        }
        r = level <= 50;
        g = level > 20;
    }
    val = rgb_matrix_get_val();
    if (val < 64) {
        val = 64;
    }
    for (uint8_t i = 0; i < 10; i++) {
        uint8_t led = g_led_config.matrix_co[NUMBER_ROW][NUMBER_COL_1 + i];
        bool    on  = i < keys;

        if (led == NO_LED) {
            continue;
        }
        /* Charging: the last lit key blinks. */
        if (on && charge == GMK68_CHARGE_CHARGING && i == keys - 1U && !blink_on) {
            on = false;
        }
        if (on && level == GMK68_BATTERY_UNKNOWN) {
            rgb_matrix_set_color(led, val, val, val);
        } else if (on) {
            rgb_matrix_set_color(led, r ? val : 0, g ? val : 0, 0);
        } else {
            rgb_matrix_set_color(led, 0, 0, 0);
        }
    }
#endif
}

bool gmk68_power_battery_shown(void) {
    return show_battery;
}

uint8_t gmk68_battery_level(void) {
    return level;
}

gmk68_charge_t gmk68_battery_charge(void) {
    return charge;
}

gmk68_power_state_t gmk68_power_state(void) {
    return state;
}

uint32_t gmk68_power_stat(uint8_t index) {
    const ing916_ble_host_stats_t *h = ing916BleHostStats();

    if (index >= 0x7FU) {
        return trace_stat(index);
    }
    switch (index) {
        case GMK68_PWR_ST_BATTERY_MV:
            return battery_mv;
        case GMK68_PWR_ST_LEVEL:
            return level;
        case GMK68_PWR_ST_CHARGE:
            return charge;
        case GMK68_PWR_ST_USB_POWER:
            return gpio_read_pin(USB_POWER_PIN);
        case GMK68_PWR_ST_CHARGE_PIN:
            return gpio_read_pin(CHARGE_PIN);
        case GMK68_PWR_ST_MEASUREMENTS:
            return measurements;
        case GMK68_PWR_ST_ADC_RAW:
            return adc_raw;
        case GMK68_PWR_ST_ADC_FLAGS:
            return adc_flags;
        case GMK68_PWR_ST_STATE:
            return state;
        case GMK68_PWR_ST_LIGHTS_OFF_COUNT:
            return lights_off_count;
        case GMK68_PWR_ST_SLEEP_COUNT:
            return sleep_count;
        case GMK68_PWR_ST_HOST_RUNS:
            return h->runs;
        case GMK68_PWR_ST_HOST_WAITS:
            return h->waits;
        case GMK68_PWR_ST_HOST_WAKE_TIMEOUTS:
            return h->wake_timeouts;
        case GMK68_PWR_ST_HOST_QUEUE_SENDS:
            return h->queue_sends;
        case GMK68_PWR_ST_HOST_QUEUE_SENDS_ISR:
            return h->queue_sends_isr;
        case GMK68_PWR_ST_HOST_EVENT_SETS:
            return h->event_sets;
        case GMK68_PWR_ST_HOST_EVENT_SETS_ISR:
            return h->event_sets_isr;
        case GMK68_PWR_ST_HOST_EVENTS_CREATED:
            return h->events_created;
        case GMK68_PWR_ST_HOST_QUEUES_CREATED:
            return h->queues_created;
        case GMK68_PWR_ST_MAIN_LOOPS:
            return main_loops;
        case GMK68_PWR_ST_UPTIME_MS:
            return timer_read32();
        case GMK68_PWR_ST_LL_HEAP_FREE:
            return (uint32_t)ll_get_heap_free_size();
#if defined(GMK68_2P4G_ENABLE) && !defined(GMK68_2P4G_CLOSED_LIB)
        case GMK68_PWR_ST_2P4G_ENTERS:
            return ing916_2p4g_get_stats()->enters;
        case GMK68_PWR_ST_2P4G_LEAVES:
            return ing916_2p4g_get_stats()->leaves;
        case GMK68_PWR_ST_2P4G_ALLOC_FAILS:
            return ing916_2p4g_get_stats()->alloc_fails;
        case GMK68_PWR_ST_2P4G_HEAP_AT_ENTER:
            return ing916_2p4g_get_stats()->heap_at_enter;
        case GMK68_PWR_ST_2P4G_HEAP_AT_LEAVE:
            return ing916_2p4g_get_stats()->heap_at_leave;
#endif
        case GMK68_PWR_ST_CHIP_SLEEPS:
            return chip_sleep_count;
        case GMK68_PWR_ST_CHIP_SLEEP_MS:
            return chip_sleep_ms;
        case GMK68_PWR_ST_CHIP_WAKE_KEY:
            return chip_wake_key;
        case GMK68_PWR_ST_CHIP_WAKE_USB:
            return chip_wake_usb;
        case GMK68_PWR_ST_CHIP_WAKE_RADIO:
            return chip_wake_radio;
        case GMK68_PWR_ST_PS_SLEEPS:
        case GMK68_PWR_ST_PS_DEEP_SLEEPS:
        case GMK68_PWR_ST_PS_REFUSED:
        case GMK68_PWR_ST_PS_MS_ASLEEP:
        case GMK68_PWR_ST_PS_WAKE_GPIO:
        case GMK68_PWR_ST_PS_WAKE_OTHER:
        case GMK68_PWR_ST_PS_IRQS_LOST:
        case GMK68_PWR_ST_PS_MAX_TICKS: {
            ing916_power_stats_t ps;
            ing916PowerGetStats(&ps, false);
            switch (index) {
                case GMK68_PWR_ST_PS_SLEEPS:
                    return ps.sleeps;
                case GMK68_PWR_ST_PS_DEEP_SLEEPS:
                    return ps.deep_sleeps;
                case GMK68_PWR_ST_PS_REFUSED:
                    return ps.refused;
                case GMK68_PWR_ST_PS_MS_ASLEEP:
                    return (uint32_t)(ps.us_slept / 1000U);
                case GMK68_PWR_ST_PS_WAKE_GPIO:
                    return ps.wake_gpio;
                case GMK68_PWR_ST_PS_WAKE_OTHER:
                    return ps.wake_other;
                case GMK68_PWR_ST_PS_IRQS_LOST:
                    return ps.irqs_lost;
                default:
                    return ps.max_ticks;
            }
        }
        default:
            return 0xffffffffU;
    }
}
