// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#define ING916_MCUCONF

/* Platform IRQ the port uses to request a reschedule from the platform's own
 * interrupt handlers. The PDM (microphone) block is unused on keyboards. */
#define ING916_RESCHEDULE_IRQ PLATFORM_CB_IRQ_PDM

/* USB driver. */
#define ING916_USB_USE_USB1 TRUE
