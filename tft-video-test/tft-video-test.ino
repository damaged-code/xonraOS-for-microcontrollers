// TFT video + touch test: streams raw RGB565 frames from video-server.js (on your PC) over Wi-Fi
// and shows them on the 2.8" ILI9341 display. Touch the picture and the white ball follows
// your finger (the touch position is sent back to the server). The button at the bottom left
// pauses and resumes. Only one strip of rows is held in RAM.
//
// Wiring (display -> NodeMCU): VCC 3V3, GND GND, LED 3V3, CS D8, RESET D2, DC D1,
//   SDI(MOSI) D7, SCK D5, SDO(MISO) D6, T_CLK D5, T_DIN D7, T_DO D6, T_CS D0.
//   The OLED, HC-SR04 and buzzer must be unplugged.
#include <ESP8266WiFi.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <XPT2046_Touchscreen.h>
#include "secrets.h"  // WIFI_NAME and WIFI_PASSWORD (copy of firmware/xonraOS/secrets.h)

#define TFT_CS D8
#define TFT_DC D1
#define TFT_RST D2
#define TOUCH_CS D0

// PC running video-server.js (same Wi-Fi network). Port must match the server.
const char* PC_IP = "192.168.8.64";
const uint16_t PC_PORT = 8080;

// Video size. Must match VIDEO_W / VIDEO_H in video-server.js.
const int VIDEO_W = 240;
const int VIDEO_H = 160;
const int STRIP_ROWS = 8;  // rows read and drawn at a time

// Touch calibration. If touches land mirrored, flip these. Raw values print on Serial.
const bool TOUCH_FLIP_X = false;
const bool TOUCH_FLIP_Y = false;
const int RAW_MIN = 300, RAW_MAX = 3800;
const uint8_t ROTATION = 2;  // original was 1 (landscape). Each step is 90 degrees: 2 = portrait, 0 = portrait the other way, 3 = landscape upside down

Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);
XPT2046_Touchscreen ts(TOUCH_CS);  // no IRQ pin: it polls
WiFiClient client;
uint16_t strip[VIDEO_W * STRIP_ROWS];  // 3840 bytes, the only frame memory

int originX, originY;
unsigned long fpsStart = 0, lastTouchSend = 0;
int frames = 0, lastFps = 0;
bool paused = false, wasTouched = false;

const int BTN_X = 0, BTN_W = 110, BAR_H = 28;

void drawBar() {
  int by = tft.height() - BAR_H;
  tft.fillRect(0, by, tft.width(), BAR_H, ILI9341_BLACK);
  tft.fillRoundRect(2, by + 2, BTN_W, BAR_H - 4, 5, paused ? ILI9341_GREEN : ILI9341_BLUE);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(14, by + 7);
  tft.print(paused ? "PLAY" : "PAUSE");
  char b[16];
  snprintf(b, sizeof(b), "%d fps", lastFps);
  tft.setCursor(tft.width() - 6 * 2 * (int)strlen(b) - 6, by + 7);
  tft.print(b);
}

void status(const char* msg) {
  int by = tft.height() - BAR_H;
  tft.fillRect(0, by, tft.width(), BAR_H, ILI9341_BLACK);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(6, by + 7);
  tft.print(msg);
}

void setup() {
  Serial.begin(115200);
  tft.begin(40000000);  // 40 MHz SPI; if the picture is noisy, lower it to 24000000
  tft.setRotation(ROTATION);  // 1 = landscape, 3 = landscape upside down
  tft.fillScreen(ILI9341_BLACK);
  ts.begin();
  ts.setRotation(ROTATION);
  originX = (tft.width() - VIDEO_W) / 2;
  originY = 8;

  status("WiFi...");
  WiFi.mode(WIFI_STA);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);  // modem sleep makes Wi-Fi much slower
  WiFi.begin(WIFI_NAME, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) delay(200);
  Serial.println(WiFi.localIP());
}

bool connectServer() {
  status("Connecting...");
  if (!client.connect(PC_IP, PC_PORT)) { delay(1000); return false; }
  client.setNoDelay(true);
  client.print("GET /stream HTTP/1.0\r\n\r\n");
  unsigned long t = millis();
  String line;
  while (millis() - t < 3000) {  // skip the HTTP header
    if (!client.available()) { delay(2); continue; }
    line = client.readStringUntil('\n');
    if (line == "\r" || line.length() == 0) { drawBar(); return true; }
  }
  return false;
}

// Read exactly n bytes (with a timeout) into buf
bool readFully(uint8_t* buf, size_t n) {
  size_t got = 0;
  unsigned long t = millis();
  while (got < n) {
    if (!client.connected() && !client.available()) return false;
    int avail = client.available();
    if (avail <= 0) {
      if (millis() - t > 3000) return false;
      delay(1);
      continue;
    }
    size_t r = client.read(buf + got, min((size_t)avail, n - got));
    got += r;
    t = millis();
  }
  return true;
}

// Returns true while touched; sx, sy are screen pixels
bool readTouch(int& sx, int& sy) {
  if (!ts.touched()) return false;
  TS_Point p = ts.getPoint();
  int x = constrain(map(p.x, RAW_MIN, RAW_MAX, 0, tft.width()), 0, tft.width() - 1);
  int y = constrain(map(p.y, RAW_MIN, RAW_MAX, 0, tft.height()), 0, tft.height() - 1);
  if (TOUCH_FLIP_X) x = tft.width() - 1 - x;
  if (TOUCH_FLIP_Y) y = tft.height() - 1 - y;
  sx = x;
  sy = y;
  return true;
}

void handleTouch() {
  int sx, sy;
  bool t = readTouch(sx, sy);
  if (t && !wasTouched) {
    Serial.printf("touch %d,%d\n", sx, sy);
    if (sy >= tft.height() - BAR_H && sx < BTN_X + BTN_W + 4) {  // pause / play button
      paused = !paused;
      drawBar();
    }
  }
  wasTouched = t;
  // send the touch position to the server so the ball follows your finger
  if (t && !paused && client.connected() && millis() - lastTouchSend > 40) {
    lastTouchSend = millis();
    int vx = sx - originX, vy = sy - originY;
    if (vx >= 0 && vy >= 0 && vx < VIDEO_W && vy < VIDEO_H) client.printf("%d,%d\n", vx, vy);
  }
}

void loop() {
  handleTouch();
  if (paused) { delay(10); return; }  // reading stops, so TCP pauses the server too

  if (!client.connected()) {
    client.stop();
    if (!connectServer()) return;
  }
  for (int y = 0; y < VIDEO_H; y += STRIP_ROWS) {
    int rows = min(STRIP_ROWS, VIDEO_H - y);
    if (!readFully((uint8_t*)strip, VIDEO_W * rows * 2)) { client.stop(); return; }
    tft.startWrite();
    tft.setAddrWindow(originX, originY + y, VIDEO_W, rows);
    tft.writePixels(strip, VIDEO_W * rows, true, true);  // data is already big-endian
    tft.endWrite();
  }
  frames++;
  if (millis() - fpsStart >= 1000) {
    lastFps = frames;
    Serial.printf("%d fps\n", lastFps);
    drawBar();
    frames = 0;
    fpsStart = millis();
  }
}
