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
Not supported: Bluetooth, battery level, sleep. 2.4 GHz with the stock dongle is an optional build (see below and
[wireless.md](wireless.md)): pairing and typing through the dongle work, with USB plugged in and on battery (2026-12-10).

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
* **2.4 GHz (optional build, experimental):** with the stock USB dongle (36b0:3002), using INGCHIPS's 2.4G library,
  which has no licence and is not part of QMK: the build includes it only when `GMK68_2P4G_LIB_DIR` names a local
  copy of its `lib/` directory (`BLE_2P4G_Switch.lib` and `ing_2p4g.h`, from
  [ingchips/ing_2_4g_ref_imp](https://github.com/ingchips/ing_2_4g_ref_imp)):

      make zuoya/gmk68:default GMK68_2P4G_LIB_DIR=/path/to/ing_2_4g_ref_imp/lib

  Reports go over USB while a host has configured the keyboard, and to the dongle when no USB host shows up within
  5 s of power-up, or when USB is suspended and a key press doesn't wake it (unplugged). Fn + R: 2.4 GHz only (also
  with USB plugged in, for power); held 3 s: pairing, then plug in (or replug) the dongle within 60 s. Fn + T: back
  to automatic. `OU_AUTO`, `OU_USB`, `OU_2P4G`, `OU_NEXT` do the same from a keymap, `QK_KB_0` (VIA: 0x7E00)
  pairs, `BT_UNPR` forgets the dongle. The R key's LED shows the link while the lighting is on: blue blinking while
  looking for the dongle, solid for 2 s once connected, fast blinking while pairing, red blinking with no dongle
  paired. The paired dongle's address is kept in the keyboard's EEPROM word (`eeconfig_read_kb`). Keys go as 6-key
  boot reports (`GMK68_2P4G_NKRO` sends NKRO reports, untried); media keys, system keys, mouse keys and the Caps
  Lock state from the host go through too. VIA works over USB only. Code: `gmk68_2p4g.c` (modes, keys, QMK host
  driver) and `gmk68_2p4g_link.c` (the radio link); counters in `gmk68_2p4g_stats`.
* **Drops and freezes (fixed):** on 2026-12-09 the keyboard froze (still on USB, no keys) and dropped off USB for about
  1 s a few times. The matrix delay waited on the DWT cycle counter, which a debugger stops when it detaches (pyOCD
  writes DEMCR = 0); `matrix_io_delay()` now counts instructions instead. No drop or freeze since. If one comes back,
  flash the `swddebug` build with a Pico on SWD (GND included): it stops on a crash and records it for gmk68flash's
  `swd_inspect.py`. The board's USB port is also loose, which can drop the keyboard on its own.
