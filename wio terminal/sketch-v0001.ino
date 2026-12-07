/*
 * Wio Terminal —— 相机预览终端 + 相册
 *
 * 预览:  A 拍照 (冻结下一帧)      C 打开相册
 * 确认:  B 保存到 SD 卡          A 取消并继续预览 (保存失败仅提示, 可重试)
 * 相册:  摇杆 左/上=上一张, 右/下=下一张, 按下=删除(需确认), C 返回
 *
 * 协议:
 *   预览 UDP 192.168.4.1:8081: 发 ['F'][seq] -> 收若干 [seq][idx][total][JPEG 分片]
 *        丢包只丢一帧, 300ms 超时即重发, 不会有 TCP 重传造成的 1s+ 卡顿
 *   拍照 TCP 192.168.4.1:8080 常驻: 发 'P' -> 收 [4B 小端长度][高画质 JPEG]
 * 流水线: 收到一帧后立即请求下一帧, 再解码显示当前帧, 网络与解码并行。
 */

#include <rpcWiFi.h>
#include "lwip/sockets.h"
#include <Seeed_FS.h>
#include "SD/Seeed_SD.h"
#include "TFT_eSPI.h"
#include <TJpg_Decoder.h>
#include <strings.h>

// ---------------- 连接参数 ----------------
const char    *WIFI_SSID   = "test123";
const char    *WIFI_PASS   = "12345678";
const char    *SERVER_IP   = "192.168.4.1";
const uint16_t SERVER_PORT = 8080;          // TCP 拍照
const uint16_t UDP_PORT    = 8081;          // UDP 预览
const uint32_t CHUNK       = 1200;          // 与服务端分片大小一致
const uint32_t PREVIEW_TIMEOUT_MS = 300;    // 单帧等待超时, 超时重发请求

const uint32_t FRAME_MAX       = 40 * 1024;  // 与服务端 MAX_FRAME 一致
const uint32_t RECV_TIMEOUT_MS = 3000;       // 单次接收无进展超时

// ---------------- 主题色 (RGB565) ----------------
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
const uint16_t C_BG        = RGB565(34, 29, 26);     // 皮革机身
const uint16_t C_LEATHER   = RGB565(41, 35, 31);     // 皮革纹理线
const uint16_t C_BAR       = RGB565(54, 47, 42);
const uint16_t C_BORDER    = RGB565(104, 92, 76);
const uint16_t C_TEXT      = RGB565(242, 232, 208);  // 奶油白
const uint16_t C_DIM       = RGB565(160, 148, 126);
const uint16_t C_ACCENT    = RGB565(236, 150, 44);   // 复古橙
const uint16_t C_BTN       = RGB565(70, 61, 53);
const uint16_t C_BTN_HI    = RGB565(120, 104, 86);
const uint16_t C_DANGER    = RGB565(196, 52, 42);
const uint16_t C_DANGER_HI = RGB565(228, 98, 84);
const uint16_t C_PLATE_HI  = RGB565(224, 222, 214);  // 金属顶盖
const uint16_t C_PLATE_LO  = RGB565(148, 146, 138);
const uint16_t C_INK       = RGB565(44, 38, 34);     // 金属面上的深色文字
const uint16_t C_INK_DIM   = RGB565(100, 92, 80);
const uint16_t C_CREAM     = RGB565(240, 230, 205);  // 取景框/相纸边

// ---------------- 版式常量 ----------------
const int SCR_W = 320, SCR_H = 240;
const int CHIP  = 18;                         // 按键提示小方块

// 预览/确认状态: 标题栏 / 取景框(240x180) / 底部提示条
const int PLATE_H = 22;                       // 顶部金属盖板高度
const int CAM_X = 40, CAM_Y = 28, CAM_W = 240, CAM_H = 180;
const int PILL_X = 40, PILL_Y = 215, PILL_W = 240, PILL_H = 22;

// 相册版式: 标题栏 / 照片(11/16 缩放 = 220x165) / 底部按钮
const int TITLE_H = 28;
const int PH_W = 220, PH_H = 165;             // 相册照片框 (320x240 的 11/16)
const int PH_X = (SCR_W - PH_W) / 2, PH_Y = 34;
const int BTN_Y = 207, BTN_H = 26, BTN_W = 94, BTN_GAP = 7, BTN_X0 = 12;

TFT_eSPI tft;
WiFiClient client;

static uint8_t frameBuf[FRAME_MAX];           // 当前帧 JPEG (拍照/相册读取共用)
uint32_t frameLen = 0;

enum State { PREVIEW, REVIEW };
State state = PREVIEW;

bool pending    = false;                      // 已发出但未接收的帧请求
bool captureReq = false;                      // 已请求拍照, 下一帧作为照片
bool albumReq   = false;                      // 已请求相册, 下一帧丢弃后进入

bool sdOk = false;
int  photoIndex = 0;

// 相册文件序号列表 (升序)
const int ALBUM_MAX = 1000;
uint16_t albumIdx[ALBUM_MAX];
int albumCount = 0;

