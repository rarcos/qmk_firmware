// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* What the wireless modes keep in EEPROM, as QMK's keyboard datablock
 * (EECONFIG_KB_DATA_SIZE, set by post_rules.mk to sizeof(gmk68_store_t)) in
 * builds with Bluetooth. Builds with only 2.4 GHz keep the dongle's address in
 * QMK's 32-bit keyboard word instead. */

#pragma once

#include <stddef.h>
#include <stdint.h>

#define GMK68_BLE_SLOTS 3

/* The BLE host's key-value store (its bonds): GMK68_KV_ITEMS entries of
 * GMK68_KV_ITEM_SIZE bytes, a bond taking 92. */
#define GMK68_KV_ITEMS 8
#define GMK68_KV_ITEM_SIZE 128
#define GMK68_KV_VALUE_MAX (GMK68_KV_ITEM_SIZE - 2)

typedef struct {
    uint8_t key; /* 0: free */
    uint8_t len;
    uint8_t data[GMK68_KV_VALUE_MAX];
} gmk68_kv_item_t;

typedef struct {
    uint8_t er[16];                  /* Security Manager root keys, random */
    uint8_t ir[16];
    uint8_t addr[GMK68_BLE_SLOTS][6]; /* each slot's static random address */
    uint8_t key[GMK68_BLE_SLOTS];     /* the slot's bond (kv key), 0: none */
    uint8_t slot;                     /* the slot in use */
    uint8_t valid;                    /* GMK68_BLE_STORE_VALID once set up */
    uint8_t reserved;
} gmk68_ble_store_t;

#define GMK68_BLE_STORE_VALID 0xa5

/* Last wireless mode chosen, used by the automatic mode without USB. */
#define GMK68_WIRELESS_2P4G 0
#define GMK68_WIRELESS_BT(slot) (1 + (slot))

typedef struct {
    uint32_t          bond_2p4g; /* the dongle's address, 0: none */
    uint8_t           wireless;
    uint8_t           reserved[3];
    gmk68_ble_store_t ble;
    gmk68_kv_item_t   kv[GMK68_KV_ITEMS];
} gmk68_store_t;

#define GMK68_STORE_SIZE 1088

_Static_assert(sizeof(gmk68_store_t) == GMK68_STORE_SIZE, "update GMK68_STORE_SIZE and post_rules.mk");
