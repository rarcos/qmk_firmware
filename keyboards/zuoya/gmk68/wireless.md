# Zuoya GMK68: wireless notes

Work toward Bluetooth and 2.4 GHz for the GMK68's QMK port. QMK runs wired only so far; this file collects what the
stock firmware does over the air, so a wireless version can talk to the keyboard's own dongle.

Sources: the decompiled stock firmware of the P75 (the GMK68's sister board, same chip; its patched build runs on the
GMK68 and pairs with the GMK68's dongle, tested 2026-12-05), the GMK68's own V102 firmware, the dongle's firmware update
(`36b0_3002_0.bin`) and INGCHIPS's public 2.4G reference project. Addresses below are the P75's
(`P75_app_0x02027000.bin`) unless marked otherwise.

## Summary

* **Bluetooth** uses the INGCHIPS platform's BLE stack (the closed binary below the app, `noos_mini` v2.3.39): GAP
  advertising, a GATT server, the Security Manager and connection parameter updates, all through documented APIs.
* **2.4 GHz is not BLE.** It is INGCHIPS's own proprietary 2.4G mode, driven by the ChibiOS port's open driver
  (`ing916_2p4g.c`, from the hardware description in the port's `docs/ING916_2P4G.md`, 2026-12-14). Before that it
  ran on INGCHIPS's library `BLE_2P4G_Switch.lib`
  (`ing_2p4g.h`, published in [ingchips/ing_2_4g_ref_imp](https://github.com/ingchips/ing_2_4g_ref_imp) as a
  precompiled Keil library with no licence file). The library is linked into the app, part of it copied to RAM, and
  it programs the chip's link-layer engine (registers at 0x40110000, not in the SDK headers) directly. It isn't part of
  the SDK bundles; the SDK only lists the same API (`ing2p4g_*`) in the ROM of the newer ING20 chip.
* The library is acknowledged master/slave: the **keyboard is the master** (it sends, and the dongle's acknowledgement
  carries a reply payload), the **dongle is the slave**.
* The GMK68's V102 firmware and the dongle's firmware use the same pairing access address, CRC init and hop table.

## The 2.4 GHz link

### Radio parameters

Set by `FUN_02028408` into a configuration struct at 0x200067a0, which the library's `ing2p4g_switch_to_2G4`
(`FUN_02035248`/`FUN_02035608`) takes. The struct is the library's `ING2P4G_Config_t`; field names from `ing_2p4g.h`:

| Offset | Field | Keyboard value | Meaning |
| --- | --- | --- | --- |
| +0 | `Mode` | 0 | `MODE_MASTER` (the dongle is `MODE_SLAVE`) |
| +4 | `AccAddr` | 0x1234567a | access address while pairing; replaced by the paired one |
| +8 | `PHY` | 0 | `LLE_PHY_1M` (1 = 2M, 2/3 = coded S2/S8) |
| +10 | `Channel` | 2405 | frequency in MHz (the first hop) |
| +12 | `TXPOW` | 0x3f | TX power, 0-63; pairing uses 8 so only a nearby dongle answers |
| +13 | `WhiteEn` | 1 | whitening on |
| +14 | `WhiteIdx` | 0 | whitening seed, 0-39 |
| +16 | `CRCInit` | 0x123456 | 24-bit CRC init |
| +20 | `TimeOut` | 60 | slave receive timeout, 625 µs units (37.5 ms) |
| +24 | `RxPktIntEn`, `TxPktIntEn` | 0 | receive and transmit interrupt enables |
| +26 | `AccMatchIntEn` | 0 | access address match interrupt enable |
| +28 | `RxSyncWindow` | 0 | receive sync window, (39 + win/2) µs |

**Frequency hopping:** `FUN_020351cc` steps through six frequencies, 2405, 2417, 2430, 2445, 2460 and 2469 MHz
(table at 0x2000632e in `.data`), writing the new one to register 0x4011040c.

### Driver

The INGCHIPS library, linked into the app and partly copied to RAM. Most likely mapping to its API, from what each
function does: `FUN_02035248` is `ing2p4g_switch_to_2G4`, `FUN_02035450` `ing2p4g_set_access_address`, `FUN_020355b8`
`ing2p4g_set_tx_power`, `FUN_20005a8c` `ing2p4g_start_2p4g_tx`, and `FUN_02035238`/`FUN_02035670` (which ends in
`btstack_reset`) `ing2p4g_switch_to_BLE`. `FUN_020351cc`/`FUN_020351dc` are the vendor's hopping, with the channel
setting inlined.
What the code does:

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

Every frame the keyboard sends (as master; the payload of `ing2p4g_start_2p4g_tx`) starts with one header byte, `flag_a << 2 | flag_b << 1` (two state bits kept by the
driver, likely sequence and acknowledgement bits), followed by the payload. Reports go through a queue: the
function the decompilation names `ble_hid_send_report` (0x02035404) pushes to it and sends the next queued frame.

The dongle's replies come back in its acknowledgement payload (the library lets the slave set the ACK content with
`SetCont_rx_int`), with commands in their third byte:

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

**The dongle's side:** it listens on the pairing address only for about 500 ms after it is powered (a 0x7a120 µs
timer started at boot; when it expires it reloads its bond record), on the first hop frequency, 2405 MHz. Even a
bonded dongle does this. So to re-pair, the keyboard has to be sending pairing frames already when the dongle is
plugged in: put the keyboard in pairing mode, then replug the dongle (the way it is done with the stock firmware).

## The dongle

From its USB descriptors (2026-12-09, nothing sent to it) and its firmware update file:

* **36b0:3002**, manufacturer "RDMCTMZT", product "Wireless 2.4G Dongle", serial "19971217", bcdDevice 1.05, full
  speed. Same vendor and serial string as the stock keyboard firmware.
* **Same chip as the keyboard.** The update file (`36b0_3002_0.bin`, 36752 bytes) has the INGCHIPS update header the
  keyboard's updates use: chip `ING91680C_TB`, project `HS_DG_WH_V01`, version V2.2.7, load address 0x02027000, 144
  blocks of 256 bytes; both header and payload CRCs check. It runs the `noos_mini` platform from SDK 8.4.16 (its 29
  platform calls all match that bundle) and has the same `[Transport]`/`[CMD]` updater code as the keyboard.
* Its firmware has the 2.4G library (built with a different compiler: register addresses come from MOVW/MOVT, at
  0x020271ce-0x020278a0), the pairing address and CRC init (0x0202ef11), the same six-frequency hop table
  (0x0202fea6), a debug UART console from INGCHIPS's 2.4G examples (`rxcon`, `rxone`, `ackone`, `bondwrite`,
  `bondread`, `bondclr`, ...), and a `[UCM Command] Modify USB Info` command that changes its USB VID, PID and name.
  It also contains the string "QMK keyboard".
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