// 按键中断标志
volatile bool flagA = false, flagB = false, flagC = false;
volatile uint32_t lastA = 0, lastB = 0, lastC = 0;
void isrA() { uint32_t t = millis(); if (t - lastA > 200) { flagA = true; lastA = t; } }
void isrB() { uint32_t t = millis(); if (t - lastB > 200) { flagB = true; lastB = t; } }
void isrC() { uint32_t t = millis(); if (t - lastC > 200) { flagC = true; lastC = t; } }


// ============================================================
// 音效 (蜂鸣器)
// ============================================================

void beep(int freq, int ms) {
  tone(WIO_BUZZER, freq);
  delay(ms);
  noTone(WIO_BUZZER);
}
void soundClick()   { beep(2400, 12); }                          // 按键/导航
void soundShutter() { beep(2000, 18); delay(15); beep(1000, 35); } // 快门
void soundOk()      { beep(1568, 60); beep(2349, 100); }           // 保存成功
void soundFail()    { beep(330, 180); delay(40); beep(260, 220); } // 失败
void soundDelete()  { beep(1200, 50); beep(700, 90); }             // 删除完成
void soundBack()    { beep(1500, 12); delay(10); beep(1100, 14); } // 返回/取消

// ============================================================
// JPEG 输出回调
// ============================================================

// 缩放输出参数: 目标框位置/大小, 缩放比 N/D (相对 JPEG 解码后的尺寸)
// 复古调色: 暖色 + 褪色黑位, 掩盖低画质 (仅影响显示, 不改保存的照片)
uint16_t lutR[32], lutG[64], lutB[32];
void initGrade() {
  for (int i = 0; i < 32; i++) {
    int v = i * 255 / 31;
    int r = min(255, (int)(16 + v * 0.93f));
    int b = min(255, (int)(30 + v * 0.70f));
    lutR[i] = (uint16_t)((r >> 3) << 11);
    lutB[i] = (uint16_t)(b >> 3);
  }
  for (int i = 0; i < 64; i++) {
    int v = i * 255 / 63;
    int g = min(255, (int)(12 + v * 0.86f));
    lutG[i] = (uint16_t)((g >> 2) << 5);
  }
}
// 输入输出均为 TJpgDec 交换过字节序的 RGB565
static inline uint16_t grade(uint16_t p) {
  p = (p >> 8) | (p << 8);
  uint16_t o = lutR[p >> 11] | lutG[(p >> 5) & 63] | lutB[p & 31];
  return (o >> 8) | (o << 8);
}

int boxX = 0, boxY = 0, boxW = 0, boxH = 0, mapN = 1, mapD = 1;
bool scaledOutput(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bmp);

// 设置解码缩放: jpgScale 为 TJpgDec 的 1/2/4 解码比例
void setMap(int x, int y, int w, int h, int n, int d, int jpgScale) {
  boxX = x; boxY = y; boxW = w; boxH = h; mapN = n; mapD = d;
  TJpgDec.setJpgScale(jpgScale);
  TJpgDec.setCallback(scaledOutput);
}

// 最近邻缩放到目标框: 输出像素 o 取源像素 o*D/N, 按块独立计算
bool scaledOutput(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bmp) {
  int ox0 = (x * mapN + mapD - 1) / mapD;
  int ox1 = ((x + w) * mapN + mapD - 1) / mapD;
  int oy0 = (y * mapN + mapD - 1) / mapD;
  int oy1 = ((y + h) * mapN + mapD - 1) / mapD;
  if (ox1 > boxW) ox1 = boxW;
  if (oy1 > boxH) oy1 = boxH;
  int ow = ox1 - ox0, oh = oy1 - oy0;
  if (ow <= 0 || oh <= 0) return true;
  static uint16_t out[16 * 16];
  for (int j = 0; j < oh; j++) {
    int sy = (oy0 + j) * mapD / mapN - y;
    for (int i = 0; i < ow; i++) {
      int sx = (ox0 + i) * mapD / mapN - x;
      out[j * ow + i] = grade(bmp[sy * w + sx]);
    }
  }
  tft.pushImage(boxX + ox0, boxY + oy0, ow, oh, out);
  return true;
}

// ============================================================
// 绘制基础件
// ============================================================

// 文字: 指定字体/对齐/颜色
void txt(const char *s, int x, int y, uint8_t datum, uint16_t fg, const GFXfont *f) {
  tft.setFreeFont(f);
  tft.setTextColor(fg);
  tft.setTextDatum(datum);
  tft.drawString(s, x, y);
}

// 皮革纹理: 从 y0 起每 3 行一条细线
void drawLeather(int y0) {
  for (int y = y0; y < SCR_H; y += 3) tft.drawFastHLine(0, y, SCR_W, C_LEATHER);
}

// 金属顶盖: 竖向渐变 + 底边暗线
void drawPlate(int h) {
  for (int y = 0; y < h; y++) {
    int t = y * 255 / (h - 1);
    uint8_t r = 224 + (148 - 224) * t / 255;
    uint8_t g = 222 + (146 - 222) * t / 255;
    uint8_t b = 214 + (138 - 214) * t / 255;
    tft.drawFastHLine(0, y, SCR_W, RGB565(r, g, b));
  }
  tft.drawFastHLine(0, h - 1, SCR_W, C_INK_DIM);
}

