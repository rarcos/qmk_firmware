// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "action.h"

typedef enum {
    GMK68_CHARGE_NONE,     /* on battery */
    GMK68_CHARGE_CHARGING, /* USB power */
    GMK68_CHARGE_FULL,     /* USB power, the charger is done */
} gmk68_charge_t;

typedef enum {
    GMK68_POWER_ACTIVE,
    GMK68_POWER_LIGHTS_OFF, /* on battery, idle: LEDs unpowered */
    GMK68_POWER_SLEEP,      /* on battery, idle longer: radio off too */
} gmk68_power_state_t;

#define GMK68_BATTERY_UNKNOWN 255

void gmk68_power_init(void);
void gmk68_power_task(void);
bool gmk68_power_process_record(uint16_t keycode, keyrecord_t *record);
void gmk68_power_indicators(void);

/* USB power is there (the charger's input). */
bool gmk68_power_usb_powered(void);

/* The USB cable's VBUS is there (GP30), host or charger. */
bool gmk68_power_vbus(void);

/* 0-100, or GMK68_BATTERY_UNKNOWN before the first measurement. */
uint8_t             gmk68_battery_level(void);
gmk68_charge_t      gmk68_battery_charge(void);
gmk68_power_state_t gmk68_power_state(void);

/* Lighting: whether the LED chain must stay powered (gmk68.c), and
 * whether the battery display is up (drawn with the lighting off too). */
bool gmk68_power_leds_needed(void);
bool gmk68_power_battery_shown(void);

/* Counters for debugging (VIA keymap: custom value 8, via_test.py power). */
enum {
    GMK68_PWR_ST_BATTERY_MV,
    GMK68_PWR_ST_LEVEL,
    GMK68_PWR_ST_CHARGE,
    GMK68_PWR_ST_USB_POWER,  /* GPIO30 */
    GMK68_PWR_ST_CHARGE_PIN, /* GPIO23 */
    GMK68_PWR_ST_MEASUREMENTS,
    GMK68_PWR_ST_ADC_RAW,
    GMK68_PWR_ST_ADC_FLAGS, /* bit 0: factory calibration found, 1: ADC_GetVol worked, 2: last measurement timed out */
    GMK68_PWR_ST_STATE,
    GMK68_PWR_ST_LIGHTS_OFF_COUNT,
    GMK68_PWR_ST_SLEEP_COUNT,
    GMK68_PWR_ST_HOST_RUNS, /* the port's BLE host thread counters (ing916BleHostStats()) */
    GMK68_PWR_ST_HOST_WAITS,
    GMK68_PWR_ST_HOST_WAKE_TIMEOUTS,
    GMK68_PWR_ST_HOST_QUEUE_SENDS,
    GMK68_PWR_ST_HOST_QUEUE_SENDS_ISR,
    GMK68_PWR_ST_HOST_EVENT_SETS,
    GMK68_PWR_ST_HOST_EVENT_SETS_ISR,
    GMK68_PWR_ST_HOST_EVENTS_CREATED,
    GMK68_PWR_ST_HOST_QUEUES_CREATED,
    GMK68_PWR_ST_MAIN_LOOPS, /* QMK main loop iterations (housekeeping) */
    GMK68_PWR_ST_UPTIME_MS,
    GMK68_PWR_ST_LL_HEAP_FREE, /* the BLE controller heap's free bytes */
    GMK68_PWR_ST_2P4G_ENTERS,  /* the port's 2.4 GHz driver (ing916_2p4g_get_stats()) */
    GMK68_PWR_ST_2P4G_LEAVES,
    GMK68_PWR_ST_2P4G_ALLOC_FAILS,
    GMK68_PWR_ST_2P4G_HEAP_AT_ENTER,
    GMK68_PWR_ST_2P4G_HEAP_AT_LEAVE,
    GMK68_PWR_ST_CHIP_SLEEPS, /* the chip's sleep (gmk68_power.c): times entered */
    GMK68_PWR_ST_CHIP_SLEEP_MS,
    GMK68_PWR_ST_CHIP_WAKE_KEY,
    GMK68_PWR_ST_CHIP_WAKE_USB,
    GMK68_PWR_ST_CHIP_WAKE_RADIO,
    GMK68_PWR_ST_PS_SLEEPS, /* the port's power saving (ing916PowerGetStats()) */
    GMK68_PWR_ST_PS_DEEP_SLEEPS,
    GMK68_PWR_ST_PS_REFUSED,
    GMK68_PWR_ST_PS_MS_ASLEEP,
    GMK68_PWR_ST_PS_WAKE_GPIO,
    GMK68_PWR_ST_PS_WAKE_OTHER,
    GMK68_PWR_ST_PS_IRQS_LOST,
    GMK68_PWR_ST_PS_MAX_TICKS,
    GMK68_PWR_ST_COUNT,
};

uint32_t gmk68_power_stat(uint8_t index);
