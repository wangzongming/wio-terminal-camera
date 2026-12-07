/*
 * XIAO ESP32-S3 Sense —— 热点 + 相机服务
 *
 * 预览 (UDP 8081, 请求-应答, 丢包只丢一帧, 不会像 TCP 那样重传卡顿 1s+):
 *   Wio 发 ['F'][seq]  ->  S3 回若干数据报 [seq][idx][total][JPEG 分片(<=1200B)]
 *   画面为 QQVGA 160x120, 画质自适应, 帧大小严格受限
 * 拍照 (TCP 8080, 常驻连接, 可靠传输):
 *   Wio 发 'P' -> S3 回 [4B 小端长度][QVGA 320x240 高画质 JPEG], 长度 0 表示失败
 * Wio Terminal 与其 WiFi 芯片之间只有 UART(约 60KB/s), 带宽是瓶颈,
 * 所以预览帧必须小且大小稳定 (快速晃动镜头时不能变大)。
 */

#include <WiFi.h>
#include <WiFiUdp.h>
#include "esp_camera.h"

const int ledPin = LED_BUILTIN;          // 低电平点亮

const char    *AP_SSID  = "test123";
const char    *AP_PASS  = "12345678";
const uint16_t TCP_PORT = 8080;
const uint16_t UDP_PORT = 8081;
const size_t   CHUNK    = 1200;          // UDP 分片大小
const int      AP_CHANNEL = 13;          // 现场 1/6/11 信道拥挤, 选干扰最少的 13

// 预览帧: 目标/上限大小与画质范围 (数字越大越糊越小)
const framesize_t PREVIEW_SIZE = FRAMESIZE_QQVGA;   // 160x120
const framesize_t PHOTO_SIZE   = FRAMESIZE_QVGA;    // 320x240
const int    PREVIEW_W = 160;
const size_t PREVIEW_TARGET = 2600;
const size_t PREVIEW_HARD   = 5000;
const int    Q_MIN = 8;
const int    Q_MAX = 50;
// 拍照帧
const int    PHOTO_Q    = 6;
const size_t MAX_FRAME  = 40 * 1024;     // 与 Wio 端 FRAME_MAX 一致

WiFiServer server(TCP_PORT);
WiFiServer web(80);                      // 手机访问 http://192.168.4.1 查看接收到的照片
WiFiUDP udp;
WiFiUDP dnsUdp;                          // DNS 劫持 (仅手机使用, Wio 直接用 IP 连接)
const uint16_t DNS_PORT = 53;

uint8_t *relayBuf = nullptr;             // Wio 发来的照片 (PSRAM)
uint32_t relayLen = 0;                   // 当前照片长度, 0 表示尚无照片
uint32_t relaySeq = 0;                   // 每收到一张照片加 1, 网页据此刷新

