<div align="center">

<img src="imgs/24795.GIF" alt="Wio Terminal Retro Camera" width="282" />

# Wio Terminal Retro Camera

**Shoot. Review. Save. A pocket camera on Wio Terminal.**

Live view on the Wio, capture on the XIAO ESP32-S3 Sense, photos on the SD card, and a page on the phone.
Two boards, two wires; image data goes over Wi-Fi.

[English](README.md) · [简体中文](README.zh_CN.md)

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Arduino](https://img.shields.io/badge/Arduino-Wio%20%2B%20XIAO-00979D)](https://www.arduino.cc/)
[![CodeCraft AI Hardware](https://img.shields.io/badge/CodeCraft-AI%20Hardware-111111)](https://github.com/Seeed-Solution/codecraft-ai-hardware)

**If this camera helps you, star this repository.**

</div>

---

## Table of contents

- [Versions](#versions)
- [Firmware features](#firmware-features-v1)
- [Preview](#preview)
- [Enclosure](#enclosure)
- [Controls](#controls)
- [Wiring](#wiring-wio-terminal-powers-the-s3)
- [Send a photo to a phone](#send-a-photo-to-a-phone)
- [Protocol](#protocol)
- [Development setup](#development-setup)
- [Build and flash](#build-and-flash)
- [Use](#use)
- [Troubleshooting](#troubleshooting)
- [Built with](#built-with)
- [License and contributing](#license-and-contributing)

## Versions

Each version stands on its own. Firmware, wiring, enclosure, and docs belong to that version only. Build and flash the version you are using. Both versions live in this repository.

| Version | Status | Hardware | Features |
| --- | --- | --- | --- |
| v1 | Available | Wio Terminal + XIAO ESP32-S3 Sense, enclosure `3d_files/相机v1.0.step` | Live view, capture, SD album, send to phone |
| v2 | In development | Expansion board | Expansion board, thermal print |

v2 is part of this project. It is still in development. Keep v1 and v2 firmware, wiring, and enclosure separate. Firmware, schematics, and enclosure for the expansion board and thermal printer are open for contribution.

## Firmware features (v1)

| Feature | Description |
| --- | --- |
| Live view | Wio joins the S3 access point and pulls a 160×120 preview over UDP, about 10 fps. A lost packet drops only that frame |
| Capture | `A` takes a 320×240 JPEG and opens the confirm screen |
| Save / cancel | `B` writes the SD card, `A` discards and returns to preview. A failed save can be retried |
| Album | `C` opens it. Stick up/left: previous. Down/right: next. Press: delete (confirmation required) |
| Send to phone | In the album, `B` relays the current photo through the S3 to a web page. Save it with a long-press after joining the access point |
| Retro UI | Leather body, metal top plate, cream viewfinder. Warm grade on screen only; files on the SD card stay untouched |
| Button sounds | Click, shutter, save, failure, delete, and back each have a buzzer cue |
| Camera power | Enables the header 5V rail at boot and feeds the S3 through a diode |
| Reconnect | After repeated preview timeouts, rejoins the access point and the capture connection |

## Preview

| Left | Right |
| --- | --- |
| ![Left](imgs/左侧.png) | ![Right](imgs/右侧.png) |

## Enclosure

STEP model: [3d_files/相机v1.0.step](3d_files/相机v1.0.step)

## Controls

| Screen | Action |
| --- | --- |
| Preview | Joins the S3 access point and shows live view (about 10 fps) |
| Preview | `A` capture, `C` album |
| Confirm | `B` save to the SD card, `A` cancel and resume preview (a failed save can be retried) |
| Album | Stick left/up = previous, right/down = next, press = delete (confirmation required), `B` = send the current photo to the phone page, `C` back |

Every button has a buzzer cue. The UI is a retro camera (metal plate, leather body, cream viewfinder) with a warm grade on the displayed image only.

Photos are `IMG_0000.jpg`, `IMG_0001.jpg`, … in the SD card root (320×240).

## Wiring (Wio Terminal powers the S3)

The Wio Terminal 40-pin header matches the Raspberry Pi pinout. On the even row next to pin 1: `2: 5V`, `4: 5V`, `6: GND`.

| Wio Terminal header | Connection | XIAO ESP32-S3 Sense |
| --- | --- | --- |
| Pin 2 (5V) | Schottky diode in series (1N5819 / SS14). Anode on pin 2, cathode on the S3 | 5V |
| Pin 6 (GND) | Direct | GND |

The S3 5V pad is USB VBUS. External 5V through the diode is optional. Without the diode, do not plug the S3 into a computer at the same time: the Wio 5V rail would back-feed the computer USB port through the S3.

Only these two wires are required between the boards. Image data goes over Wi-Fi.

Notes:

- Firmware drives `OUTPUT_CTR_5V` high at boot. Without that, the header has no 5V.
- Capture plus Wi-Fi peaks around 300mA. Power the Wio Terminal from USB. Battery-only runtime is short.
- **Unplug the 5V wire before flashing the S3**, so USB and the Wio do not power the S3 at the same time.

## Send a photo to a phone

1. Join the S3 access point `test123` (password `12345678`). The S3 accepts the Wio plus one phone.
2. The phone should open a page on its own (iPhone pops up; Android needs the “Sign in to network” notification). Or open `http://192.168.4.1`.
3. In the Wio album, select a photo and press `B`. The S3 relays it and the page updates. Long-press to save.

Notes:

- The page keeps only the latest photo. Powering off the S3 clears it. The original stays on the Wio SD card.
- The iPhone captive popup cannot save images. Tap Cancel at the top, choose “Use Without Internet”, then open `http://192.168.4.1` in Safari and long-press the image to add it to Photos.
- The access point has no internet. If iPhone or Android warns about that, stay connected.

Wio → S3 (TCP 8080): `'U'` + `[4-byte little-endian length][JPEG]`. The S3 replies `'K'` on success.

## Layout

```
.
├── README.md
├── README.zh_CN.md
├── AGENT.md
├── LICENSE
├── CONTRIBUTING.md
├── CONTRIBUTING.zh_CN.md
├── imgs/                         # preview
│   ├── 24795.GIF
│   ├── 左侧.png
│   └── 右侧.png
├── 3d_files/
│   └── 相机v1.0.step             # enclosure
├── wio terminal/
│   └── sketch-v0001.ino          # Wio Terminal firmware
└── xiao esp32s3 sense/
    └── sketch-v0001.ino          # XIAO ESP32-S3 Sense firmware
```

## Protocol

The S3 access point is `test123` (password `12345678`, channel 13, IP `192.168.4.1`).

- **Preview (UDP 8081)**: Wio sends `['F'][seq]`. The S3 returns datagrams `[seq][idx][total][JPEG chunk ≤1200B]`. Frame is 160×120 with adaptive quality, about 2KB each. A loss drops one frame. The Wio retries after 300ms.
- **Capture (TCP 8080, persistent)**: Wio sends `'P'`. The S3 briefly switches to 320×240 high quality and returns `[4-byte little-endian length][JPEG]`. Length 0 means failure.

The Wio Terminal talks to its Wi-Fi chip over UART (about 60KB/s), so that link is the bottleneck. Preview frames must stay small and stable in size. Wi-Fi power save on the Wio must stay off, or the access point buffers data and the picture stalls for seconds at a time.

## Development setup

- [arduino-cli](https://arduino.github.io/arduino-cli/)
- Cores: `Seeeduino:samd` (Wio Terminal), `esp32:esp32` (XIAO ESP32S3)

```bash
arduino-cli core update-index
arduino-cli core install Seeeduino:samd
arduino-cli core install esp32:esp32
```

Wio Terminal libraries:

```bash
arduino-cli lib install "Seeed Arduino rpcWiFi" "Seeed Arduino rpcUnified" \
  "Seeed Arduino FS" "Seeed Arduino mbedtls" "TJpg_Decoder"
```

`TJpg_Decoder` needs two config edits (library path is usually `~/Documents/Arduino/libraries/TJpg_Decoder/src`):

```bash
cd ~/Documents/Arduino/libraries/TJpg_Decoder/src
# 1. Drop the Arduino SD dependency (it clashes with the Seeed SD library)
sed -i '' 's/^#define TJPGD_LOAD_SD_LIBRARY/\/\/#define TJPGD_LOAD_SD_LIBRARY/' User_Config.h
# 2. Enable fast decode
sed -i '' 's/^#define JD_FASTDECODE\t1/#define JD_FASTDECODE\t2/; s/^#define JD_TBLCLIP\t\t0/#define JD_TBLCLIP\t\t1/' tjpgdcnf.h
```

On Linux, drop the `''` after `sed -i`.

## Build and flash

arduino-cli requires the sketch folder name to match the `.ino` file, so copy into a temp directory first. Use `arduino-cli board list` for the serial port.

**Wio Terminal**

```bash
mkdir -p /tmp/wio/sketch-v0001
cp "wio terminal/sketch-v0001.ino" /tmp/wio/sketch-v0001/
arduino-cli compile -b Seeeduino:samd:seeed_wio_terminal \
  -p /dev/cu.usbmodemXXXX -u /tmp/wio/sketch-v0001
```

**XIAO ESP32-S3 Sense** (unplug the Wio 5V wire first)

```bash
mkdir -p /tmp/s3/sketch-v0001
cp "xiao esp32s3 sense/sketch-v0001.ino" /tmp/s3/sketch-v0001/
arduino-cli compile -b esp32:esp32:XIAO_ESP32S3:PSRAM=opi \
  -p /dev/cu.usbmodemYYYY -u /tmp/s3/sketch-v0001
```

The S3 build must use `PSRAM=opi` (OPI PSRAM), or the camera buffer allocation fails.

## Use

1. Wire the boards, power the Wio Terminal over USB, and insert a FAT32 SD card.
2. Wait for the S3 access point (about 2 seconds). The Wio Terminal connects and enters preview.
3. `A` capture → `B` save / `A` cancel; `C` opens the album.

## Troubleshooting

- **Black preview with `Connecting camera`**: the S3 has no power or the access point is down. Check the wiring. The Wio retries on its own.
- **Save failed**: the SD card is missing or not FAT32.
- **Image orientation is wrong**: firmware already sets a vertical flip (`applyFlip()`). If the module is mounted differently, change `set_vflip` / `set_hmirror` in the S3 firmware.
- **Stutter**: 2.4GHz channel congestion. Change `AP_CHANNEL` in the S3 firmware.

## Built with

- [CodeCraft AI Hardware](https://github.com/Seeed-Solution/codecraft-ai-hardware) provides the framework and tools for vibe-coding hardware.
- [CodeCraft Hub](https://codecraft.seeed.cc/hub/guide) is a maker community. Share a project with one sentence.

## License and contributing

[MIT](LICENSE) © [Seeed-Solution](https://github.com/Seeed-Solution). See [CONTRIBUTING.md](CONTRIBUTING.md).

More developers are welcome. v1 firmware, the v2 expansion board and thermal print, enclosures, and docs can each be contributed on their own. Open an issue or a pull request for the version you are working on.