// 模式拨盘
void drawDial(int cx, int cy) {
  tft.fillCircle(cx, cy, 14, C_PLATE_LO);
  tft.fillCircle(cx, cy, 12, C_PLATE_HI);
  for (int i = 0; i < 12; i++) {
    float a = i * 0.5236f;
    tft.drawLine(cx + 9 * sinf(a), cy - 9 * cosf(a), cx + 12 * sinf(a), cy - 12 * cosf(a), C_INK_DIM);
  }
  tft.fillCircle(cx, cy, 6, C_PLATE_LO);
  tft.fillCircle(cx, cy, 4, C_INK);
  tft.drawLine(cx, cy, cx + 6, cy - 6, C_ACCENT);
}

// 快门按钮
void drawShutterBtn(int cx, int cy) {
  tft.fillCircle(cx, cy, 14, C_PLATE_LO);
  tft.fillCircle(cx, cy, 12, C_DANGER);
  tft.fillCircle(cx - 4, cy - 4, 3, C_DANGER_HI);
}

// 按键提示小方块 (如 "A")
void drawChip(int x, int y, const char *key) {
  tft.fillRoundRect(x, y, CHIP, CHIP, 4, C_ACCENT);
  txt(key, x + CHIP / 2, y + CHIP / 2, MC_DATUM, C_INK, &FreeSansBold9pt7b);
}

// 底部提示条: [A 文字]  [B 文字]
void drawHints(const char *k1, const char *l1, const char *k2, const char *l2) {
  tft.fillRoundRect(PILL_X, PILL_Y, PILL_W, PILL_H, 4, C_BAR);
  tft.drawRoundRect(PILL_X, PILL_Y, PILL_W, PILL_H, 4, C_BORDER);
  tft.setFreeFont(&FreeSans9pt7b);
  int w1 = CHIP + 6 + tft.textWidth(l1);
  int w2 = CHIP + 6 + tft.textWidth(l2);
  int x = PILL_X + (PILL_W - (w1 + 24 + w2)) / 2;
  int cy = PILL_Y + PILL_H / 2;
  drawChip(x, cy - CHIP / 2, k1);
  txt(l1, x + CHIP + 6, cy, ML_DATUM, C_TEXT, &FreeSans9pt7b);
  x += w1 + 24;
  drawChip(x, cy - CHIP / 2, k2);
  txt(l2, x + CHIP + 6, cy, ML_DATUM, C_TEXT, &FreeSans9pt7b);
}

// 底部提示条: 居中单行消息
void drawPillMsg(const char *msg, uint16_t color) {
  tft.fillRoundRect(PILL_X, PILL_Y, PILL_W, PILL_H, 4, C_BAR);
  tft.drawRoundRect(PILL_X, PILL_Y, PILL_W, PILL_H, 4, color);
  txt(msg, PILL_X + PILL_W / 2, PILL_Y + PILL_H / 2, MC_DATUM, color, &FreeSansBold9pt7b);
}

// 全屏双行提示
void showMsg(const char *l1, const char *l2) {
  tft.fillScreen(C_BG);
  txt(l1, SCR_W / 2, 110, MC_DATUM, C_TEXT, &FreeSansBold9pt7b);
  if (l2) txt(l2, SCR_W / 2, 136, MC_DATUM, C_DIM, &FreeSans9pt7b);
}

// 复古相机机身: 金属顶盖(状态/品牌/张数) + 皮革 + 取景框 + 旋钮/快门/闪光窗
void drawCamChrome(const char *status, uint16_t lamp) {
  tft.fillScreen(C_BG);
  drawLeather(PLATE_H);
  drawPlate(PLATE_H);
  int cy = (PLATE_H - 1) / 2;
  tft.fillCircle(11, cy, 4, C_INK);
  tft.fillCircle(11, cy, 3, lamp);
  txt(status, 20, cy, ML_DATUM, C_INK, &FreeSansBold9pt7b);
  txt("Retro Cam", SCR_W / 2, cy, MC_DATUM, C_INK, &FreeSerifBold9pt7b);
  char no[16];
  snprintf(no, sizeof(no), "No.%04d", photoIndex);
  txt(no, SCR_W - 8, cy, MR_DATUM, C_INK_DIM, &FreeSans9pt7b);

  // 取景框: 奶油色边 + 内侧黑边
  tft.fillRoundRect(CAM_X - 5, CAM_Y - 5, CAM_W + 10, CAM_H + 10, 6, C_CREAM);
  tft.drawRect(CAM_X - 1, CAM_Y - 1, CAM_W + 2, CAM_H + 2, C_INK);

  // 左: 拨盘 + 扬声器格栅; 右: 快门 + 闪光窗
  drawDial(17, 60);
  for (int i = 0; i < 6; i++) tft.drawFastHLine(8, 112 + i * 5, 18, C_BORDER);
  drawShutterBtn(303, 60);
  tft.fillRoundRect(291, 108, 24, 18, 3, C_INK);
  tft.drawRoundRect(291, 108, 24, 18, 3, C_PLATE_LO);
  tft.drawLine(295, 120, 301, 112, C_BORDER);
}

