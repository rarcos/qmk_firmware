# Kisnt KN85

85-key wired / 2.4 GHz / Bluetooth keyboard by Kisnt (Shenzhen Youwei Technology).

* Keyboard Maintainer: community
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

## Stock firmware

There is currently **no way back to the stock firmware**. The stock v1.09 image extracted from the
vendor updater flashes and verifies, and wireless then works, but the keyboard fails to enumerate
over USB. The vendor updater expects a different image checksum (`0x4C4A`), so the extracted image
is probably not exactly what it writes.
