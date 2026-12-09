// Copyright 2026 Ricardo Arcos
// SPDX-License-Identifier: GPL-2.0-or-later

#include "quantum.h"
#include "usb_main.h"
#include "platform_api.h"
#include "ing916_rescue.h"

/* QK_BOOT and bootmagic (hold Esc while plugging in) start the keyboard's
 * vendor USB bootloader (36b0:33ff), which gmk68flash.py and the vendor
 * updater flash. The firmware drops off the bus first so the host sees a
 * disconnect, masks the USB core's interrupts, and hands the bus over to
 * the bootloader connected, as the port's USB test does. */
void bootloader_jump(void) {
#if defined(ING916_RESCUE_STOP) && ING916_RESCUE_STOP == TRUE
    /* Debug builds: record the request and stop, for a debugger to see. */
    ing916RescueRecord(ING916_CRASH_BOOTLOADER, NULL, NULL, 0);
    ing916Rescue();
#endif
    if (USB_DRIVER.state != USB_STOP) {
        usbDisconnectBus(&USB_DRIVER);
        wait_ms(100);
        USB_DRIVER.otg->GAHBCFG &= ~GAHBCFG_GINTMSK;
        usbConnectBus(&USB_DRIVER);
    }
    ing916JumpToBootloader();
}

void mcu_reset(void) {
    platform_reset();
}