// 预览帧: 160x120 解码后放大 1.5 倍填满取景框
void drawPreviewFrame() {
  setMap(CAM_X, CAM_Y, CAM_W, CAM_H, 3, 2, 1);
  TJpgDec.drawJpg(0, 0, frameBuf, frameLen);
}

// 照片: 1:1 解码后缩小到取景框 (3/4)
void drawPhotoFrame() {
  setMap(CAM_X, CAM_Y, CAM_W, CAM_H, 3, 4, 1);
  TJpgDec.drawJpg(0, 0, frameBuf, frameLen);
}

// 进入预览界面
void enterPreview() {
  state = PREVIEW;
  drawCamChrome("LIVE", C_DANGER);
  drawHints("A", "Capture", "C", "Album");
}

// 进入照片确认界面
void enterReview() {
  state = REVIEW;
  drawCamChrome("PHOTO", C_ACCENT);
  drawPhotoFrame();
  drawHints("A", "Retake", "B", "Save");
}

// ============================================================
// 网络
// ============================================================

int  udpSock = -1;
uint8_t reqSeq = 0;
int  udpFail = 0;                              // 连续超时次数

// 创建并连接 UDP 预览套接字
bool udpOpen() {
  if (udpSock >= 0) lwip_close(udpSock);
  udpSock = lwip_socket(AF_INET, SOCK_DGRAM, 0);
  if (udpSock < 0) return false;
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(UDP_PORT);
  IPAddress ip;
  ip.fromString(SERVER_IP);
  a.sin_addr.s_addr = (uint32_t)ip;
  if (lwip_connect(udpSock, (struct sockaddr *)&a, sizeof(a)) < 0) return false;
  return true;
}

// 发送一次预览请求
void sendPreviewReq() {
  uint8_t r[2] = {'F', ++reqSeq};
  lwip_send(udpSock, r, 2, 0);
}

// 接收一帧预览并重组到 frameBuf, 超时返回 false
// 不要求序号等于最新请求: 延迟到达的旧帧同样显示, 避免延迟 > 超时后永远丢弃的死循环
bool recvPreview() {
  static uint8_t pkt[CHUNK + 16];
  uint32_t t0 = millis();
  int curSeq = -1, total = 0, rcv = 0;
  uint8_t mask = 0;
  uint32_t lastLen = 0;
  while (millis() - t0 < PREVIEW_TIMEOUT_MS) {
    int n = lwip_recv(udpSock, pkt, sizeof(pkt), MSG_DONTWAIT);   // RPC 下阻塞接收不会超时, 必须非阻塞轮询
    if (n <= 3) continue;
    int idx = pkt[1], tot = pkt[2];
    if (tot == 0 || tot > 8 || idx >= tot || n - 3 > (int)CHUNK) continue;
    if (pkt[0] != curSeq || tot != total) {    // 新的一帧开始: 丢弃未完成的旧帧
      curSeq = pkt[0]; total = tot; mask = 0; rcv = 0;
    }
    if (mask & (1 << idx)) continue;           // 重复分片
    memcpy(frameBuf + idx * CHUNK, pkt + 3, n - 3);
    mask |= 1 << idx;
    rcv++;
    if (idx == tot - 1) lastLen = n - 3;
    if (rcv == total) {
      frameLen = (total - 1) * CHUNK + lastLen;
      return true;
    }
  }
  return false;
}

// 连接 WiFi 与服务器, 成功返回 true
bool connectAll() {
  client.stop();
  if (WiFi.status() != WL_CONNECTED) {
    showMsg("Connecting WiFi", WIFI_SSID);
    WiFi.disconnect();
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED) {
      if (millis() - t0 > 15000) return false;
      delay(200);
    }
  }
  rpc_wifi_disable_powersave();                // 关闭 WiFi 省电: 否则 AP 会缓存数据, 造成周期性数秒无画面
  rpc_wifi_set_power_mode(0, 0);
  showMsg("Connecting camera", SERVER_IP);
  if (!client.connect(SERVER_IP, SERVER_PORT)) {
    WiFi.disconnect();                         // 热点可能已重启: 下次重新关联
    return false;
  }
  client.setNoDelay(true);
  udpFail = 0;
  return udpOpen();
}

// 读取恰好 n 字节, 超时无进展返回 false
bool readN(uint8_t *buf, uint32_t n) {
  uint32_t got = 0, lastProgress = millis();
  while (got < n) {
    // 绕过 WiFiClient 的 1KB 接收缓冲, 单次 RPC 读取更大数据块
    int r = lwip_recv(client.fd(), buf + got, min((uint32_t)2048, n - got), MSG_DONTWAIT);
    if (r > 0) {
      got += r;
      lastProgress = millis();
    } else if (!client.connected() || millis() - lastProgress > RECV_TIMEOUT_MS) {
      return false;
    }
  }
  return true;
}

