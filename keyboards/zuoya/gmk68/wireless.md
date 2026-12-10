# Zuoya GMK68: wireless notes

Work toward Bluetooth and 2.4 GHz for the GMK68's QMK port. QMK runs wired only so far; this file collects what the
stock firmware does over the air, so a wireless version can talk to the keyboard's own dongle.

Sources: the decompiled stock firmware of the P75 (the GMK68's sister board, same chip; its patched build runs on the
GMK68 and pairs with the GMK68's dongle, tested 2026-12-05) and of the GMK68's own V102 firmware. Addresses below are
the P75's (`P75_app_0x02027000.bin`).

## Summary

* **Bluetooth** uses the INGCHIPS platform's BLE stack (the closed binary below the app, `noos_mini` v2.3.39): GAP
  advertising, a GATT server, the Security Manager and connection parameter updates, all through documented APIs.
* **2.4 GHz is not BLE.** It is a proprietary link driven by the vendor's own driver, which programs the chip's
  link-layer engine (registers at 0x40110000, not in the public SDK headers) directly. No SDK API is used for it, and
  the SDK has no 2.4 GHz library: the raw and ackable packet APIs are commented out in `noos_mini`, and the firmware
  doesn't call them.
* The GMK68's V102 firmware uses the same pairing access address, so the protocol is the same family.

## The 2.4 GHz link

### Radio parameters

Set by `FUN_02028408` into a configuration struct at 0x200067a0, which the driver's init (`FUN_02035608`) copies:

| Offset | Value | Meaning (inferred) |
| --- | --- | --- |
| +0 | 0 | role: 0 send only, 1 send then receive (acknowledged); the keyboard sets the role per transfer |
| +4 | 0x1234567a | access address while pairing; replaced by the paired one |
| +8 | 0 | PHY selection (0 or 1, selects 0x64000 or 0x6e000 in register 0x4011041c) |
| +10 | 2405 | frequency in MHz (the first hop) |
| +12 | 0x3f | TX power (0-63); pairing uses 8 so only a nearby dongle answers |
| +13 | 1 | a flag written to bit 4 of 0x40110000 (whitening or similar) |
| +14 | 0 | 6-bit channel value placed in the descriptor (whitening seed or channel index) |
| +16 | 0x123456 | CRC init |
| +20 | 0x3c | a timing value (receive window or timeout), written as `0x3c << 1 \| 0x10001` |

**Frequency hopping:** `FUN_020351cc` steps through six frequencies, 2405, 2417, 2430, 2445, 2460 and 2469 MHz
(table at 0x2000632e in `.data`), writing the new one to register 0x4011040c.

### Driver

All of it is in the app, partly copied to RAM:

* `FUN_02035248`: entering 2.4 GHz mode. Sets an undocumented link-layer flag, `platform_config(PLATFORM_CFG_LL_DBG_FLAGS,
  0x20)` (the documented flags stop at 0x10; normal operation uses 0x10), presumably so the BLE controller leaves the
  radio alone, then initialises the driver.
* `FUN_020347a8`: saves the radio registers it will change (0x40110000, 0x40110050, 0x40110400-0x4011040c, 0x40110064),
  allocates a 0x2c4-byte descriptor block and two 0x136-byte packet buffers with `ll_malloc`, pulses bits in SYSCTRL
  (0x40000020 bit 9, 0x40000024 and 0x40000028 bit 25: a reset or clock gate of the radio block), enables NVIC IRQ 12,
  and calls the RAM-resident configuration routine.
* `FUN_200056e0` (RAM): register-level radio setup: enable bits in 0x40110000/0x40110050, PLL or synthesizer
  programming through 0x40110408/0x4011040c (commands 0x22 and 0x3b, each started with bit 9 and polled until it
  clears; the frequency goes in as `MHz << 18`), then the descriptor: word 0 role and PHY, +0x0c access address, +0x10
  CRC init, +0x14 channel value, +0x1c TX power, +0x20 timing.
* `FUN_20005a8c` (RAM): send one frame. Builds a packet descriptor (length `<< 5 \| 0x2000`, then the payload), in
  acknowledged mode adds a receive descriptor after it, reads the link-layer timer (0x4011032c-0x40110334, 625 µs slots)
  and schedules the transmission about 180 µs ahead (0x40110104/0x40110108), then starts it (0x40110100 bit 0).
  Pointer to the descriptor block: 0x4011010c.
* `FUN_20005070` (RAM, registered as completion callback 0) and IRQ 12 handle the end of a transfer and the dongle's
  reply.
* Leaving the mode restores the saved registers and the link-layer flag.

### Frames

Every frame the keyboard sends starts with one header byte, `flag_a << 2 | flag_b << 1` (two state bits kept by the
driver, likely sequence and acknowledgement bits), followed by the payload. Reports go through a queue: the
function the decompilation names `ble_hid_send_report` (0x02035404) pushes to it and sends the next queued frame.

The dongle's replies carry commands in their third byte:

| Command | Meaning (inferred) |
| --- | --- |
| `a0` | one byte for the keyboard, stored at 0x2000804e: likely the host's LED state (Caps Lock) |
| `a1` | a payload for a registered callback: likely raw HID data from the host (VIA's handler also sends over this link) |
| `a5` | pairing, see below |
| `a6 01` | restarts the link handshake (the same calls as entering the mode with a stored address) |
| `a8` | a mode event (handled by the mode callback) |
| `ab` | passes 500000 to `FUN_0203545c`, a timer or interval setting (`a1` passes 1000 after its callback) |

### Pairing

Holding Fn+R in 2.4 GHz mode starts pairing on the fixed address 0x1234567a at TX power 8:

1. The dongle's reply carries `a5 01`. The keyboard picks a random 32-bit value (`platform_rand`) and sends
   `a5 02` and that value.
2. The dongle answers `a5 02` with the same value. The keyboard sends `a5 03`.
3. The dongle answers `a5 03`. The keyboard stores the value as its access address (key-value storage), raises the TX
   power to 0x3f and switches to it.

With a stored address, entering 2.4 GHz mode uses it directly.

## The dongle

Read from its USB descriptors on 2026-12-09 (nothing sent to it):

* **36b0:3002**, manufacturer "RDMCTMZT", product "Wireless 2.4G Dongle", serial "19971217", bcdDevice 1.05, full
  speed. Same vendor and serial string as the stock keyboard firmware, and the keyboard's own USB bootloader
  (36b0:33ff) uses the same product name, so the dongle most likely has the same chip family and vendor bootloader.
* Interface 0: boot keyboard, 8-byte reports.
* Interface 1: **VIA raw HID** (usage page 0xFF60, usage 0x61, 32-byte reports in and out). The dongle forwards VIA to
  the keyboard over the air, which fits the `a1` command.
* Interface 2: mouse (report ID 2), system control (3), consumer control (4), an NKRO keyboard (6, a 240-key bitmap)
  and a vendor channel on report ID 0x3F with 63-byte reports: the same `[Transport]` command channel the stock
  keyboard firmware uses for its updater (gmk68flash talks to it on the keyboard). The keyboard's frames likely carry
  these report IDs.

## Modes

The mode switch is `FUN_0202e198(mode, channel)`, which posts BLE user message 0x46; its handler (`FUN_02035ba8`)
stops the current mode and starts the new one. Mode 1 is Bluetooth (channel 1-3), mode 2 is 2.4 GHz (started by
`FUN_0202fd20`, stopped by `FUN_02028378`), and mode 3 is most likely wired USB.

## Open questions

* The dongle's chip: its USB identity points to the keyboard's chip family, but that isn't confirmed. Its firmware
  isn't backed up; the vendor's updater may contain it.
* The header bits' exact meaning, the hop timing (when the keyboard moves to the next frequency) and how often it
  sends when idle.
* The HID report format inside the frames (report IDs, keyboard/consumer/NKRO), and what `a1` carries.
* What the undocumented link-layer flag 0x20 does inside the platform.

## Ways forward

1. **Reimplement the stock protocol** in the port, so the keyboard keeps working with its own dongle: a 2.4 GHz
   driver for the link-layer engine following the register sequences above, plus pairing, hopping and the report
   queue. The work is mostly in getting the register sequences and timing exactly right on an undocumented block; a
   logic analyser can't see the radio, so testing is against the real dongle. The driver should be written from this
   description rather than copied from the decompilation, to keep the port's licence clean.
2. **Bluetooth first:** run the platform's BLE host task in the port (`ing916BleStart()` in lib/chibios-ing916) and add
   HID over GATT. It uses documented APIs, and the 2.4 GHz work builds on the same radio sharing.
3. **Our own dongle firmware:** only if the dongle's chip can be identified and flashed.
