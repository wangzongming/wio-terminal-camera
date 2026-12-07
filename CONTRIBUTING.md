English · [简体中文](CONTRIBUTING.zh_CN.md)

# Contributing

More developers are welcome. Each version is independent. Both versions belong to this repository. Contribute to the version you are working on. v2 covers the expansion board and thermal print and is still in development; keep that work separate from v1.

## Where to change

| Path | Contents |
| --- | --- |
| `wio terminal/sketch-v0001.ino` | UI, buttons, album, SD, link to the S3 |
| `xiao esp32s3 sense/sketch-v0001.ino` | Camera, access point, preview/capture, phone page |
| `3d_files/相机v1.0.step` | Enclosure. Update `imgs/` when the model changes |

Change the protocol on both sides together (ports, commands `F` / `P` / `U`, chunk size).

## Before you open a pull request

Build with [Build and flash](README.md#build-and-flash) in the README. Do not commit `*.bin`, `compile-result-*.json`, `flash-*.html`, `serial-debug-*.html`, or `.DS_Store`.

See [Built with](README.md#built-with).

## How to submit

1. Fork, then branch from the default branch.
2. Say which version and which side changed, and how you checked it.
3. Open a pull request. Firmware, hardware notes, enclosures, and docs are all in scope.
