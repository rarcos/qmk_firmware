// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

/* The 2.4 GHz link to the stock dongle (36b0:3002): the vendor protocol on
 * INGCHIPS's 2.4G library, run by its own ChibiOS thread. See wireless.md.
 * Everything here is called from QMK's main thread. */

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    GMK68_LINK_OFF,        // radio not in use
    GMK68_LINK_STARTING,   // starting the BLE host thread, switching to 2.4G
    GMK68_LINK_NO_BOND,    // in 2.4G mode, nothing paired: waiting for pairing
    GMK68_LINK_SEARCHING,  // looking for the bonded dongle
    GMK68_LINK_CONNECTED,  // reports go through
    GMK68_LINK_PAIRING,    // sending pairing frames: replug the dongle
    GMK68_LINK_ERROR,      // the radio could not be started (retries)
} gmk68_link_state_t;

/* Report types in the frames to the dongle (payload a0 <type> <report>). */
#define GMK68_LINK_KEYBOARD 0x0b // 8 bytes: mods, reserved, 6 keys
#define GMK68_LINK_NKRO 0x0c     // 31 bytes: mods, 240-key bitmap
#define GMK68_LINK_MOUSE 0x0d    // 5 bytes: buttons, x, y, wheel, pan
#define GMK68_LINK_CONSUMER 0x0e // 2 bytes, usage, little-endian
#define GMK68_LINK_SYSTEM 0x0f   // 2 bytes, usage, little-endian

/* Creates the link thread (radio still off). */
void gmk68_link_init(void);

/* Turns the radio on (2.4G mode, connect or wait for pairing) or off (back to
 * the platform's BLE mode). */
void gmk68_link_enable(bool on);

/* Starts pairing (takes effect once the link is enabled): the dongle must be
 * plugged in while the keyboard sends pairing frames, for up to 60 s. */
void gmk68_link_pair(void);

/* The dongle's address to connect to, 0 for none. */
void gmk68_link_set_bond(uint32_t addr);

/* After a pairing: true once, with the new address, for the caller to save. */
bool gmk68_link_take_new_bond(uint32_t *addr);

/* Queues a report for the dongle; dropped unless connected. */
void gmk68_link_send(uint8_t type, const uint8_t *data, uint8_t len);

/* The host's keyboard LEDs as the dongle last reported them. */
uint8_t gmk68_link_leds(void);

gmk68_link_state_t gmk68_link_state(void);
