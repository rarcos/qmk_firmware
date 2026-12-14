// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* Bluetooth LE HID keyboard (HID over GATT) on the platform's BLE host, with
 * three host slots; see gmk68_ble.c. */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "gmk68_store.h"

typedef enum {
    GMK68_BLE_OFF,       /* not enabled, or switching off */
    GMK68_BLE_STARTING,  /* waiting for the BLE host */
    GMK68_BLE_NO_BOND,   /* the slot has no host and isn't pairing */
    GMK68_BLE_RECONNECTING, /* advertising to the slot's host */
    GMK68_BLE_PAIRING,   /* advertising to any host, to pair */
    GMK68_BLE_CONNECTED, /* encrypted link to the slot's host */
    GMK68_BLE_ERROR,
    GMK68_BLE_WAITING,   /* the slot's host left: advertising again on a key press */
} gmk68_ble_state_t;

/* QMK's report IDs, also used over Bluetooth. */
#define GMK68_BLE_KEYBOARD 1
#define GMK68_BLE_MOUSE 2
#define GMK68_BLE_SYSTEM 3
#define GMK68_BLE_CONSUMER 4

/* Main thread, at start-up: loads the bonds, hooks into the BLE host. */
void gmk68_ble_init(void);

/* Main thread, often: saves bonds, pairing timeout. */
void gmk68_ble_task(void);

void gmk68_ble_enable(bool on);
void gmk68_ble_select(uint8_t slot); /* 0 to GMK68_BLE_SLOTS - 1 */
void gmk68_ble_pair(void);           /* the current slot pairs with a new host */
void gmk68_ble_unpair(void);         /* the current slot forgets its host */

uint8_t           gmk68_ble_slot(void);
bool              gmk68_ble_bonded(uint8_t slot);
gmk68_ble_state_t gmk68_ble_state(void);

/* Off, and nothing on the radio: 2.4 GHz may take it. */
bool gmk68_ble_idle(void);

/* Nothing on the radio (no connection, no advertising), on or off, and no
 * request pending that could start it. */
bool gmk68_ble_quiet(void);

uint8_t gmk68_ble_leds(void);

/* Radio sleep: disconnect, and advertise again only on a key press. */
void gmk68_ble_sleep(void);

/* Battery Service level, 0-100 (GMK68_BATTERY_UNKNOWN: not measured yet);
 * notified to the host when it changes. */
void gmk68_ble_set_battery(uint8_t level);
void    gmk68_ble_send(uint8_t report_id, const uint8_t *data, uint8_t len);

/* Counters for debugging (VIA keymap: custom value 7, via_test.py ble).
 * Words, in this order. */
enum {
    GMK68_BLE_ST_CONNECTS,
    GMK68_BLE_ST_DISCONNECTS,
    GMK68_BLE_ST_LAST_DISC_REASON, /* HCI reason of the last disconnection */
    GMK68_BLE_ST_RESOLVE_OK,
    GMK68_BLE_ST_RESOLVE_FAIL,
    GMK68_BLE_ST_LAST_RESOLVE,  /* index from the last resolving event */
    GMK68_BLE_ST_PAIRED,
    GMK68_BLE_ST_REESTABLISHED,
    GMK68_BLE_ST_SM_FAILS,
    GMK68_BLE_ST_LAST_SM_FAIL,  /* sm_state_t */
    GMK68_BLE_ST_REJECTS,       /* connections the keyboard dropped */
    GMK68_BLE_ST_LAST_REJECT,   /* GMK68_BLE_REJECT_* */
    GMK68_BLE_ST_LAST_HOST_KEY, /* sm_le_device_key() at the last security event, as int32 */
    GMK68_BLE_ST_KV_PUTS,
    GMK68_BLE_ST_LAST_PUT,      /* key << 8 | length */
    GMK68_BLE_ST_SM_CONFIG_FAILS,
    GMK68_BLE_ST_SLOT_KEYS,     /* slot 0-2 keys in bytes 0-2, current slot in byte 3 */
    GMK68_BLE_ST_KV_KEYS_0_3,   /* the store's keys, a byte each (0: empty) */
    GMK68_BLE_ST_KV_KEYS_4_7,
    GMK68_BLE_ST_ADV_STARTS,
    GMK68_BLE_ST_ATT_READS_OTHER, /* reads of handles the callback doesn't serve */
    GMK68_BLE_ST_LAST_ATT_READ_OTHER,
    GMK68_BLE_ST_STATE,
    GMK68_BLE_ST_COUNT,
};

enum {
    GMK68_BLE_REJECT_NONE,
    GMK68_BLE_REJECT_SLOT,        /* connected after a slot change or off */
    GMK68_BLE_REJECT_JUST_WORKS,  /* pairing request outside pairing */
    GMK68_BLE_REJECT_PAIRED,      /* paired outside pairing */
    GMK68_BLE_REJECT_REEST_PAIRING, /* a known host while pairing */
    GMK68_BLE_REJECT_OTHER_HOST,  /* encrypted, but not the slot's host */
    GMK68_BLE_REJECT_SM_FAILED,
    GMK68_BLE_REJECT_TIMEOUT,     /* no encryption in time */
};

uint32_t gmk68_ble_stat(uint8_t index);
