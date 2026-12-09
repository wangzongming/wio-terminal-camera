<div align="center">

<img src="imgs/24795-crop.gif" alt="Wio Terminal CCD" width="282" />

# Wio Terminal CCD

**取景、确认、保存。一台装在 Wio Terminal 上的口袋相机。**

Wio 负责取景和相册，XIAO ESP32-S3 Sense 负责拍摄，照片进 SD 卡，也可发到手机网页。
两块板子、两根线，图像走 Wi-Fi。

[English](README.md) · [简体中文](README.zh_CN.md)

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
[![Arduino](https://img.shields.io/badge/Arduino-Wio%20%2B%20XIAO-00979D)](https://www.arduino.cc/)
[![CodeCraft AI Hardware](https://img.shields.io/badge/CodeCraft-AI%20Hardware-111111)](https://github.com/Seeed-Solution/codecraft-ai-hardware)

**如果这台相机对你有用，请给本项目点 Star。**

</div>

---

## 目录

- [版本](#版本)
- [固件功能](#固件功能v1)
- [效果预览](#效果预览)
- [结构](#结构)
- [操作](#操作)
- [接线](#接线wio-terminal-供电给-s3)
- [发送照片到手机](#发送照片到手机)
- [通信协议](#通信协议)
- [开发环境](#开发环境)
- [编译与烧录](#编译与烧录)
- [使用步骤](#使用步骤)
- [常见问题](#常见问题)
- [基于以下平台开发](#基于以下平台开发)
- [贡献](#贡献)
- [许可](#许可)

## 版本

每个版本各自独立。固件、接线、外壳和文档只对应该版本。按你正在用的版本编译和烧录。

| 版本 | 状态 | 硬件 | 功能 |
| --- | --- | --- | --- |
| v1 | 已可用 | Wio Terminal + XIAO ESP32-S3 Sense，外壳 `3d_files/相机v1.0.step` | 取景、拍照、SD 相册、发到手机 |
| v2 | 开发中 | 扩展板 | 扩展板、热敏打印 |

v2 仍在开发中。

## 固件功能（v1）

| 功能 | 说明 |
| --- | --- |
| 实时取景 | Wio 自动连接 S3 热点，UDP 拉取 160×120 预览，约 10 帧/秒；丢包只丢当前帧 |
| 拍照 | `A` 抓拍 320×240 JPEG，进入确认 |
| 保存 / 取消 | `B` 写入 SD 卡，`A` 放弃并回到预览；保存失败会提示，可重试 |
| 相册 | `C` 进入；摇杆上/左上一张，下/右下一张；按下删除（需确认） |
| 发到手机 | 相册中按 `B`，照片经 S3 转到网页，手机连接热点后可长按保存 |
| 复古界面 | 皮革机身、金属盖板、奶油取景框；屏幕暖色调色，不改 SD 卡里的原图 |
| 按键音 | 点击、快门、保存成功、失败、删除、返回均有蜂鸣器反馈 |
| 给相机供电 | 启动时打开排针 5V，经二极管供给 S3 |
| 断线恢复 | 预览持续超时后自动重连热点和拍照连接 |

## 效果预览

| preview_1 | preview_2 |
| --- | --- |
| ![preview_1](imgs/preview_1.jpg) | ![preview_2](imgs/preview_2.jpg) |

## 结构

外壳模型：[3d_files/相机v1.0.step](3d_files/相机v1.0.step)

## 操作

| 场景 | 操作 |
| --- | --- |
| 预览 | 自动连接 S3 热点，实时取景（约 10 帧/秒） |
| 预览 | `A` 拍照，`C` 打开相册 |
| 拍照确认 | `B` 保存到 SD 卡，`A` 取消并继续预览（保存失败会提示，可重试） |
| 相册 | 摇杆 左/上 = 上一张，右/下 = 下一张，按下 = 删除（需确认），`B` = 将当前照片发送到手机网页，`C` 返回 |

所有按键都有蜂鸣器音效。界面为复古相机风格（金属盖板、皮革机身、奶油色取景框），并对显示画面做了暖色调色（不影响保存的照片）。

照片保存为 SD 卡根目录下的 `IMG_0000.jpg`、`IMG_0001.jpg`……（320×240）。

## 接线（Wio Terminal 供电给 S3）

![接线](imgs/pin.png)

Wio Terminal 40Pin 排针与树莓派排针定义一致，靠近 1 号脚一侧的偶数列依次为 `2: 5V`、`4: 5V`、`6: GND`。

| Wio Terminal 排针 | 连接方式 | XIAO ESP32-S3 Sense |
| --- | --- | --- |
| Pin 2（5V） | 串联肖特基二极管（如 1N5819 / SS14），阳极接 Pin 2，阴极接 S3 | 5V |
| Pin 6（GND） | 直连 | GND |

S3 的 5V 焊盘即 USB 的 VBUS，外部 5V 经二极管输入为可选项。不接时，注意不要把 S3 同时插到电脑上，否则 Wio 的 5V 会经 S3 倒灌到电脑 USB 口。

两块板子之间只需要这两根线，数据走 WiFi。

注意：

- Wio Terminal 固件启动时会打开 5V 输出（`OUTPUT_CTR_5V`），不打开则排针无 5V。
- S3 拍照 + WiFi 峰值电流约 300mA，建议 Wio Terminal 用 USB 供电；仅用电池时续航较短。
- **给 S3 烧录固件时，先拔掉 5V 供电线**，避免 USB 与 Wio 同时向 S3 供电。

## 发送照片到手机

1. 手机连接 S3 热点 `test123`（密码 `12345678`），S3 最多同时连接 Wio 和 1 部手机。
2. 连接后手机会自动弹出页面（iPhone 自动弹出；安卓需点击“登录到网络”通知），也可手动打开 `http://192.168.4.1`。
3. 在 Wio 相册中选中照片，按 `B` 发送。照片经 S3 转发，网页自动显示，可长按保存。

注意：

- 网页只显示最近发送的一张照片。S3 断电后照片丢失，原照片仍保存在 Wio 的 SD 卡中。
- iPhone 自动弹出的是迷你浏览器，无法保存图片。需点左上角“取消”→“不使用互联网连接”，再用 Safari 打开 `http://192.168.4.1`，长按照片选“添加到照片”。
- 热点没有互联网，iPhone 或安卓提示“无互联网连接”时选择保持连接。

Wio → S3 协议（TCP 8080）：发送 `'U'` + `[4B 小端长度][JPEG]`，S3 回复 `'K'` 表示成功。

## 目录结构

```
.
├── README.md
├── README.zh_CN.md
├── AGENT.md
├── LICENSE
├── CONTRIBUTING.md
├── CONTRIBUTING.zh_CN.md
├── imgs/                         # 效果预览
│   ├── 24795-crop.gif
│   ├── preview_1.jpg
│   ├── preview_2.jpg
│   └── pin.png                   # 接线图
├── 3d_files/
│   └── 相机v1.0.step             # 外壳结构
├── wio terminal/
│   └── sketch-v0001.ino          # Wio Terminal 固件
└── xiao esp32s3 sense/
    └── sketch-v0001.ino          # XIAO ESP32-S3 Sense 固件
```

## 通信协议

S3 开启热点 `test123`（密码 `12345678`，信道 13，IP `192.168.4.1`）。

- **预览（UDP 8081）**：Wio 发 `['F'][seq]`，S3 回若干数据报 `[seq][idx][total][JPEG 分片≤1200B]`。画面 160×120，画质自适应，每帧约 2KB；丢包只丢一帧，Wio 300ms 超时重发。
- **拍照（TCP 8080，常驻连接）**：Wio 发 `'P'`，S3 临时切到 320×240 高画质抓拍，回 `[4B 小端长度][JPEG]`，长度 0 表示失败。

设计要点：Wio Terminal 与其 WiFi 芯片之间只有 UART（约 60KB/s），带宽是瓶颈，所以预览帧必须小且大小稳定；Wio 端必须关闭 WiFi 省电，否则热点会缓存数据，导致周期性数秒无画面。

## 开发环境

- [arduino-cli](https://arduino.github.io/arduino-cli/)
- 开发板包：`Seeeduino:samd`（Wio Terminal）、`esp32:esp32`（XIAO ESP32S3）

```bash
arduino-cli core update-index
arduino-cli core install Seeeduino:samd
arduino-cli core install esp32:esp32
```

Wio Terminal 依赖库：

```bash
arduino-cli lib install "Seeed Arduino rpcWiFi" "Seeed Arduino rpcUnified" \
  "Seeed Arduino FS" "Seeed Arduino mbedtls" "TJpg_Decoder"
```

`TJpg_Decoder` 需要修改两处配置（库目录一般在 `~/Documents/Arduino/libraries/TJpg_Decoder/src`）：

```bash
cd ~/Documents/Arduino/libraries/TJpg_Decoder/src
# 1. 关闭 Arduino SD 库依赖（与 Seeed SD 库冲突）
sed -i '' 's/^#define TJPGD_LOAD_SD_LIBRARY/\/\/#define TJPGD_LOAD_SD_LIBRARY/' User_Config.h
# 2. 开启快速解码
sed -i '' 's/^#define JD_FASTDECODE\t1/#define JD_FASTDECODE\t2/; s/^#define JD_TBLCLIP\t\t0/#define JD_TBLCLIP\t\t1/' tjpgdcnf.h
```

（Linux 下 `sed -i` 去掉后面的 `''`。）

## 编译与烧录

arduino-cli 要求草图文件夹名与 `.ino` 文件名一致，所以先复制到临时目录再编译。先用 `arduino-cli board list` 查看串口号。

**Wio Terminal**

```bash
mkdir -p /tmp/wio/sketch-v0001
cp "wio terminal/sketch-v0001.ino" /tmp/wio/sketch-v0001/
arduino-cli compile -b Seeeduino:samd:seeed_wio_terminal \
  -p /dev/cu.usbmodemXXXX -u /tmp/wio/sketch-v0001
```

**XIAO ESP32-S3 Sense**（先拔掉 Wio 的 5V 供电线）

```bash
mkdir -p /tmp/s3/sketch-v0001
cp "xiao esp32s3 sense/sketch-v0001.ino" /tmp/s3/sketch-v0001/
arduino-cli compile -b esp32:esp32:XIAO_ESP32S3:PSRAM=opi \
  -p /dev/cu.usbmodemYYYY -u /tmp/s3/sketch-v0001
```

S3 必须使用 `PSRAM=opi`（OPI PSRAM），否则摄像头缓冲区分配失败。

## 使用步骤

1. 按接线图连接两块板子，Wio Terminal 插 USB 供电并插入 SD 卡（FAT32）。
2. 等 S3 启动热点（约 2 秒），Wio Terminal 自动连接并进入预览。
3. `A` 拍照 → `B` 保存 / `A` 取消；`C` 进入相册。

## 常见问题

- **预览黑屏并显示 `Connecting camera`**：S3 未供电或热点未启动，检查接线；Wio 会自动重试。
- **保存失败**：检查 SD 卡是否插好、是否为 FAT32。
- **S3 画面方向不对**：固件已设置上下翻转（`applyFlip()`），如安装方向变化可修改 S3 固件中的 `set_vflip` / `set_hmirror`。
- **卡顿**：确认现场 2.4GHz 信道干扰，可修改 S3 固件中的 `AP_CHANNEL`。


## 基于以下平台开发

- [CodeCraft AI Hardware](https://github.com/Seeed-Solution/codecraft-ai-hardware) 提供了 Vibe Coding 硬件开发的基础框架和工具。
- [CodeCraft Hub](https://codecraft.seeed.cc/hub/guide) 创客社区，可一句话分享自己的作品到社区。


## 贡献

欢迎更多开发者一起做。v1 固件、v2 扩展板和热敏打印、外壳、文档都可以单独贡献。按你在做的版本开 Issue 或 Pull Request。贡献方式见 [CONTRIBUTING.zh_CN.md](CONTRIBUTING.zh_CN.md)。

## 许可

[MIT](LICENSE) © [Seeed-Solution](https://github.com/Seeed-Solution)