// 接收一帧到 frameBuf; 失败返回 false (需重连), 长度 0 为取帧失败
bool recvFrame() {
  uint32_t len;
  if (!readN((uint8_t *)&len, 4)) return false;
  if (len > FRAME_MAX) return false;          // 协议错位, 需重连
  if (len > 0 && !readN(frameBuf, len)) return false;
  frameLen = len;
  return true;
}

// 重连直到成功
void reconnect() {
  pending = false;
  while (!connectAll()) {
    showMsg("Connection failed", "Retrying...");
    delay(1000);
  }
  enterPreview();
}

// ============================================================
// SD 卡 / 相册数据
// ============================================================

bool sdInit() {
  if (!sdOk) sdOk = SD.begin(SDCARD_SS_PIN, SDCARD_SPI, 4000000UL);
  return sdOk;
}

void albumPath(int idx, char *out, size_t n) {
  snprintf(out, n, "/IMG_%04d.jpg", idx);
}

// 扫描 SD 根目录的 IMG_xxxx.jpg, 升序排列; 同时更新下一个保存序号
bool scanAlbum() {
  albumCount = 0;
  if (!sdInit()) return false;
  File root = SD.open("/");
  if (!root) { sdOk = false; return false; }
  while (true) {
    File f = root.openNextFile();
    if (!f) break;
    if (!f.isDirectory()) {
      const char *n = f.name();
      const char *b = strrchr(n, '/');
      b = b ? b + 1 : n;
      const char *dot = strrchr(b, '.');
      int idx;
      if (dot && strcasecmp(dot, ".jpg") == 0 && sscanf(b, "IMG_%d", &idx) == 1 &&
          idx >= 0 && idx < 10000 && albumCount < ALBUM_MAX) {
        albumIdx[albumCount++] = idx;
      }
    }
    f.close();
  }
  root.close();
  // 插入排序 (数量小)
  for (int i = 1; i < albumCount; i++) {
    uint16_t v = albumIdx[i];
    int j = i - 1;
    while (j >= 0 && albumIdx[j] > v) { albumIdx[j + 1] = albumIdx[j]; j--; }
    albumIdx[j + 1] = v;
  }
  if (albumCount > 0 && albumIdx[albumCount - 1] + 1 > photoIndex) photoIndex = albumIdx[albumCount - 1] + 1;
  return true;
}

// 保存当前照片到 SD 卡, 成功返回 true 并输出文件名(不含路径)
bool savePhoto(char *nameOut) {
  if (!sdInit()) return false;
  char path[24];
  do {
    albumPath(photoIndex++, path, sizeof(path));
  } while (SD.exists(path) && photoIndex < 10000);
  File f = SD.open(path, FILE_WRITE);
  if (!f) { sdOk = false; return false; }
  size_t w = f.write(frameBuf, frameLen);
  f.close();
  if (w != frameLen) return false;
  strcpy(nameOut, path + 1);
  return true;
}

// 读取相册第 pos 张到 frameBuf
bool loadPhoto(int pos) {
  char path[24];
  albumPath(albumIdx[pos], path, sizeof(path));
  File f = SD.open(path);
  if (!f) return false;
  uint32_t sz = f.size();
  bool ok = sz > 0 && sz <= FRAME_MAX && f.read(frameBuf, sz) == (int)sz;
  f.close();
  if (ok) frameLen = sz;
  return ok;
}

// ============================================================
// 相册界面
// ============================================================

// 标题栏: 左 返回提示, 中 序号/总数, 右 文件名
void drawAlbumTitle(int pos) {
  drawPlate(TITLE_H);
  int cy = (TITLE_H - 1) / 2;
  drawChip(8, cy - CHIP / 2, "C");
  txt("Back", 8 + CHIP + 6, cy, ML_DATUM, C_INK_DIM, &FreeSans9pt7b);
  char buf[24];
  if (albumCount > 0) {
    snprintf(buf, sizeof(buf), "%d / %d", pos + 1, albumCount);
    txt(buf, SCR_W / 2, cy, MC_DATUM, C_INK, &FreeSerifBold9pt7b);
    // 右侧: B 键发送到手机网页
    tft.setFreeFont(&FreeSans9pt7b);
    int tw = tft.textWidth("Send");
    int cx = SCR_W - 8 - tw - 6 - CHIP;
    drawChip(cx, cy - CHIP / 2, "B");
    txt("Send", cx + CHIP + 6, cy, ML_DATUM, C_INK_DIM, &FreeSans9pt7b);
  } else {
    txt("Album", SCR_W / 2, cy, MC_DATUM, C_INK, &FreeSerifBold9pt7b);
  }
}

