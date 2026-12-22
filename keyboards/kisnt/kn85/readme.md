# Kisnt KN85

85-key wired / 2.4 GHz / Bluetooth keyboard by Kisnt (Shenzhen Youwei Technology).

* Keyboard Maintainer: [Ricardo Arcos](https://github.com/rarcos)
* Hardware Supported: Kisnt KN85 (Retro Beige), MCU **HFD1101KBA** (rebranded Sonix **SN32F248B**)
* Hardware Availability: https://www.kisnt.cn

The matrix, LED wiring and default keymap were recovered from the stock firmware v1.09
(build 2025-11-12), which ships inside the vendor's ISP updater in the
"Kisnt KN85 Retro Beige Driver 1.0.3.0" installer.

> **AI disclaimer:** this port was developed with the help of an AI assistant (Claude, by Anthropic).
> The reverse engineering of the stock firmware, the wireless protocol, the code and this
> documentation were largely produced by the AI under human direction. Every feature listed as
> working was tested on a real KN85, but the code has not been independently reviewed.
> Use it at your own risk.

| Item            | Value                                                                   |
|-----------------|-------------------------------------------------------------------------|
| Matrix          | 6 rows × 16 cols, COL2ROW, inputs active-low (pressed = low)            |
| Rows            | D11 D10 D9 D8 D7 D6                                                     |
| Cols            | C12 C11 C10 C9 C8 C7 C6 C5 C4 C3 C2 C1 C0 C15 B15 B13                   |
| RGB             | shared-matrix, CT16B1 HW PWM on the columns, 18 R/G/B sink pins          |
| Win/Mac switch  | A4 (grounded = Mac); selects layer 0 (Windows) or 2 (Mac)               |
| Indicators      | RGB LEDs on spare matrix positions: Caps (5,5), Scroll (5,7), Battery (5,8). Caps/Scroll green when on; battery green = charged, red = charging, blinking red = low (charger status on B11 = USB power, A5 = charge full) |
| Deep sleep      | On 2.4 GHz/Bluetooth with no USB power, after 10 min idle (`KN85_SLEEP_TIMEOUT_MS`): LEDs off, MCU stopped. Wakes on any key, the mode or Win/Mac switch, or plugging in USB (the waking key is not sent) |
| Stock USB IDs   | 05AC:024F (Apple-spoof) / 0C45:8006, 2.4 GHz dongle 0C45:FEFE           |

## Fn layer

| Keys       | Function                                   |
|------------|--------------------------------------------|
| Fn+Esc     | Bootloader (`QK_BOOT`)                     |
| Fn+F11/F12 | Volume up / down                           |
| Fn+Pause   | Scroll Lock                                |

## Wireless

The 2.4 GHz / Bluetooth radio is a CH582F on SN32 UART2 (A1 TX, A0 RX, 115200 8N1).
`kn85_wireless.c` implements the stock firmware's UART protocol as a QMK `custom` Bluetooth
driver. The protocol was reverse-engineered from the stock firmware and verified on hardware
(2.4 GHz and Bluetooth typing, pairing and indicators work).

| Control              | Function                                                         |
|----------------------|------------------------------------------------------------------|
| Mode switch (A7/A6)  | Bluetooth / wired / 2.4 GHz; QMK output follows the switch        |
| Fn+Q                 | 2.4 GHz: reconnect to the receiver (2.4 GHz position only)       |
| Fn+W / Fn+E / Fn+R   | Bluetooth: host slot 1 / 2 / 3 (Bluetooth position only, saved)  |

* Pairing records live in the CH582F, so hosts paired under the stock firmware keep working.
  Hold Fn+W/E/R (Bluetooth) or Fn+Q (2.4 GHz) for 3 s to start pairing (sends `A6 51`, as the stock firmware does).
* Over the air the keyboard sends 6KRO reports. The module's NKRO format is unknown.
* RGB turns off after 5 minutes without input in wireless mode (`KN85_WIRELESS_RGB_IDLE_MS`).
* On battery the MCU deep-sleeps after 10 minutes without input (`KN85_SLEEP_TIMEOUT_MS`); any key,
  the mode or Win/Mac switch, or plugging in USB wakes it (the waking key is not sent).

Make example for this keyboard (after setting up your build environment):

    make kisnt/kn85:default

Flashing example for this keyboard:

    make kisnt/kn85:default:flash

See the [build environment setup](https://docs.qmk.fm/#/getting_started_build_tools) and the [make instructions](https://docs.qmk.fm/#/getting_started_make_guide) for more information. Brand new to QMK? Start with our [Complete Newbs Guide](https://docs.qmk.fm/#/newbs).

## Bootloader

The SN32F248B has a ROM bootloader that cannot be erased (`0c45:7040`).

* **Keycode**: `Fn + Esc` (`QK_BOOT`) once QMK is installed.
* **Bootmagic**: hold `Esc` while plugging the cable in.
* **Physical**: open the case and short the `BOOT` pad of the MCU to GND while plugging in.

Flash with [SonixFlasherC](https://github.com/SonixQMK/SonixFlasherC):

    sonixflasher -v 0c45/7040 -f kisnt_kn85_default.bin

## Restoring the stock firmware

Going back to the stock firmware works (tested). The stock v1.09 image is not distributed here; it is
embedded in the vendor's flashing tool, which ships in the "Kisnt KN85 Retro Beige Driver 1.0.3.0"
installer. The installer can be downloaded from Kisnt's download page,
<https://www.kisnt.cn/downloads_driver.html> (the **KN85 Driver** file).

1. Unpack the installer with [innoextract](https://constexpr.org/innoextract/). The flashing tool is
   `app/firmware/JX25176_…_HFD64KC200_V1.09_20251030_0x4C4A.exe`.
2. The firmware is that tool's 64 KiB Windows resource `RCDATA/4000`, for example:

       7z x -tPE JX25176_*.exe .rsrc/0/RCDATA/4000

3. Check the image before flashing: SHA-256
   `e5868d076e8b8c1f7e4d672d5a7b48c1a500e30748350907a3225c6b7cb41f86`, Sonix checksum `0x4C4A`
   (the tool's file name ends with it). An earlier attempt used an image that an extraction tool had
   silently corrupted (an x86 "call optimisation" filter rewrote 18 bytes): it flashed and verified,
   but the keyboard then failed to work over USB.
4. Put the keyboard in the bootloader (**Fn + Esc**) and flash it:

       sonixflasher -v 0c45/7040 -f kn85_stock_v1.09.bin

To go from stock back to QMK, no bootloader key is needed: the stock firmware switches to its
flashing mode on request:

    sonixflasher -v 05ac/024f -r hfd -f kisnt_kn85_default.bin