* The stock keyboard's exact hop timing and idle send interval (the driver below polls every 8 ms, from the dongle's
  45 ms receive timeout and INGCHIPS's examples).
* What `a1` carries in each direction (VIA over the dongle), and `a8`/`ab`.
* What the undocumented link-layer flag 0x20 does inside the platform (set by the library's switch to 2.4G).
* The dongle side of each of these: its firmware isn't decompiled yet.

## Ways forward

1. **Use INGCHIPS's library** for the radio and write the vendor protocol (pairing, hopping, frames, report queue)
   on top. The fastest way to a working link with the stock dongle, since both sides already use it. But the library is
   a precompiled Keil (armcc) archive with no licence, which needs checking for linking with GCC, can't go into QMK or
   ChibiOS upstream, and needs a startup file change (`ing2p4g_init_dual_mode`). It could be a local, out-of-tree option
   fetched at build time. Linking it with GCC works, see below.
2. **Reimplement the library's register sequences** in an open driver, using its documented API and behaviour
   (`ing_2p4g.h` and the README) as the specification and the sequences above, rather than copying the decompiled
   code, to keep the port's licence clean. The work is in getting the timing right on an undocumented block, tested
   against the real dongle.
3. **Bluetooth first:** run the platform's BLE host task in the port (`ing916BleStart()` in lib/chibios-ing916) and add
   HID over GATT. It uses documented APIs, and the 2.4 GHz work builds on the same radio sharing.
4. **Our own dongle firmware:** possible, since the dongle is an ING916 with the same updater channel; with the
   stock image (`36b0_3002_0.bin`) as the recovery image.

## Linking INGCHIPS's library with GCC

Tested 2026-12-10 with a scratch ChibiOS project (the port's USB demo plus a test that switches to 2.4G, sets the
channel, sends a frame and switches back). It builds and links; it hasn't run on the keyboard.

* `BLE_2P4G_Switch.lib` (the copy in the repository's `lib/`, 438712 bytes, dated 2024-08-03 in its readme) is an
  `ar` archive of two ELF objects built by Arm Compiler 6.22 (armclang) for Cortex-M4 with hard-float calls and small
  enums, the same ABI as the port. Only `ing_2p4g.o` is needed; `common.o` holds old SDK drivers.
* The objects compare with the stock images: 7 of its 13 relocation-free functions are byte-identical in the dongle's
  and the P75's firmware, 6 in the GMK68's V102.
* **RAM code:** 3136 bytes in a `.ram_code` section (transmit, interrupt handling, radio setup). Renaming it to
  `.ramtext` (`arm-none-eabi-objcopy --rename-section .ram_code=.ramtext`) puts it in ChibiOS's `.data`, which the
  startup code copies to RAM. The linker adds long-branch veneers between RAM and flash.
* **Imports:** platform functions the port already resolves (`btstack_reset`, `ll_malloc`, `platform_get_us_time`),
  newlib's `__aeabi_memcpy`, and a few that need small shims: armlib's `__2printf` and `_printf_*` markers (only
  `mon_print_ver` prints), `SetGPIOFuncSel` (only the library's debug pin functions) and `DelayMS`.
* **Interrupts:** `ing2p4g_init_dual_mode()` only sets VTOR to the app's `__Vectors`. The example startup file routes
  every exception through one handler that offers it to `_2P4G_IrqHandler(exception)` and otherwise jumps to the
  platform's handler in a table it assumes at 0x02002000. The library claims only exception 28 (IRQ 12, the link
  layer) while it is in 2.4G mode. **On the GMK68 that assumption is wrong:** 0x02002000 holds only the platform's
  stack pointer and reset address, then code; the platform's table is in RAM at **0x20000000** (VTOR when `main()`
  runs, 64 interrupt lines, IRQ 12's handler at 0x20001b35). Forwarding through 0x02002000 locked the core up at the
  first interrupt. The way that works: copy the table VTOR points to into RAM, replace entry 28 with a wrapper that
  calls `_2P4G_IrqHandler(28)` and otherwise the original handler, and make that copy `__Vectors`.
* Watch at run time: the BLE controller must be idle when switching (no advertising, connections or scanning); enum
  out-parameters (`ing2p4g_get_state`) are one byte, which matches the port's small enums.

### First runs on the keyboard (2026-12-10)

A test firmware (the port's USB serial demo with the library, commands `info`, `ble`, `vec`, `rssi`, `pair`) was
flashed several times. Results:

1. Forwarding through 0x02002000 locked the core up at the first interrupt after VTOR moved (see above).
2. With the table copied from VTOR, `info` worked. **Starting the platform's BLE host thread (`ing916BleStart()`,
   its first run) hung the chip** with interrupts dead (SysTick too: a timer-based fallback to the bootloader didn't
   fire), before any 2.4G code ran. The library needs that thread (mode switches run on it, `ll_malloc` needs the
   controller), and so does Bluetooth, so it is the next thing to fix, with SWD to see where it stops.
3. With SWD the cause showed up as a ChibiOS halt `SV#10` on the BLE host thread, in the port's `queue_send_msg`. The
   platform calls the port's queue and event functions from inside its own critical sections (PRIMASK set). With
   `CORTEX_SIMPLIFIED_PRIORITY` the kernel lock is PRIMASK too, so `chSysGetStatusAndLockX()` takes no lock there and
   the state checker rejects the I-class call that follows; without the checker, `chSchRescheduleS()` would switch
   threads inside the platform's critical section. **Fixed** in lib/chibios-ing916 (branch `gmk68_wireless`,
   `ing916_gen_os.c`): when interrupts are already masked, the lock is recorded for the state checker and the
   reschedule is deferred to the reschedule interrupt.
4. With the fix, all of it runs: the BLE host thread starts and the core idles with the link-layer interrupts (IRQs
   9-12) enabled; the RAM table copy with the IRQ 12 wrapper works; switches to 2.4G and back succeed every time.
   * `rssi` (listen only, `RSSI_LISTEN`): about 3-6 on 2405-2445 MHz, 230-290 on 2460 and 2469 MHz (likely Wi-Fi
     channel 11 nearby).
   * `pair` (master, pairing address and CRC, TX power 8, `00 a5 01` 40 times per frequency, 3 rounds): all 720
     transmissions completed with an event and no start errors, but **no acknowledgement on any frequency**, before
     and after replugging the dongle, and after sending the dongle a re-pair report (below).

The likely reason is on the dongle's side: it is bonded. Its firmware keeps the same key 0xE0 record as the keyboard
(`[state][address]`, state 2 = bonded). At power-up a bonded dongle listens only on its stored address, so a replug
doesn't make it listen on 0x1234567a. It goes back to the pairing address (in RAM only, the bond stays) when its
report handler sees a report whose first four bytes are `aa aa aa aa`. Writing `aa aa aa aa` + 60 zero bytes to the
vendor interface through hidraw gave no answer and changed nothing visible. That interface uses report ID 0x3F and
hidraw sends the first byte as the report ID, so the report probably didn't reach the handler the way the vendor's
tool sends it; how that tool frames it is not known yet. A paired dongle answers only `a5 02` with a new address, which
the test never sends, so the dongle's bond was not touched.

Correction from the dongle's USB handler: it dispatches on the first byte of what arrives on EP 5 OUT (report IDs
2-6, `aa`, `3f`), so the raw `aa aa aa aa` write was the right framing. It then retries the switch until the radio is
idle and echoes the report on EP 0x84; Linux drops that echo (unknown report ID), so whether it switched can't be
seen from hidraw. Also, an unpaired dongle (record state 1, the image's default `01 7a 56 34 12`) starts in pairing
mode at power-up, so the bond may not be the reason.

A further run with the radio's interrupts counted (`pair` with headers 00, 02, 04 and 06, 960 frames): every frame
raised the TX-done and RX interrupts and ended with status 2 (`ING2P4G_TIMEOUT_ERR`, nothing received in the
acknowledgement window), and the access-address match interrupt never fired. So the radio transmits and listens as the
library intends, but nothing on 0x1234567a reaches it. The frame layout matches what the dongle checks (`Data[0]`
header, then `a5 01`; its handler skips the header), and the radio parameters match the dongle's own configuration
(slave, 1M, whitening on with index 0, CRC init 0x123456; it uses TX power 0x3f and timeout 72).

**First link with the stock dongle (2026-12-10).** The dongle's 500 ms pairing window after power-up (see Pairing)
explains the above. A `pairloop` command sends `00 a5 01` continuously, one frame per hop frequency in turn (about
2 ms a frame), while the dongle is replugged. 12.2 s into the run, about when the dongle was plugged in:

* six frames, one per frequency, ended with statuses 96 and 98 (0x60, 0x62: outside `ing2p4g_status_t`; not
  understood, possibly the dongle's radio starting up);
* then the dongle acknowledged every frame on **2405 MHz** (one in six, 12 ms apart), at -65 to -73 dBm: first with
  a 1-byte payload `00` (its empty acknowledgement, header only), then with `04 a5 01`, which is header `04` plus
  `a5 01`, the dongle's step-1 pairing answer;
* the run stopped at 10 acknowledgements (6313 frames in all, the rest timed out; 11 access-address matches).

So the library, the port, the RAM vector table and the frame format all work against the stock dongle. The test
stopped before step 2 (`a5 02` with an address), so the dongle's bond was not changed.

**Pairing and the first keystrokes (2026-12-10).** Two more commands, written from the stock keyboard's code
(0x02032fd2-0x02033260) and the dongle's:

* `link` runs the whole handshake on a dongle replug and sends a key. The frame header follows INGCHIPS's
  reliable_tx example, which the vendor protocol uses: SN in bit 1, NESN in bit 2. SN toggles on every
  acknowledgement; an acknowledgement payload is new when its SN equals our NESN, which then toggles; an
  unacknowledged frame is resent unchanged. The first run failed after `a5 02`. The stock keyboard switches to the new
  address **as soon as its `a5 02` frame is acknowledged** (0x02035450), and so does the dongle on receiving it; the
  dongle's `a5 02` echo then comes on the new address. With that, the second run paired in 9 ms: dongle `a5 01`, us
  `a5 02 38 84 41 66` (address 0x66418438), dongle `a5 02 38 84 41 66` on the new address, us `a5 03`, dongle
  `a5 03`; then TX power 0x3f. The dongle stored the bond. Its next payload was `a0 00` (the host's LED state). The key
  frames were acknowledged but didn't reach the host: they went out about 1.3 s after the plug-in, while the dongle was
  still enumerating, and it drops reports until USB is configured.
* `keys ADDR` reconnects to a bonded dongle the way the stock keyboard does when it enters 2.4G mode with a stored
  address: on the bonded address at TX power 0x3f, the dongle offers `a6 01`, we send `a6 01`, it answers `a6 03`
  (connected in 6 ms, on 2405 MHz). Then three Right Shift taps as `a0 0b` + an 8-byte boot keyboard report
  (`20 00 00 00 00 00 00 00`, then zeros, 50 ms apart): **all three reached the host** on the dongle's interface 0
  (`20 00 00 00 00 00 00 00` / `00 ...`, read on its hidraw node). The link held for 5 s, 2520 of 2560 frames
  acknowledged.

The dongle's side of the paired link, from its firmware: a payload starting `a0` is a report, its second byte the
type: `0b` boot keyboard (8 bytes, interface 0), `0c` NKRO (31 bytes), `0d` mouse (5), `0e` consumer (2), `0f` system
control (2). `a1` is VIA raw HID, `a6 01` restarts the handshake, `ab` is handled too; other first bytes are ignored.
On connect and disconnect it sends a notice on its VIA interface (`aa d0 00 00 18 00 00 55 01 b0 36 00 00` then `04`
connected, `02` disconnected) and releases all keys on every interface.

The dongle is now bonded to 0x66418438. The stock firmware would need pairing again (pairing mode on the keyboard,
then replug the dongle).

## The QMK driver (2026-12-10)

**First test (2026-12-10, `zuoya_gmk68_via_2p4g_bonded_update.bin`):** Fn + R moved typing to the dongle, which
reconnected with its existing bond (0x66418438) and no pairing; with the USB cable unplugged the keyboard ran on
battery and kept typing through the dongle.

**Second test (`zuoya_gmk68_via_2p4g_update.bin`, no preset address):** the R key blinked red (no dongle paired);
holding Fn + R for 3 s and replugging the dongle paired it with a new address (R blinking fast, then solid blue) and
typing went through the dongle; after a power cycle on battery it reconnected by itself, so the address was kept in
EEPROM. Media keys work through the dongle too, and unplugging USB while the keyboard runs moves it to the dongle.
Mouse keys work as well: the dongle passes the `0d` frames on as its interface 2 report 2 (buttons, x, y, wheel,
pan), with movement, both buttons and both scroll directions seen on the PC.

**Range and recovery test (2026-12-11),** measured on the PC from the dongle's reports while a mouse key was held
(one report every 21 ms when every frame gets through):

* Next to the PC, 3 m away and in the next room: a report every 21 ms, never more than 30 ms apart. At the farthest
  spot (more walls): a dozen gaps of 40-92 ms (frames sent again) and one reconnection, during which the pointer
  stopped for about 0.45 s; the user noticed no drop.
* Out of range, then back (dongle partly wrapped in foil, link at its limit): the link dropped and came back 10 times
  in 18 s; each time the keyboard was connected again 2 ms to 250 ms later, once 1.85 s.
* Dongle unplugged and plugged in again: the pointer moved 0.64 s after the dongle's HID nodes came back (including
  the user's reaction time).
* Next to a running microwave oven or the Wi-Fi router: 9.5 s of reports, never more than 22 ms apart.

Which channels the dongle used isn't visible from the PC, so channel hopping is only tested indirectly (through these
reconnections).

**The dongle's link events:** on every reconnection the dongle sends, without being asked, a 32-byte report on its
VIA interface (interface 1): `aa d0 00 00 18 00 00 55 01 b0 36 00 00 02 00 ...` when the link drops (or the
keyboard asks again with `a6 01`), then the same with `04` instead of `02` once it is connected again. With the
`02` it also releases every key and button on interfaces 0 and 2 (all-zero keyboard, NKRO, consumer and system
reports). `b0 36` is its vendor ID (0x36b0); the other bytes aren't known.

Way forward 1, as an optional build: `gmk68_2p4g_link.c` (the radio link) and `gmk68_2p4g.c` (QMK side, now
`gmk68_wireless.c`), enabled by
`GMK68_2P4G_LIB_DIR` (readme.md). The library is extracted from the given `BLE_2P4G_Switch.lib` into the build
directory at build time (`post_rules.mk`), so nothing of it is in the tree.

**Link thread** (`2p4g`, NORMALPRIO + 1, 1 KB stack). Started when 2.4 GHz is first needed: it starts the platform's
BLE host thread (`ing916BleStart()`), copies the interrupt table with IRQ 12 wrapped, sets `__Vectors`, and switches
modes on the host thread, as the radio test did. The library's event callback signals a semaphore through the port's
foreign-ISR helpers and the reschedule interrupt, so the thread sleeps between frames. States:

* **No bond:** waits for pairing.
* **Searching:** bonded address, TX power 0x3f, `a6 01` queued; one frame per frequency in turn, then a pause (10 ms
  for the first 10 s, then 200 ms; a sweep takes about 12 ms, less than the dongle's 45 ms on each frequency when it
  hops). On the first acknowledgement it stays on that frequency; on the dongle's `a6 03` it is connected. It asks
  again (`a6 01`) after 500 ms without an answer, or when the dongle offers `a6 01`.
* **Connected:** sends queued reports at once and polls every 8 ms otherwise (again at once after a reply or with
  more reports queued). After 5 misses it moves to the next frequency on every frame; after 400 misses (about 1 s)
  it goes back to searching. On connecting, and after any new `a6 03`, it sends the last report of each type again,
  so the dongle doesn't keep a key the keyboard released meanwhile. The dongle's `a6 01` while connected is
  answered with `a6 01`; `a0 <leds>` sets the host LED state.
* **Pairing:** the stock sequence (see Pairing above) at TX power 8 on 0x1234567a, one frame per frequency until
  the dongle answers, for up to 60 s; it starts over after 300 misses once the dongle had answered. The new address
  comes from `platform_rand()` and the clock; it is kept in the EEPROM word by the main thread.
* 100 frames in a row without an event from the library (or refused by it) restart the radio (back to BLE mode and
  into 2.4G again).

Reports are queued (32 entries) only while connected. Keyboard reports go as `a0 0b` boot reports (NKRO reports are
folded into 6 keys; `GMK68_2P4G_NKRO` sends `a0 0c` instead, which the dongle has but nobody tried), consumer as
`0e`, system as `0f`, mouse as `0d`. Raw HID (VIA) replies always go to USB.

**Where reports go** (`gmk68_wireless.c`, QMK's own host driver switch, `host_set_driver()`): QMK's connection framework
(`CONNECTION_ENABLE`) has an `OU_2P4G` host but no driver behind it, and its auto mode picks no host without USB, so
the keyboard code chooses itself and handles the `OU_*` keycodes. USB can't tell an unplugged cable from a sleeping
host, and on battery the idle bus may look suspended: the build sets `NO_USB_STARTUP_CHECK` and runs QMK's suspend
loop itself, only after a host had configured the keyboard; in auto mode a key press that doesn't wake the host
(within 2 s with remote wake-up) moves to 2.4 GHz.

**Guesses to check on the hardware** (each untested):

* The callback-to-semaphore path (the radio test polled with 1 ms sleeps instead).
* The event, RX and TX interrupt enables at 0 (the first `pair` runs used 0; `link`/`keys` used 1).
* Hopping and searching against a dongle that moves: only a fixed 2405 MHz was seen so far.
* The 8 ms idle poll keeping the dongle connected, and the dongle releasing keys after about 3 s without frames
  (seen once).
* That the keyboard runs on battery at all with this QMK (the stock firmware's power handling isn't ported), and
  what the USB driver state is with no host.
* Auto-mode suspend handling: a sleeping PC with remote wake-up should still wake from a key press.

**Test plan:** images in /home/ricardo/gmk68/builds_2p4g/ (not in any repo): `zuoya_gmk68_via_2p4g_update.bin`
(VIA, must pair), `zuoya_gmk68_via_2p4g_bonded_update.bin` (VIA, starts with the dongle's current bond 0x66418438
when the EEPROM word is empty), `zuoya_gmk68_swddebug_2p4g_bonded_update.bin` and its ELF (SWD while it runs).

1. Flash the bonded VIA image, USB plugged in, dongle plugged in. Typing over USB works as before.
2. Fn + R: the R LED blinks blue, then stays blue for 2 s; typing now goes through the dongle (`hid_report_log.py`
   or the dongle's hidraw node shows it). Caps Lock's LED follows the host.
3. Fn + T: back to USB.
4. Unplug USB, power on battery: after 5 s, 2.4 GHz (R LED). Unplug while running: press a key.
5. Pairing: hold Fn + R for 3 s (fast blinking), replug the dongle: connected; the address is saved (survives a
   power cycle).
6. If something fails: the `swddebug` image with the Pico, read `gmk68_2p4g_stats` (frames, acks, misses, no_event,
   start_errors, replies, hops, lost, connects, pairings, switch_errors, dropped, restarts, addr, state, freq).

## The Bluetooth driver (2026-12-11)

Way forward 3, as an optional build (`GMK68_BLUETOOTH=yes`): `gmk68_ble.c`, on the BLE host in the platform binary
(noos_mini v2.3.39). Everything it calls is in the binary's API (`apis.json`) and declared in the SDK's noos_mini
headers, which the port now vendors with the SDK's GATT database builder (`att_db_util.c`); no closed library.

**What the platform offers:** GAP with extended advertising, an ATT server with notifications, the Security Manager
with bonding, the bond database (`le_device_db`) on a key-value store whose backend the app provides, L2CAP
connection parameter requests. Not in this release: LE Secure Connections (no ECC engine hook,
`ll_install_ecc_engine` is marked unavailable), so pairing is LE Legacy. With no display or keypad on the
keyboard's side it is "Just Works": the link is encrypted once bonded, but a recording of the pairing itself would
let someone work out the keys.

**GATT:** GAP (name "GMK68", appearance keyboard, preferred connection parameters), Device Information
(manufacturer, PnP ID with the USB IDs 36b0:3057) and HID: HID information, report map, control point, protocol
mode, and Report characteristics for QMK's keyboard (report ID 1, with its LED output report), mouse (2), system (3)
and consumer (4) reports, plus the boot keyboard input and output reports. The report map is QMK's. Reports need an
encrypted link (minimum key size 7 in the attribute flags); the keyboard asks for encryption as soon as a host
connects (`sm_config(..., request_security = 1, ...)`).

**Slots:** three, each a separate device to the hosts: its own static random address and one bond. Selecting a slot
advertises to its host (connectable, not discoverable: 30 ms for 30 s, then 200 ms, for 60 s in all; also after
the link is lost, at start-up and after a pairing times out). When the host closes the link itself (HCI reasons
0x13-0x15: it goes to sleep, turns Bluetooth off, shuts down), or after those 60 s, the keyboard stops advertising
until a key is pressed (no LED meanwhile): advertising all the time would wake a sleeping host as soon as it went to
sleep, and run the battery down. The key press that brings it back also wakes a host that lets Bluetooth wake it;
the key itself isn't typed.

**Waking the PC:** Linux allows the keyboard to wake it (BlueZ sets "WakeAllowed" on bonded HID devices), but the
Bluetooth adapter needs USB wake-up too, often disabled (on the test PC: USB 0489:e10a, `power/wakeup` disabled,
while the 2.4 GHz dongle's is enabled, so the dongle woke the PC and Bluetooth didn't). To enable it until the next
boot: `echo enabled | sudo tee /sys/bus/usb/devices/<adapter>/power/wakeup` (the adapter's USB device is
`readlink -f /sys/class/bluetooth/hci0/device/..`); a udev rule keeps it. Pairing (held key, or a slot
with no host when selected) advertises as discoverable for 60 s under a new random address, so the slot's old host
doesn't reconnect in the meantime; the first host to bond becomes the slot's and the slot keeps the new address
(the old bond is deleted unless another slot uses it), and on a timeout the slot goes back to its old address and
host. Which host connected is decided once the link is encrypted (without pairing, only a bonded host can): the
SM's bond for the connection (`sm_le_device_key()`), else the bond's address; other hosts are dropped, as are Just
Works requests outside pairing and connections not encrypted within 10 s. The same host may be on several slots (dual boot, or a test with one PC): the
host's bond is shared (the SM keeps one per host and updates it when the host pairs again), and the link keys don't
come from it (LE Legacy: the keyboard derives them from its root keys and what the host sends when it reconnects).
Found on the hardware: the first build moved the host's bond to the slot it paired last, emptying the other slot.

**Threads:** the BLE host thread does all GAP/SM/ATT work, in `reconcile()`, which brings the state in line with
QMK's requests (on/off, slot, pair, unpair); events call it, and QMK pushes it every 200 ms through
`btstack_push_user_runnable()`, which also clocks the timeouts. Reports are queued by QMK's thread (32 entries,
falling back to the current state of each report if the link falls behind) and sent as notifications when the ATT
server can; when a link becomes encrypted, the current state of each report is sent first.

**Storage:** the BLE host's key-value store (where `le_device_db` keeps its bonds) is backed by the driver
(`kv_init_backend`): 8 fixed entries of up to 126 bytes in RAM (a bond is 92), so pointers the host keeps stay
valid; QMK's thread writes them to EEPROM a second after the last change. With the slots' addresses and bonds,
random SM root keys, the dongle's address and the last wireless mode, that is QMK's keyboard datablock
(`EECONFIG_KB_DATA_SIZE` 1088, `gmk68_store.h`). The datablock's version takes over the keyboard word where builds
without Bluetooth keep the dongle's address, so the first start of a Bluetooth build carries it over
(`eeconfig_init_kb_datablock()`).

**With 2.4 GHz:** the two share the radio and the host thread (`gmk68_radio.c` starts it once). Bluetooth must be
idle (not advertising or connected) before the 2.4 GHz link switches the radio, and the link must be off before
Bluetooth starts; the mode switch waits for each. Switching back to BLE resets the controller (`btstack_reset()`,
seen as an HCI reset command complete): the driver then sets up advertising again.

**Found on the hardware (2026-12-11, BlueZ on Linux):** the host thread starts through
`PLATFORM_CB_EVT_PROFILE_INIT` and reports working; Just Works pairing, bonding, encryption and typing work; a host
pairing again keeps its store entry (updated in place, `kv_value_modified_of_key`, no new key); reconnection was
rejected by the first build (it matched the address resolution event's `le_device_db_index` with the bond's key;
the second build asks `sm_le_device_key()` and compares addresses, and reconnects); the first build also moved a
host's bond to the last slot it paired. Counters for debugging: `via_test.py ble` (gmk68flash) on the VIA build,
custom value 7 (`gmk68_ble_stat()`). With the third build, two slots paired with the same PC each reconnect, slot
names show ("GMK68 BT-1"), and power cycles reconnect. BlueZ doesn't mark the keyboard Trusted (a host setting:
Blueman sets it only on "always accept" of a service authorization; not needed to reconnect). Each flash of a new
VIA build resets the EEPROM, pairings included: VIA's magic is the build date (`QMK_BUILDDATE`), and
`eeconfig_is_enabled()` checks it; `SKIP_VERSION=yes` fixes the date so the EEPROM survives flashes. Also working: switching between 2.4 GHz and
Bluetooth without a reflash, Caps Lock, media and mouse keys, reconnecting on battery in auto mode, pairing a slot
again and the pairing timeout. Waking the suspended PC with a key press works with the fourth build and the
adapter's USB wake-up enabled; after that resume Blueman showed the keyboard as disconnected while it typed (the
kernel logged "Command not allowed when scan/LE connect" during the resume; a host-side glitch, gone after the next
connection). macOS: pairs and types (2026-12-11, with the fifth build's connection parameters). Not tested:
Windows, Android, iOS.

**Guesses still to check:**

* That the attribute flags' key size bits (encryption required) refuse report access on an unencrypted link
  (BlueZ always encrypts first, so this wasn't exercised). Confirmed: hosts take notifications after reconnecting
  without writing the CCCDs again, and changing the SM's identity between slots works.
* That the host's setup (GATT database, handlers, SM) survives `btstack_reset()` after 2.4 GHz.
* The connection parameters (7.5-15 ms, no latency): Apple hosts ask for at least 11.25 ms and refuse others; the
  link then keeps the host's choice. The fifth build asks for 15 ms with a latency of 20 instead (below).

**Test plan:** images in /home/ricardo/gmk68/builds_ble/ (not in any repo): `zuoya_gmk68_via_ble_update.bin`
(VIA, Bluetooth only), `zuoya_gmk68_via_ble_2p4g_update.bin` (VIA, Bluetooth and 2.4 GHz) and
`zuoya_gmk68_swddebug_ble_2p4g_update.bin` with its ELF (SWD while it runs); the first build. Later builds:
`zuoya_gmk68_via_ble_2p4g_v2_update.bin` (host check, slot names, counters), `..._v3_update.bin` (a host on
several slots), `..._v4_update.bin` (advertising stops when the host leaves; a key press brings it back).

1. Flash the Bluetooth-only image. USB typing works as before.
2. Fn + Q: the Q LED blinks fast (pairing). On the PC, add a Bluetooth device: "GMK68" shows up; pair it. Q stays
   blue for 2 s; typing goes over Bluetooth (unplug USB, or it already goes there after Fn + Q). Caps Lock's LED
   follows the PC; media keys work.
3. Power the keyboard off and on (or Fn + T, then Fn + Q): it reconnects without pairing.
4. Fn + W: a second host (phone) pairs on slot 2; Fn + Q / Fn + W switch between them.
5. Hold Fn + Q for 3 s: slot 1 pairs again (new address); the PC's old entry no longer connects.
6. Then the combined image: Fn + R to the dongle and back to Fn + Q; both should reconnect, and the 2.4 GHz pairing
   address should have carried over from the 2.4 GHz-only build.

**Getting a hung test firmware back to the bootloader without SWD:** the port's demos leave for the bootloader when
the host doesn't configure them within 20 s, and that runs before anything else. As root, set
`/sys/bus/usb/devices/usbN/authorized_default` to 0 for the keyboard's bus, replug the keyboard, wait about 25 s,
then set it back to 1 and write 1 to the bootloader device's `authorized`. Used twice on 2026-12-10.

## Battery and power saving (2026-12-11)

In the wireless builds, `gmk68_power.c`. Tested on the keyboard on 2026-12-11 (results at the
end of this section).

**Battery level:** measured as the stock firmware does (`decompiled/src/app_keyboard_power.c`): the battery
voltage, halved by a divider, on ADC channel 4 (no pad setting needed); 15 samples in continuous mode, their median,
times 2. 3.1 V reads 0 % and 4.1 V 100 %, linear in between (as stock). The reported level only goes down on battery
and only up on USB power, 1 % per measurement (one every 20 s, the first 1 s after start-up), so the load and the
charging current don't make it jump; the charger's status pin reading "done" with the level at 99 % or more sets
100 %. GPIO30 is high with USB power (the charger's input, read with no pull), GPIO23 is the charger's status (pulled
up, low once charged). The ADC is read through the ChibiOS port's ADC driver (ADCD1, enabled for the wireless
builds in `halconf.h` and `mcuconf.h`), which sets it up as stock: clock divider 4, the SDK's
`ADC_Calibration(SINGLE_END_MODE)` and `ADC_VrefCalibration()`, the factory calibration with a static table, and the
SDK's factory data getters replaced by read-only ones (the SDK's rewrite the factory data sector at 0x02001000 when
they don't find a valid copy there, and the keyboard must never write that). A measurement is started and polled, and
given up after 4 ms. Until 2026-12-14 the keyboard did this itself, with the SDK's driver compiled in `gmk68_adc.c`.
Without the copy (the stock firmware made one, so it should be there), the driver reads the calibration words in the flash security area, and
failing that the level uses a nominal 3.3 V reference (`via_test.py power` shows which: ADC flags).

**Where the level shows:**
* Fn + B (or `QK_KB_1`, VIA 0x7E01): the number row for 3 s (as long as it's held), one key per 10 %: green above
  50 %, yellow above 20 %, red below; the last key blinks while charging. It also shows with the lighting off.
* Bluetooth: the Battery Service (0x180F, Battery Level with read and notify), after the HID service so that the
  earlier handles don't move. Notified when the level changes and after each reconnection. BlueZ shows it
  (`bluetoothctl info` "Battery Percentage", Blueman, upower). Hosts paired with an earlier build have to forget the
  keyboard and pair again to see the new service (the flash resets the pairings anyway).
* 2.4 GHz: not reported. The dongle's battery report format is unknown (its firmware isn't decompiled).

**Power saving, only on battery** (GPIO30 low and USB not configured; with USB power nothing changes):
* The CPU sleeps between scans: QMK's main loop never waits for anything, so the CPU ran flat out; on battery it now
  sleeps a tick (about 1 ms) each time round, and ChibiOS's idle thread waits for an interrupt (WFI, QMK's default
  `CORTEX_ENABLE_WFI_IDLE`), with the radio, USB and the tick as wake-ups. Plain WFI until the radio sleeps; then
  the chip deep sleeps (below).
* The LED chain's power (GPIO27 and GPIO18) is cut whenever nothing is lit: lighting off with no Caps Lock indicator
  or battery display. Even dark, the 68 LEDs draw some tens of mA. RGB Matrix stays as set.
* After 2 minutes without a key (`GMK68_LIGHTS_IDLE_MS`): lighting and the LEDs' power off, the loop sleeps 4 ticks.
  The next key brings them back (and is typed).
* After 10 minutes (`GMK68_SLEEP_IDLE_MS`): the radio sleeps too. Bluetooth disconnects and waits for a key, as
  after the host leaves; 2.4 GHz stops its link (as on a mode switch, which keeps the pairing). The loop sleeps 16
  ticks. The next key reconnects; that key isn't typed. Two seconds later, with nothing on the radio, the chip
  deep sleeps (below).
* Bluetooth asks for a 15 ms connection interval with a peripheral latency of 20 (was 7.5-15 ms, no latency): idle,
  the keyboard answers only every 21st connection event (315 ms); keys still go at the next event. Within Apple's
  rules (interval 15 ms, latency up to 30, interval x (latency + 1) up to 2 s, timeout over 3 times that). The cost:
  Caps Lock's LED may follow the host up to 0.3 s late.

**Deep sleep (2026-12-14).** As the stock firmware does it: once the radio sleeps (state SLEEP for
`GMK68_DEEP_GRACE_MS`, 2 s; no Bluetooth connection, advertising or pending request; 2.4 GHz link off; no battery
display; no VBUS), `chip_sleep()` in gmk68_power.c:
* stops the key scanner, the ADC and USB; drives the rows high and pulls the columns down, each column a deep sleep
  wake-up source on a high level (`GIO_EnableDeepSleepWakeupSource()`; deep sleep wakes from GPIO 0-17, 21-25 and
  29-37, which covers all 18 columns) and a GPIO interrupt on a rising edge; GPIO30 (VBUS) the same on a rising edge;
* turns on the port's power saving (`ing916PowerStart()`, the port's ing916_power.c: the idle thread hands its idle
  time to the platform, which deep sleeps between timers; the keyboard's chconf.h sets the idle hook and a 1 KB idle
  stack) with the clock reduction off, and the BLE host thread's idle wait raised to 1 s
  (`ing916BleSetIdleTicks()`);
* waits for a key or VBUS (the wake-up callback or the GPIO interrupt signals the main loop; it also looks every
  `GMK68_DEEP_CHECK_MS`, 1 s, and stops if the radio is wanted);
* then turns the power saving off and starts the scanner, LED driver and USB again; the ADC starts with the next
  measurement. The key goes through the scanner and QMK as before (it wakes the radio, and isn't typed).

The platform refuses deep sleep while a key is down or VBUS is there (`chip_prepare()`). Counters: `via_test.py
power` (chip sleeps, time, wakes by key, USB or radio; the port's sleeps, deep sleeps, time asleep, last wake-up
source). A trace of the last chip sleep, kept across a reset in `.ram0`: `via_test.py trace`.

Results (sleep test image, `GMK68_SLEEP_IDLE_MS` 60 s, on battery, Bluetooth): a key and plugging the cable both
wake it, the lights come back and USB enumerates; 3 sleeps, 143 platform sleeps of up to 1020 ticks, all deep,
93.0 s asleep of 93.4 s. The first try hung at once (a replug after 10 s reset it): the chip slept in the same
loop that entered SLEEP, right at the unplug, while the keyboard was switching to Bluetooth and the LEDs were still
powered. With the 2 s grace (and pending Bluetooth requests counted as radio activity) the same case works.

**The BLE host thread (port to-do item 2, results below):** with the noos bundle, the platform's controller runs when the host
thread calls `platform_controller_run()`, which the port does before each wait for a host message; idle, the
thread waited 1 tick and ran it again, 1024 times a second. Whether the platform tells the app when the controller
has work (`event_set` from its interrupts, as with the RTOS bundles) wasn't known. The port now wakes the host thread
on every `event_set`, makes the idle wait a setting (`ING916_BLE_HOST_IDLE_TICKS`, still 1 by default) and counts
what happens (`ing916BleHostStats()`, `via_test.py power`: host runs, waits, timeouts, queue sends and event sets,
from interrupts or not). If the event sets from interrupts follow the radio, the wait can grow; the `idle16` image
waits 16 ticks (16 ms) to try it.

**Debug counters:** VIA custom value 8 (`gmk68_power_stat()`, `via_test.py power`): battery mV, level, charge
state, the two pins, measurements, the last ADC median, ADC flags (1: factory calibration found, 2: calibrated
voltage, 4: last measurement timed out), power state, how many times the lights went off and the radio slept, the
BLE host counters, main loop iterations and uptime. Read over USB, so plugging USB in ends the power saving; the
counters keep counting (the keyboard runs on, from the battery, through a replug).

**Test plan** (images in /home/ricardo/gmk68/builds_ble/v5/, all with the battery and power code except the wired
ones):

| Image | What it is |
| --- | --- |
| `zuoya_gmk68_via_bt_2p4g_update.bin` | VIA, Bluetooth and 2.4 GHz: the main test image |
| `zuoya_gmk68_via_bt_2p4g_fasttimers_update.bin` | the same, lights off after 20 s and radio sleep after 60 s |
| `zuoya_gmk68_via_bt_2p4g_idle16_update.bin` | the same, the BLE host thread idles 16 ticks |
| `zuoya_gmk68_via_bt_update.bin`, `..._via_2p4g_update.bin`, `..._default_bt_2p4g_update.bin` | other wireless builds |
| `zuoya_gmk68_via_wired_update.bin`, `..._default_wired_update.bin` | no wireless: no change, for comparison |

Each flash resets the EEPROM: forget "GMK68 BT-n" on the PC and pair again, pair the dongle again (hold Fn + R 3 s,
replug it), set Home again. If an image hangs at start-up (the first battery measurement runs 1 s after it), switch
the keyboard off, then hold Esc while plugging USB in: bootmagic enters the bootloader before that.

1. Main image, USB plugged in: `python3 -I via_test.py power`: battery mV between about 3600 and 4200, a level,
   charge "charging" or "full", USB power pin 1, ADC flags. Every 20 s, measurements goes up by one. Typing, lighting,
   USB suspend and wake-up as before.
2. Fn + B: the number row shows the level (last key blinking while charging); also with the lighting off (Fn +
   Backspace). Check the level against the stock firmware's reading, if remembered.
3. Pair Bluetooth slot 1, then `bluetoothctl info <address>`: "Battery Percentage" matches; Blueman shows it.
4. Unplug USB, Bluetooth: typing as before (no lag), Caps Lock's LED follows within a fraction of a second, media
   keys. Optional, connection parameters: `sudo btmon` while it connects shows the connection update (interval 15
   ms, latency 20).
5. Fast-timer image on battery: after 20 s without keys the lighting goes off; a key brings it back and is typed.
   After 60 s Bluetooth disconnects (Blueman); a key reconnects in about a second (not typed), and typing goes on.
   The same on 2.4 GHz (Fn + R): the dongle comes back after the key.
6. Plug USB in and run `via_test.py power`: lights off count and sleep count went up, charge "charging", level not
   above the measured one; `via_test.py keyscan`: no overflows.
7. Main image, an hour or more on battery with use, then a night idle: the level drop compared with the stock
   firmware's battery life (the stock keyboard's figure, if known).
8. BLE host thread: after some Bluetooth use, `via_test.py power`: are host event sets ISR more than zero and rising
   with traffic? Then the `idle16` image: typing speed and feel, Caps Lock, pairing and reconnection the same as
   the main image? If anything is slower or drops, the platform doesn't signal everything and the wait stays 1.

**Results (2026-12-11, v5 and v6 images):**
* Battery: 4068 mV and 96 % while charging on the first reading, 4186-4200 mV and 100 % later, charge "full" once
  the charger is done; the factory calibration was found (ADC flags 3). The start-up ADC calibration doesn't hang.
  Fn + B shows the level; BlueZ shows the Battery Service's level ("Battery Percentage").
* Power saving on battery: the main loop drops from about 38,000 passes a second (USB) to about 1,000; the key
  scanner loses nothing (no overflows or timeouts); typing over Bluetooth and 2.4 GHz unchanged.
* Fast-timer image: the lighting (and the Caps Lock indicator) goes off after 20 s and comes back with a key; after
  60 s Bluetooth disconnects and 2.4 GHz stops, and a key reconnects both.
* The BLE host thread on Bluetooth: of 3,430 event sets, 2,612 came from interrupts, but 98 % of the waits still
  ended by the 1-tick timeout. With the `idle16` image (16-tick idle wait) pairing, typing, key repeat, Caps Lock,
  reconnection after a power cycle, slot switches and the wake from radio sleep all work as before, with 13 times
  fewer controller runs (about 75 a second instead of 1,024; 23 % of the waits ended early by a message or event).
  The wireless builds now set `ING916_BLE_HOST_IDLE_TICKS=16U` (post_rules.mk); the port's default stays 1.
* Found on the keyboard: with Pixel Fractal the 8 key kept the battery display's green afterwards: the effect
  mirrors columns 0-7 onto 16-9 and never draws the middle column (8 of 17). The display now blanks its keys once
  when it ends (v6).
* Once, with the first v5 image (switched to Bluetooth, then USB unplugged), the keyboard crashed; not reproduced
  since, with the debug image (GPIO scanning or the key scanner, crash-stop, probe attached or not since power-up)
  or the plain VIA image. If it happens again: plug USB back in before switching off; a fault makes the port jump
  to the bootloader (36b0:33ff), and its crash record (`ing916_crash`) can then be read over SWD.
* Debugging any keymap over SWD: `EXTRAFLAGS="-DGMK68_SWD_FREE -DING916_RESCUE_STOP=TRUE"` leaves GPIO3/GPIO4 out of
  the matrix (`post_config.h`, as the swddebug keymap does; Up/Down and Left are dead) and stops on a fault. The
  probe needs ground as well as SWDIO and SWCLK.
* 2026-12-13: the LEDs of Left, Down and Right (65-67, the end of the chain) stay dark with every image, v4
  included (it lit them before), while the others are fine; sending 4 extra LEDs after the chain changes nothing.
  Not the firmware: a bad solder joint on one of those LEDs; resoldering it fixed all three.

## The open 2.4 GHz driver (2026-12-14)

The ChibiOS port now has its own driver for the proprietary 2.4 GHz mode, `os/various/ingchips/ing916_2p4g.c`,
written from a hardware description of the mode (`docs/ING916_2P4G.md` in the port: the link-layer and RF registers,
values, order and timing, the descriptor and buffer layouts, and the API behaviour the GMK68 driver uses), which was
taken from INGCHIPS's library. It replaces the library for the master side: entering and leaving the mode, channel,
access address and TX power, acknowledged transfers, the interrupt (it installs the RAM vector table itself) and the
reply. `GMK68_2P4G=yes` builds 2.4 GHz on it; `GMK68_2P4G_LIB_DIR` still builds on the library, through the same small
adapter in `gmk68_2p4g_link.c`.

Differences from the library: every wait on the radio is bounded (the transfer start runs with interrupts masked);
the buffers are allocated from the controller heap on every entry and freed on exit, before `btstack_reset()` (the
library allocates once and keeps using memory the reset returned to the controller); and the end-of-transfer status
is cleared before the event callback.

**Results (v8-v10 images, VIA, Bluetooth and 2.4 GHz):** pairing with the dongle, typing, Caps Lock from the host, and
19 switches between 2.4 GHz and Bluetooth with typing on both and a Bluetooth pairing after them, all fine. The
controller heap has 1748 bytes free before the driver's 1324-byte allocation, and the same after it frees them
(`via_test.py power`: `BLE controller heap free` and the `2.4G` counters).

Fixed on the way (not the driver):
* Caps Lock's LED after switching from Bluetooth to 2.4 GHz: the dongle's `a0 <leds>` was dropped while the keyboard
  searched for the dongle, and the state was reset at the end of every session. It is now taken during the search
  and kept across sessions with the same dongle.
* On battery, in auto mode after USB had been used, the lights went off and on with every key press: a remote
  wake-up marks the USB driver active without a host, the bus suspends again, and so on, and the keyboard never
  decided it was unplugged. The USB suspend handling now runs only with VBUS present (GP30).

Seen once with the v9 image: BT-1 pairing failed twice after 2.4 GHz typing (no connection attempt reached the
keyboard: no connections, security failures or rejections in the counters), then BT-2 and BT-1 paired; and about a
minute earlier the keyboard restarted through the bootloader (a crash rescue; the record is lost in the bootloader).
Not reproduced with v10.