// 底部按钮 i: 0 上一张 / 1 删除 / 2 下一张
void drawBtn(int i, bool enabled, bool pressed) {
  int x = BTN_X0 + i * (BTN_W + BTN_GAP);
  uint16_t bg = (i == 1) ? (pressed ? C_DANGER_HI : C_DANGER) : (pressed ? C_BTN_HI : C_BTN);
  uint16_t fg = enabled ? C_TEXT : C_DIM;
  const char *label = (i == 0) ? "Prev" : (i == 1) ? "Delete" : "Next";
  tft.fillRoundRect(x, BTN_Y, BTN_W, BTN_H, 6, bg);
  tft.setFreeFont(&FreeSansBold9pt7b);
  int tw = tft.textWidth(label);
  int total = 10 + 6 + tw;
  int sx = x + (BTN_W - total) / 2;
  int cy = BTN_Y + BTN_H / 2;
  if (i == 0) {                                // ◄ Prev
    tft.fillTriangle(sx + 8, cy - 6, sx + 8, cy + 6, sx, cy, fg);
    txt(label, sx + 16, cy, ML_DATUM, fg, &FreeSansBold9pt7b);
  } else if (i == 2) {                         // Next ►
    txt(label, sx, cy, ML_DATUM, fg, &FreeSansBold9pt7b);
    int ix = sx + tw + 6;
    tft.fillTriangle(ix, cy - 6, ix, cy + 6, ix + 8, cy, fg);
  } else {                                     // × Delete
    for (int d = 0; d < 2; d++) {
      tft.drawLine(sx + d, cy - 5, sx + 10 + d, cy + 5, fg);
      tft.drawLine(sx + 10 + d, cy - 5, sx + d, cy + 5, fg);
    }
    txt(label, sx + 16, cy, ML_DATUM, fg, &FreeSansBold9pt7b);
  }
}

void drawAlbumButtons(int pos) {
  drawBtn(0, pos > 0, false);
  drawBtn(1, true, false);
  drawBtn(2, pos < albumCount - 1, false);
}

// 空相册 / 无 SD 卡
void drawAlbumEmpty(const char *l1, const char *l2) {
  tft.fillScreen(C_BG);
  drawLeather(TITLE_H);
  drawAlbumTitle(0);
  txt(l1, SCR_W / 2, 112, MC_DATUM, C_TEXT, &FreeSansBold12pt7b);
  txt(l2, SCR_W / 2, 142, MC_DATUM, C_DIM, &FreeSans9pt7b);
}

// 绘制第 pos 张 (标题 + 照片 + 按钮)
void drawAlbumPage(int pos, bool full) {
  if (full) {
    tft.fillScreen(C_BG);
    drawLeather(TITLE_H);
  }
  drawAlbumTitle(pos);
  tft.fillRoundRect(PH_X - 5, PH_Y - 5, PH_W + 10, PH_H + 10, 8, C_CREAM);   // 相纸白边 (圆角)
  bool ok = loadPhoto(pos);
  if (ok) {
    setMap(PH_X, PH_Y, PH_W, PH_H, 11, 16, 1);
    ok = (TJpgDec.drawJpg(0, 0, frameBuf, frameLen) == 0);
  }
  if (!ok) {
    tft.fillRect(PH_X, PH_Y, PH_W, PH_H, C_BAR);
    txt("Cannot open photo", SCR_W / 2, PH_Y + PH_H / 2, MC_DATUM, C_DIM, &FreeSans9pt7b);
  }
  drawAlbumButtons(pos);
}

// 删除确认对话框; 返回 true 表示确认删除
bool confirmDelete() {
  const int DW = 220, DH = 100, DX = (SCR_W - DW) / 2, DY = 64;
  const int BW = 92, BH = 28, BY = DY + DH - 12 - BH;
  const int BX0 = DX + 14, BX1 = DX + DW - 14 - BW;
  bool sel = false;                            // false=Cancel true=Delete
  bool redraw = true;
  uint32_t lastKey = 0;
  bool prev[5] = {true, true, true, true, true};
  const uint8_t pins[5] = {WIO_5S_UP, WIO_5S_LEFT, WIO_5S_RIGHT, WIO_5S_DOWN, WIO_5S_PRESS};
  flagA = flagC = false;

  while (true) {
    if (redraw) {
      redraw = false;
      tft.fillRoundRect(DX, DY, DW, DH, 8, C_BAR);
      tft.drawRoundRect(DX, DY, DW, DH, 8, C_BORDER);
      txt("Delete this photo?", DX + DW / 2, DY + 24, MC_DATUM, C_TEXT, &FreeSansBold9pt7b);
      txt("This cannot be undone.", DX + DW / 2, DY + 46, MC_DATUM, C_DIM, &FreeSans9pt7b);
      // Cancel
      tft.fillRoundRect(BX0, BY, BW, BH, 6, !sel ? C_BTN_HI : C_BTN);
      if (!sel) tft.drawRoundRect(BX0, BY, BW, BH, 6, C_ACCENT);
      txt("Cancel", BX0 + BW / 2, BY + BH / 2, MC_DATUM, sel ? C_DIM : C_TEXT, &FreeSansBold9pt7b);
      // Delete
      tft.fillRoundRect(BX1, BY, BW, BH, 6, sel ? C_DANGER : C_BTN);
      if (sel) tft.drawRoundRect(BX1, BY, BW, BH, 6, C_DANGER_HI);
      txt("Delete", BX1 + BW / 2, BY + BH / 2, MC_DATUM, sel ? C_TEXT : C_DIM, &FreeSansBold9pt7b);
    }
    if (flagA || flagC) { flagA = flagC = false; soundBack(); return false; }
    for (int k = 0; k < 5; k++) {
      bool cur = digitalRead(pins[k]);
      if (prev[k] && !cur && millis() - lastKey > 150) {
        lastKey = millis();
        if (k == 4) return sel;                // 按下: 确认当前选项 (音效由调用方播放)
        soundClick();
        sel = !sel;                            // 任意方向: 切换选项
        redraw = true;
      }
      prev[k] = cur;
    }
    delay(5);
  }
}

