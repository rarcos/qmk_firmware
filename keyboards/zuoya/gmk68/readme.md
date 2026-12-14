# Zuoya GMK68

A 65% (68-key) hot-swap keyboard with USB, Bluetooth and 2.4 GHz, built on the INGCHIPS ING9168x (sold relabeled as "RDM91683").

* Keyboard Maintainer: [Ricardo Arcos](https://github.com/rarcos)
* Hardware Supported: Zuoya GMK68, USB ID 36b0:3057
* Hardware Availability: sold by Zuoya and resellers

> **Status: experimental.** It runs on a GMK68 (2026-12-09, flashed over SWD): it boots, enumerates as "Zuoya GMK68"
> and types. It builds on an experimental ChibiOS port for the ING916
> ([chibios-ing916](https://github.com/rarcos/chibios-ing916)).
> Before flashing it, set up the recovery path and take a backup: the chip's ROM loader plus SWD, with a Raspberry Pi Pico
> as the probe. See [gmk68flash's RECOVERY.md](https://github.com/rarcos/gmk68flash/blob/main/RECOVERY.md).

Tested: the key matrix over USB, read by the chip's key scanner (13 keys at once), `QK_BOOT` into the vendor bootloader,
flashing QMK through that bootloader with gmk68flash, and EEPROM emulated in flash (settings kept across a power cycle),
NKRO (11 keys at once), the media keys (volume, mute, play/pause, next, previous), bootmagic (Esc held at power-up
clears the settings and enters the bootloader), and the RGB lighting (RGB Matrix, 68 LEDs) with its Fn keys and the Caps
Lock indicator, its settings kept across a replug, and USB suspend and wake-up (the LEDs go off while the host sleeps
and come back when it wakes; a key press wakes the host).
Battery level and power saving come with the wireless builds (tested 2026-12-11, see
[wireless.md](wireless.md)); deep sleep while the radio sleeps, woken by a key or the cable (2026-12-14). Wireless is optional (see below and [wireless.md](wireless.md)): 2.4 GHz with the
stock dongle works (pairing and typing, with USB plugged in and on battery, 2026-12-10); so does Bluetooth LE
(pairing, typing, three host slots, reconnection, 2026-12-11).

Make example for this keyboard (after setting up your build environment):

    git submodule update --init lib/chibios-ing916
    make zuoya/gmk68:default

The build writes `zuoya_gmk68_default.bin` (the app image) and `zuoya_gmk68_default_update.bin`
(the same image with the 128-byte INGCHIPS update header the keyboard's bootloader needs).

Flashing example for this keyboard: put it in its bootloader (see below), then

    gmk68flash.py flash zuoya_gmk68_default_update.bin

[gmk68flash](https://github.com/rarcos/gmk68flash) talks to the keyboard's own USB bootloader (36b0:33ff).
The vendor updater flashes the same file. QMK's `:flash` target does not support this bootloader.

See the [build environment setup](https://docs.qmk.fm/#/getting_started_build_tools) and the
[make instructions](https://docs.qmk.fm/#/getting_started_make_guide) for more information. Brand new to QMK?
Start with our [Complete Newbs Guide](https://docs.qmk.fm/#/newbs).

## Bootloader

Enter the bootloader in 2 ways:

* **Bootmagic reset**: Hold down Esc (the top left key) and plug in the keyboard. This also clears the saved settings
  (NKRO choice)
* **Keycode in layout**: Press the key mapped to `QK_BOOT`: Fn + \\ in the default keymap

The bootloader is the keyboard's own (36b0:33ff, at 0x02078000), not a QMK one. QMK replaces only the app at
0x02027000-0x02068FFF. To go back to the stock firmware, flash a stock update file the same way.

If the firmware crashes (fault, assertion or halt), it jumps to the bootloader by itself.

If the firmware doesn't start at all, hold the GPIO0 strap, tap the RS (reset) pad to enter the chip's ROM loader, and restore your
backup over SWD with `swd_flash.py restore`: see [RECOVERY.md](https://github.com/rarcos/gmk68flash/blob/main/RECOVERY.md).

## Notes

* **Matrix:** 5 rows × 17 columns: the stock firmware's rows 1-5 and its first 17 columns (its row 0 and 18th column
  carry no keys on this board). The chip's key scanner (KEYSCAN) reads it, as in the stock firmware (`matrix.c`, a
  QMK "lite" custom matrix): it drives the rows high into pulled-down columns (`ROW2COL`), debounces in hardware and
  reports the keys down on every scan, about 750 scans a second; QMK's debounce still applies on top. Each pad can
  only be one scanner row or column; `matrix.c` has the stock firmware's assignment and takes the pins from
  `matrix_pins` (a `NO_PIN` column isn't scanned). A keymap can go back to QMK's GPIO scanning with
  `GMK68_KEYSCAN = no` in its `rules.mk`. Its counters (scans, overflows, timeouts, most keys in one scan) are in
  `gmk68_keyscan_stats`.
* **EEPROM:** wear-leveling in the last 4 sectors of the stock settings area (0x02073000-0x02076FFF). The stock
  firmware keeps its own settings in that area, so after going back to it you may need its factory reset.
* **NKRO:** on by default (`host.default.nkro`); hosts that ask for the boot protocol (BIOS, boot menus) get 6KRO
  reports. Fn + N (`NK_TOGG`) switches between NKRO and 6KRO; the choice is saved. The default applies when QMK
  initializes its settings (a new keyboard, or after an EEPROM reset).
* **RGB lighting:** 68 WS2812-type LEDs, one per key, chained in rows from Esc to Right, data on GPIO28. QMK's
  `vendor` WS2812 driver for the ING916 sends each frame with the SPI controller and DMA, four SPI bits per LED bit,
  as the stock firmware does; it doesn't hold up the key scan. GPIO27 and GPIO18 power the LEDs: on while the keyboard
  is awake, off in USB suspend. Brightness is capped at 160 of 255, the stock maximum.
  Fn layer: Backspace on/off, Left/Right previous/next effect, Up/Down brightness, Enter color (hue),
  PgUp/PgDn speed; with Shift, each goes the other way.
* **Caps Lock indicator:** while Caps Lock is on, the Caps Lock key's LED is green, or red when the lighting is green
  (Digital Rain, or an effect drawn in the chosen colour with a green colour set). It follows the brightness, with a
  minimum (`GMK68_CAPS_LOCK_MIN_VAL`, 48), and also shows with the lighting off.
* **USB ID:** the same as the stock firmware's (36b0:3057).
* **Boot strap and SWD:** the ROM loader strap GPIO0 and the SWD pins GPIO3 (SWCLK) and GPIO4 (SWDIO) are matrix
  columns (under 4/R/F/C, Up/Down and Left). Holding GPIO0 high while the chip leaves reset enters the ROM loader,
  whatever QMK does. While QMK runs, GPIO3/4 are matrix pins, so SWD only works from the ROM loader.
* **Debug build:** `make zuoya/gmk68:swddebug` leaves GPIO3/4 out of the matrix (Up, Down and Left are dead), so SWD works
  while QMK runs (checked with GPIO scanning and with the key scanner). On a fault, assertion, ChibiOS halt or bootloader request it records the details in `ing916_crash` and
  stops instead of jumping to the bootloader; gmk68flash's `swd_inspect.py` reads them, with source lines from the ELF.
* **Wireless (optional builds, experimental):** Bluetooth LE and 2.4 GHz with the stock USB dongle (36b0:3002),
  each enabled separately:

      make zuoya/gmk68:default GMK68_BLUETOOTH=yes
      make zuoya/gmk68:default GMK68_2P4G=yes

  Bluetooth uses the BLE host in the chip's platform binary through the SDK's headers, no closed library; it is a
  HID-over-GATT keyboard (keys, media and system keys, mouse keys, Caps Lock state from the host) with three host
  slots, pairing with LE Legacy "Just Works" (the platform has no LE Secure Connections). 2.4 GHz uses the ChibiOS
  port's open driver for INGCHIPS's proprietary 2.4 GHz mode (`ing916_2p4g.c`, described in the port's
  `docs/ING916_2P4G.md`). For comparison it can still be built on INGCHIPS's 2.4G library instead, which has no
  licence and is not part of QMK: `GMK68_2P4G_LIB_DIR=/path/to/ing_2_4g_ref_imp/lib` names a local copy of its `lib/`
  directory (`BLE_2P4G_Switch.lib` and `ing_2p4g.h`, from
  [ingchips/ing_2_4g_ref_imp](https://github.com/ingchips/ing_2_4g_ref_imp)). Both modes can be built together.

  Reports go over USB while a host has configured the keyboard, and over the last wireless mode chosen when no USB
  host shows up within 5 s of power-up, or when USB is suspended and a key press doesn't wake it (unplugged).
  Fn + Q / W / E: Bluetooth slot 1 / 2 / 3; held 3 s: the slot pairs with a new host (it shows up as "GMK68 BT-1" to
  "GMK68 BT-3"; a slot without a host pairs when selected; one host may be on several slots). When the host
  sleeps or disconnects, a key press reconnects (and wakes a PC whose Bluetooth adapter may wake it). Fn + R: 2.4 GHz; held 3 s: pairing, then plug in (or replug) the dongle within
  60 s. Both also with USB plugged in, for power. Fn + T: back to automatic. From a keymap: `OU_AUTO`, `OU_USB`,
  `OU_2P4G`, `OU_BT`, `OU_NEXT`, `OU_PREV`, `BT_PRF1`-`BT_PRF3`, `BT_NEXT`, `BT_PREV`; `QK_KB_0` (VIA: 0x7E00) pairs
  the current wireless mode and `BT_UNPR` forgets its host or dongle. The LED of the mode's key (R, or the slot's
  Q / W / E) shows the link while the lighting is on: blue blinking while looking for the host or dongle, solid for 2 s
  once connected, fast blinking while pairing, red blinking with nothing paired. Keys go as 6-key reports. VIA works
  over USB only. With Bluetooth, the bonds, slot addresses, the dongle's address and the last wireless mode are kept
  in QMK's keyboard datablock (`gmk68_store.h`); without it, the dongle's address is in the keyboard's EEPROM word.

  Battery (wireless builds, `gmk68_power.c`): Fn + B (or `QK_KB_1`, VIA 0x7E01) shows the level on the number row
  for 3 s, one key per 10 % (green, yellow from 50 %, red from 20 %; the last key blinks while charging); Bluetooth
  hosts get it through the Battery Service. On battery, the CPU idles between scans, the LEDs' power is cut while
  nothing is lit, the lighting goes off after 2 minutes without a key and the radio sleeps after 10 (the next key
  reconnects and isn't typed); `GMK68_LIGHTS_IDLE_MS` and `GMK68_SLEEP_IDLE_MS` set the times.
  Flashing a new VIA build resets the EEPROM (VIA's check uses the build date), so pairings are lost unless the
  builds use `SKIP_VERSION=yes`.
  Both are tested (Bluetooth with Linux only so far). Code: `gmk68_wireless.c` (modes, keys, QMK host drivers),
  `gmk68_ble.c` (Bluetooth), `gmk68_2p4g_link.c` (the 2.4 GHz link; counters in `gmk68_2p4g_stats`). Details and test
  results in [wireless.md](wireless.md).
* **Drops and freezes (fixed):** on 2026-12-09 the keyboard froze (still on USB, no keys) and dropped off USB for about
  1 s a few times. The matrix delay waited on the DWT cycle counter, which a debugger stops when it detaches (pyOCD
  writes DEMCR = 0); `matrix_io_delay()` now counts instructions instead. No drop or freeze since. If one comes back,
  flash the `swddebug` build with a Pico on SWD (GND included): it stops on a crash and records it for gmk68flash's
  `swd_inspect.py`. The board's USB port is also loose, which can drop the keyboard on its own.