// 手机端网页: 每秒查询 /seq, 有新照片时显示 /relay.jpg
const char WEB_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="zh">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Wio Camera</title>
<style>
  body { font-family: -apple-system, sans-serif; background: #221d1a; color: #f2e8d0; text-align: center; padding: 20px; margin: 0; }
  img { max-width: 100%; border: 8px solid #f0e6cd; border-radius: 8px; margin-top: 12px; }
  a { color: #ec962c; display: inline-block; margin-top: 12px; }
</style>
</head>
<body>
<h2>Wio Camera</h2>
<p id="st">等待照片...</p>
<img id="img" hidden>
<a id="dl" hidden>保存照片</a>
<p id="tip" style="color:#a0947e;font-size:14px"></p>
<script>
const $ = id => document.getElementById(id);
let seq = 0;

// iOS 自动弹出的登录窗口无法保存图片, 需要在 Safari 中打开
$('tip').textContent = /CaptiveNetworkSupport/i.test(navigator.userAgent)
  ? '此弹窗无法保存图片: 点左上角“取消”, 选择“不使用互联网连接”, 再用 Safari 打开 192.168.4.1, 长按图片选择“添加到照片”。'
  : '长按图片可保存到相册。';

// 轮询新照片序号, 变化时刷新图片
async function poll() {
  try {
    const s = parseInt(await (await fetch('/seq', { cache: 'no-store' })).text());
    if (s > 0 && s !== seq) {
      seq = s;
      const url = '/relay.jpg?s=' + s;
      $('img').src = url; $('img').hidden = false;
      $('dl').href = url; $('dl').download = 'IMG_' + s + '.jpg'; $('dl').hidden = false;
      $('st').textContent = '已收到新照片';
    }
  } catch (e) { $('st').textContent = '与相机断开连接'; }
}
setInterval(poll, 1000);
poll();
</script>
</body>
</html>
)HTML";

// 响应 HTTP 请求: / 返回网页, /seq 返回序号, /relay.jpg 返回照片, 其余跳转到首页
void respondWeb(WiFiClient &c, const String &line) {
  if (line.startsWith("GET / ")) {
    size_t len = strlen(WEB_PAGE);
    c.printf("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
             "Content-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)len);
    c.write((const uint8_t *)WEB_PAGE, len);
  } else if (line.startsWith("GET /seq")) {
    String body = String(relaySeq);
    c.printf("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nCache-Control: no-store\r\n"
             "Content-Length: %u\r\nConnection: close\r\n\r\n%s", body.length(), body.c_str());
  } else if (line.startsWith("GET /relay.jpg") && relayLen > 0) {
    c.printf("HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nCache-Control: no-store\r\n"
             "Content-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)relayLen);
    c.write(relayBuf, relayLen);
  } else {
    // 其它路径 (含手机的网络连通性检测) 统一跳转到首页, 触发手机自动弹出页面
    c.print("HTTP/1.1 302 Found\r\nLocation: http://192.168.4.1/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
  }
  c.flush();
}

// 非阻塞处理 HTTP: 手机浏览器会预先建立不发请求的空连接, 若同步等待会拖慢 Wio 的数据接收
const int WEB_SLOTS = 6;
struct WebConn {
  WiFiClient cli;
  String line;                             // 已收到的请求行
  uint32_t t0;                             // 连接建立时间
};
WebConn webConns[WEB_SLOTS];

void handleWeb() {
  WiFiClient fresh = web.accept();
  if (fresh) {
    for (int i = 0; i < WEB_SLOTS; i++) {
      if (!webConns[i].cli) {
        webConns[i].cli = fresh;
        webConns[i].line = "";
        webConns[i].t0 = millis();
        break;
      }
    }                                      // 无空位时 fresh 析构自动关闭
  }
  for (int i = 0; i < WEB_SLOTS; i++) {
    WebConn &w = webConns[i];
    if (!w.cli) continue;
    bool done = false;
    while (w.cli.available() && w.line.length() < 100) {
      char ch = w.cli.read();
      if (ch == '\n') { done = true; break; }
      w.line += ch;
    }
    if (done) {
      respondWeb(w.cli, w.line);
      w.cli.stop();
    } else if (millis() - w.t0 > 3000 || w.line.length() >= 100 || !w.cli.connected()) {
      w.cli.stop();                        // 超时或对方已关闭
    }
  }
}

// DNS 劫持: 所有域名都解析到 192.168.4.1
void handleDns() {
  int n = dnsUdp.parsePacket();
  if (n <= 0) return;
  IPAddress ip = dnsUdp.remoteIP();
  uint16_t port = dnsUdp.remotePort();
  uint8_t req[512];
  int len = dnsUdp.read(req, min(n, 512));
  dnsUdp.flush();
  if (len < 12 || (req[2] & 0x80) || ((req[2] >> 3) & 0x0F) != 0) return;  // 只回应标准查询

  int p = 12;                              // 跳过问题段域名
  while (p < len && req[p] != 0) p += req[p] + 1;
  p += 5;                                  // 结束符 + QTYPE(2) + QCLASS(2)
  if (p > len) return;

  uint8_t resp[512];
  memcpy(resp, req, p);
  resp[2] = 0x84; resp[3] = 0x00;          // 响应, 权威, 无错误
  resp[6] = 0x00; resp[7] = 0x01;          // 1 条应答
  resp[8] = 0; resp[9] = 0; resp[10] = 0; resp[11] = 0;
  // 应答: 指向问题域名的指针, A 记录, TTL 60, 地址 192.168.4.1
  const uint8_t ans[16] = {0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3C,
                           0x00, 0x04, 192, 168, 4, 1};
  memcpy(resp + p, ans, 16);
  dnsUdp.beginPacket(ip, port);
  dnsUdp.write(resp, p + 16);
  dnsUdp.endPacket();
}

// 接收 Wio 发来的照片 ('U' 之后): [4B 小端长度][JPEG], 成功回复 'K', 失败回复 'E'
// 失败时断开连接, 避免剩余数据被当作命令解析导致错位; Wio 会自动重连
void receivePhoto(WiFiClient &cli) {
  cli.setTimeout(5000);                    // WiFi 丢包重传可能造成 1 秒以上停顿
  uint32_t len = 0;
  if (cli.readBytes((uint8_t *)&len, 4) != 4 || len == 0 || len > MAX_FRAME ||
      cli.readBytes(relayBuf, len) != (size_t)len) {
    cli.write('E');
    cli.stop();
    return;
  }
  relayLen = len;
  relaySeq++;
  cli.write('K');
}
WiFiClient tcp;
uint8_t *txBuf = nullptr;                // [4B 长度][JPEG], PSRAM
int curQ = 20;                           // 当前预览画质

// 画面上下翻转 (S3 倒置安装); 切换分辨率后需重新设置
void applyFlip() {
  sensor_t *s = esp_camera_sensor_get();
  if (s) s->set_vflip(s, 1);
}

void setQuality(int q) {
  sensor_t *s = esp_camera_sensor_get();
  if (s) s->set_quality(s, q);
}

// 发送 [长度][数据]; fb 为空或超限则发送长度 0
void sendBuf(WiFiClient &cli, camera_fb_t *fb) {
  if (!fb) {
    uint32_t zero = 0;
    cli.write((uint8_t *)&zero, 4);
    return;
  }
  uint32_t len = fb->len;
  memcpy(txBuf, &len, 4);
  memcpy(txBuf + 4, fb->buf, len);
  esp_camera_fb_return(fb);              // 尽早归还, 让相机继续采集
  cli.write(txBuf, len + 4);             // 一次发送, 避免小包与 Nagle 延迟
}

// 预览帧(UDP): 超过上限立即加大压缩重取, 发送后按大小微调画质
void sendPreview(IPAddress ip, uint16_t port, uint8_t seq) {
  camera_fb_t *fb = nullptr;
  for (int i = 0; i < 4; i++) {
    fb = esp_camera_fb_get();
    if (!fb) break;
    if (fb->width != PREVIEW_W) {          // 分辨率切换残留帧, 直接丢弃
      esp_camera_fb_return(fb);
      fb = nullptr;
      continue;
    }
    if (fb->len <= PREVIEW_HARD) break;
    esp_camera_fb_return(fb);
    fb = nullptr;
    curQ = min(curQ + 6, Q_MAX);           // 画面剧烈变化: 快速提高压缩
    setQuality(curQ);
  }
  if (!fb) return;                         // 取帧失败: 不回复, 客户端超时重试
  size_t len = fb->len;
  if (len > PREVIEW_TARGET && curQ < Q_MAX) { curQ = min(curQ + 2, Q_MAX); setQuality(curQ); }
  else if (len < PREVIEW_TARGET * 6 / 10 && curQ > Q_MIN) { curQ--; setQuality(curQ); }

  uint8_t total = (len + CHUNK - 1) / CHUNK;
  for (uint8_t idx = 0; idx < total; idx++) {
    size_t off = (size_t)idx * CHUNK;
    size_t n = min(CHUNK, len - off);
    uint8_t hdr[3] = {seq, idx, total};
    udp.beginPacket(ip, port);
    udp.write(hdr, 3);
    udp.write(fb->buf + off, n);
    udp.endPacket();
  }
  esp_camera_fb_return(fb);
}

// 丢弃 n 帧
void dropFrames(int n) {
  for (int i = 0; i < n; i++) {
    camera_fb_t *f = esp_camera_fb_get();
    if (f) esp_camera_fb_return(f);
  }
}

// 拍照帧: 临时切到 QVGA 高画质, 抓取后恢复预览设置
void sendPhoto(WiFiClient &cli) {
  sensor_t *s = esp_camera_sensor_get();
  camera_fb_t *fb = nullptr;
  if (s) {
    s->set_framesize(s, PHOTO_SIZE);
    applyFlip();
    int q = PHOTO_Q;
    for (int i = 0; i < 3; i++) {
      setQuality(q);
      dropFrames(4);                       // 丢弃切换过渡帧
      fb = esp_camera_fb_get();
      if (fb && fb->width == 320 && fb->len <= MAX_FRAME) break;
      if (fb) esp_camera_fb_return(fb);
      fb = nullptr;
      q += 6;
    }
  }
  sendBuf(cli, fb);
  if (s) {
    s->set_framesize(s, PREVIEW_SIZE);
    applyFlip();
    setQuality(curQ);
    dropFrames(3);
  }
}

void setup() {
  pinMode(ledPin, OUTPUT);
  digitalWrite(ledPin, HIGH);

  txBuf = (uint8_t *)ps_malloc(MAX_FRAME + 4);
  relayBuf = (uint8_t *)ps_malloc(MAX_FRAME);

  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = 15;
  config.pin_d1 = 17;
  config.pin_d2 = 18;
  config.pin_d3 = 16;
  config.pin_d4 = 14;
  config.pin_d5 = 12;
  config.pin_d6 = 11;
  config.pin_d7 = 48;
  config.pin_xclk = 10;
  config.pin_pclk = 13;
  config.pin_vsync = 38;
  config.pin_href = 47;
  config.pin_sccb_sda = 40;
  config.pin_sccb_scl = 39;
  config.pin_pwdn = -1;
  config.pin_reset = -1;
  config.xclk_freq_hz = 20000000;
  config.frame_size = PHOTO_SIZE;        // 初始化为最大尺寸 (缓冲区按此分配), 随后切到预览尺寸
  config.pixel_format = PIXFORMAT_JPEG;
  config.grab_mode = CAMERA_GRAB_LATEST;
  config.fb_location = CAMERA_FB_IN_PSRAM;
  config.jpeg_quality = curQ;
  config.fb_count = 2;

  if (esp_camera_init(&config) != ESP_OK) {
    digitalWrite(ledPin, LOW);           // 初始化失败: LED 常亮
    return;
  }

  sensor_t *sn = esp_camera_sensor_get();
  if (sn) sn->set_framesize(sn, PREVIEW_SIZE);
  applyFlip();

  WiFi.mode(WIFI_AP);
  WiFi.setSleep(false);
  WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL, 0, 2);  // 最多2个客户端: Wio + 手机
  delay(100);

  server.begin();
  server.setNoDelay(true);
  web.begin();
  dnsUdp.begin(DNS_PORT);
  udp.begin(UDP_PORT);
}

void loop() {
  handleDns();
  handleWeb();
  // 新 TCP 连接到来(客户端重连): 立即替换旧连接
  WiFiClient fresh = server.accept();
  if (fresh) {
    tcp.stop();
    tcp = fresh;
    tcp.setNoDelay(true);
    digitalWrite(ledPin, LOW);             // 有客户端连接时 LED 亮
  }
  if (tcp && !tcp.connected()) {
    tcp.stop();
    digitalWrite(ledPin, HIGH);
  }
  if (tcp && tcp.available()) {
    char cmd = tcp.read();
    if (cmd == 'P') sendPhoto(tcp);          // 拍照
    else if (cmd == 'U') receivePhoto(tcp);  // 接收 Wio 发来的照片, 转发到网页
  }

  // UDP 预览请求
  int n = udp.parsePacket();
  if (n > 0) {
    uint8_t req[8];
    IPAddress ip = udp.remoteIP();
    uint16_t port = udp.remotePort();
    int r = udp.read(req, sizeof(req));
    if (r >= 2 && req[0] == 'F') sendPreview(ip, port, req[1]);
  } else {
    delay(1);
  }
}