// 底部按钮区短暂提示
void albumToast(const char *msg, uint16_t color) {
  tft.fillRect(0, BTN_Y - 4, SCR_W, SCR_H - BTN_Y + 4, C_BG);
  txt(msg, SCR_W / 2, BTN_Y + BTN_H / 2, MC_DATUM, color, &FreeSansBold9pt7b);
  delay(1200);
}

// 底部按钮区显示状态文字 (不延时)
void albumStatus(const char *msg, uint16_t color) {
  tft.fillRect(0, BTN_Y - 4, SCR_W, SCR_H - BTN_Y + 4, C_BG);
  txt(msg, SCR_W / 2, BTN_Y + BTN_H / 2, MC_DATUM, color, &FreeSansBold9pt7b);
}

// 通过 TCP 把 frameBuf 中的照片发给 S3, S3 转发到手机网页
// 协议: 'U' + [4B 小端长度] + JPEG, S3 回复 'K' 表示成功
bool sendToS3() {
  if (!client.connected() || frameLen == 0) return false;
  uint8_t len[4] = {(uint8_t)(frameLen & 0xFF), (uint8_t)((frameLen >> 8) & 0xFF),
                    (uint8_t)((frameLen >> 16) & 0xFF), (uint8_t)((frameLen >> 24) & 0xFF)};
  // 直接用非阻塞 send: WiFiClient::write 在发送缓冲暂满时会直接关闭连接, 这里改为等待重试
  uint8_t head[5] = {'U', len[0], len[1], len[2], len[3]};
  const uint8_t *src = head;
  size_t total = sizeof(head), off = 0;
  for (int part = 0; part < 2; part++) {       // 先发 5 字节头, 再发照片
    uint32_t lastProgress = millis();
    while (off < total) {
      int r = lwip_send(client.fd(), src + off, min((size_t)512, total - off), MSG_DONTWAIT);
      if (r > 0) {
        off += r;
        lastProgress = millis();
      } else if (!client.connected() || millis() - lastProgress > 5000) {
        return false;
      } else {
        delay(2);
      }
    }
    src = frameBuf; total = frameLen; off = 0;
  }
  uint8_t r = 0;                               // 等待确认, WiFi 重传时可能延迟数秒
  uint32_t t0 = millis();
  while (millis() - t0 < 8000) {
    if (lwip_recv(client.fd(), &r, 1, MSG_DONTWAIT) > 0) return r == 'K';
    if (!client.connected()) return false;
  }
  return false;
}

// 发送失败 (连接可能已错位) 时重连并重试一次
bool sendToS3Retry() {
  if (sendToS3()) return true;
  if (!connectAll()) return false;
  return sendToS3();
}

// 相册主循环, C 键返回
void runAlbum() {
  flagA = flagB = flagC = false;
  if (!scanAlbum()) {
    drawAlbumEmpty("No SD Card", "Insert a card and retry");
    soundFail();
    while (!flagC) delay(10);
    flagC = false;
    soundBack();
    return;
  }
  int pos = albumCount - 1;                    // 默认显示最新一张
  if (albumCount == 0) drawAlbumEmpty("No Photos", "Press A to take one");
  else drawAlbumPage(pos, true);

  bool prev[5] = {true, true, true, true, true};
  const uint8_t pins[5] = {WIO_5S_UP, WIO_5S_LEFT, WIO_5S_RIGHT, WIO_5S_DOWN, WIO_5S_PRESS};
  uint32_t lastKey = 0;

  while (!flagC) {
    int act = 0;                               // 1 上一张 2 下一张 3 删除 4 发送到手机
    if (flagB) { flagB = false; act = 4; }
    for (int k = 0; k < 5; k++) {
      bool cur = digitalRead(pins[k]);
      if (prev[k] && !cur && millis() - lastKey > 150) {
        lastKey = millis();
        act = (k == 4) ? 3 : (k == 0 || k == 1) ? 1 : 2;
      }
      prev[k] = cur;
    }
    if (albumCount == 0) act = 0;

    if (act == 1 && pos > 0) {
      soundClick(); drawBtn(0, true, true); delay(60);
      drawAlbumPage(--pos, false);
    } else if (act == 2 && pos < albumCount - 1) {
      soundClick(); drawBtn(2, true, true); delay(60);
      drawAlbumPage(++pos, false);
    } else if (act == 4) {
      soundClick();
      albumStatus("Sending to phone...", C_TEXT);
      bool ok = loadPhoto(pos) && sendToS3Retry();
      if (ok) { soundOk(); albumToast("Sent to phone", C_ACCENT); }
      else    { soundFail(); albumToast("Send failed", C_DANGER); }
      drawAlbumPage(pos, true);
      flagA = flagB = false;
    } else if (act == 3) {
      soundClick(); drawBtn(1, true, true); delay(60);
      if (confirmDelete()) {
        char path[24];
        albumPath(albumIdx[pos], path, sizeof(path));
        soundClick();
        if (SD.remove(path)) {
          soundDelete();
          for (int i = pos; i < albumCount - 1; i++) albumIdx[i] = albumIdx[i + 1];
          albumCount--;
          if (pos >= albumCount) pos = albumCount - 1;
          if (albumCount == 0) drawAlbumEmpty("No Photos", "Press A to take one");
          else drawAlbumPage(pos, true);
        } else {
          drawAlbumPage(pos, true);
          soundFail();
          albumToast("Delete failed", C_DANGER);
          drawAlbumButtons(pos);
        }
      } else {
        drawAlbumPage(pos, true);
      }
      flagA = flagB = false;
    }
    delay(5);
  }
  flagC = false;
  soundBack();
}

