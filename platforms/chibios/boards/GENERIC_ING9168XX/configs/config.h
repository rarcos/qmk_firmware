// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* The DWC2 USB core has separate IN and OUT endpoints of each number. */
#define USB_ENDPOINTS_ARE_REORDERABLE

/* Wear-leveling EEPROM: the port's EFL device is only the settings window
 * (0x02069000-0x02076FFF, see the port's hal_efl_lld.h), and the store is
 * placed at the end of it. */
#ifndef WEAR_LEVELING_EFL_FLASH_SIZE
#    define WEAR_LEVELING_EFL_FLASH_SIZE ING916_EFL_SIZE
#endif