// ============================================================
// 主流程
// ============================================================

void setup() {
  pinMode(OUTPUT_CTR_5V, OUTPUT);              // 打开 40Pin 排针 5V 输出, 给 S3 供电
  digitalWrite(OUTPUT_CTR_5V, HIGH);
  pinMode(WIO_KEY_A, INPUT_PULLUP);
  pinMode(WIO_KEY_B, INPUT_PULLUP);
  pinMode(WIO_KEY_C, INPUT_PULLUP);
  const uint8_t joy[5] = {WIO_5S_UP, WIO_5S_LEFT, WIO_5S_RIGHT, WIO_5S_DOWN, WIO_5S_PRESS};
  for (int i = 0; i < 5; i++) pinMode(joy[i], INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(WIO_KEY_A), isrA, FALLING);
  attachInterrupt(digitalPinToInterrupt(WIO_KEY_B), isrB, FALLING);
  attachInterrupt(digitalPinToInterrupt(WIO_KEY_C), isrC, FALLING);

  tft.begin();
  tft.setRotation(3);                          // 320x240 横屏
  tft.fillScreen(C_BG);

  TJpgDec.setSwapBytes(true);
  initGrade();

  scanAlbum();                                 // 初始化 SD 并确定下一个保存序号

  WiFi.mode(WIFI_STA);
  while (!connectAll()) {
    showMsg("Connection failed", "Retrying...");
    delay(1000);
  }
  enterPreview();
}

void loop() {
  if (state == PREVIEW) {
    if (flagA) { flagA = false; captureReq = true; }
    if (flagC) { flagC = false; albumReq = true; }

    if (!pending) { sendPreviewReq(); pending = true; }

    bool ok = recvPreview();
    pending = false;
    if (ok) {
      udpFail = 0;
    } else if (++udpFail >= 12) {              // 持续超时: 链路断开, 重连
      reconnect();
      return;
    }

    if (albumReq) {                            // 已丢弃在途帧, 进入相册
      albumReq = false;
      captureReq = false;
      soundClick();
      runAlbum();
      enterPreview();
      return;
    }
    if (captureReq) {                          // 拍照: 请求一张高画质照片
      captureReq = false;
      flagA = flagB = flagC = false;
      soundShutter();
      drawPillMsg("Capturing...", C_TEXT);
      client.write('P');
      if (!recvFrame()) { reconnect(); return; }
      if (frameLen == 0) {                     // 拍照失败, 回到预览
        soundFail();
        drawPillMsg("Capture failed", C_DANGER);
        delay(1000);
        drawHints("A", "Capture", "C", "Album");
        return;
      }
      enterReview();
      return;
    }
    if (!ok) return;                           // 丢包: 下轮重发请求

    sendPreviewReq();                          // 先请求下一帧, 再解码当前帧
    pending = true;
    drawPreviewFrame();
  } else {
    flagC = false;
    if (flagA) {                               // 取消, 继续预览
      flagA = flagB = false;
      soundBack();
      enterPreview();
    } else if (flagB) {                        // 保存
      flagA = flagB = false;
      char name[24];
      soundClick();
      if (savePhoto(name)) {
        soundOk();
        char msg[40];
        snprintf(msg, sizeof(msg), "Saved  %s", name);
        drawPillMsg(msg, C_ACCENT);
        delay(900);
        flagA = flagB = false;
        enterPreview();
      } else {
        soundFail();
        drawPillMsg("Save failed", C_DANGER);
        delay(1500);
        drawHints("A", "Retake", "B", "Save");
        flagA = flagB = false;
      }
    }
  }
}
