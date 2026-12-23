// TFT local test: the NodeMCU computes an animated plasma itself and draws it live to the
// 2.8" ILI9341 display. No Wi-Fi, no PC, nothing streamed. Touch the picture and the white ball
// follows your finger; the button at the bottom left pauses and resumes.
//
// Wiring (display -> NodeMCU): VCC 3V3, GND GND, LED 3V3, CS D8, RESET D2, DC D1,
//   SDI(MOSI) D7, SCK D5, SDO(MISO) D6, T_CLK D5, T_DIN D7, T_DO D6, T_CS D0.
//   The OLED, HC-SR04 and buzzer must be unplugged.
// Build with the CPU at 160 MHz:  --fqbn esp8266:esp8266:nodemcuv2:xtal=160
#include <ESP8266WiFi.h>
#include <SPI.h>
#include <math.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <XPT2046_Touchscreen.h>

#define TFT_CS D8
#define TFT_DC D1
#define TFT_RST D2
#define TOUCH_CS D0

const uint8_t ROTATION = 2;  // 1 = landscape, 2 = portrait, 3 = landscape upside down, 0 = portrait other way
const bool TOUCH_FLIP_X = false;
const bool TOUCH_FLIP_Y = false;
const int RAW_MIN = 300, RAW_MAX = 3800;

// Picture size (portrait is 240 wide, so a 240 wide picture fills it)
const int VIDEO_W = 240;
const int VIDEO_H = 160;
const int STRIP_ROWS = 8;
const int BTN_W = 110, BAR_H = 28;

Adafruit_ILI9341 tft(TFT_CS, TFT_DC, TFT_RST);
XPT2046_Touchscreen ts(TOUCH_CS);

uint16_t strip[VIDEO_W * STRIP_ROWS];
uint16_t pal[256];
uint8_t sinT[256];  // 0..85
uint8_t colA[VIDEO_W], rowB[VIDEO_H], diagC[VIDEO_W + VIDEO_H];

int originX = 0, originY = 8;
bool paused = false, wasTouched = false;
unsigned long fpsStart = 0;
int frames = 0, lastFps = 0;
float bx = 60, by = 40, vx = 90, vy = 70;  // ball position and speed (pixels per second)
bool touching = false;
int touchX = 0, touchY = 0;
unsigned long lastMs = 0;

uint16_t rgb565(int r, int g, int b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }

void drawBar() {
  int by0 = tft.height() - BAR_H;
  tft.fillRect(0, by0, tft.width(), BAR_H, ILI9341_BLACK);
  tft.fillRoundRect(2, by0 + 2, BTN_W, BAR_H - 4, 5, paused ? ILI9341_GREEN : ILI9341_BLUE);
  tft.setTextSize(2);
  tft.setTextColor(ILI9341_WHITE);
  tft.setCursor(14, by0 + 7);
  tft.print(paused ? "PLAY" : "PAUSE");
  char b[16];
  snprintf(b, sizeof(b), "%d fps", lastFps);
  tft.setCursor(tft.width() - 12 * (int)strlen(b) - 4, by0 + 7);
  tft.print(b);
}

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

void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_OFF);  // not needed: everything runs on the board
  for (int i = 0; i < 256; i++) {
    sinT[i] = (uint8_t)(42.5f + 42.5f * sinf(i * 6.2831853f / 256.0f));
    float a = i * 6.2831853f / 256.0f;
    pal[i] = rgb565((int)(128 + 127 * sinf(a)), (int)(128 + 127 * sinf(a + 2.1f)), (int)(128 + 127 * sinf(a + 4.2f)));
  }
  tft.begin(40000000);
  tft.setRotation(ROTATION);
  tft.fillScreen(ILI9341_BLACK);
  ts.begin();
  ts.setRotation(ROTATION);
  originX = (tft.width() - VIDEO_W) / 2;
  drawBar();
  lastMs = millis();
}

void handleTouch() {
  int sx, sy;
  bool t = readTouch(sx, sy);
  if (t && !wasTouched && sy >= tft.height() - BAR_H && sx < BTN_W + 4) {
    paused = !paused;
    drawBar();
  }
  wasTouched = t;
  int vx2 = sx - originX, vy2 = sy - originY;
  touching = t && vx2 >= 0 && vy2 >= 0 && vx2 < VIDEO_W && vy2 < VIDEO_H;
  if (touching) { touchX = vx2; touchY = vy2; }
}

void loop() {
  handleTouch();
  if (paused) { delay(10); lastMs = millis(); return; }

  unsigned long now = millis();
  float dt = (now - lastMs) / 1000.0f;
  lastMs = now;
  if (dt > 0.1f) dt = 0.1f;

  // ball: bounces around, or follows the finger
  if (touching) { bx = touchX; by = touchY; }
  else {
    bx += vx * dt;
    by += vy * dt;
    if (bx < 10) { bx = 10; vx = -vx; }
    if (bx > VIDEO_W - 10) { bx = VIDEO_W - 10; vx = -vx; }
    if (by < 10) { by = 10; vy = -vy; }
    if (by > VIDEO_H - 10) { by = VIDEO_H - 10; vy = -vy; }
  }

  // plasma = three sine waves added, mapped through a colour palette
  uint8_t t = (uint8_t)(now >> 4);
  for (int x = 0; x < VIDEO_W; x++) colA[x] = sinT[(uint8_t)(x * 3 + t * 2)];
  for (int y = 0; y < VIDEO_H; y++) rowB[y] = sinT[(uint8_t)(y * 4 - t * 3)];
  for (int d = 0; d < VIDEO_W + VIDEO_H; d++) diagC[d] = sinT[(uint8_t)(d * 2 + t)];

  int ibx = (int)bx, iby = (int)by;
  for (int y0 = 0; y0 < VIDEO_H; y0 += STRIP_ROWS) {
    int rows = min(STRIP_ROWS, VIDEO_H - y0);
    uint16_t* o = strip;
    for (int r = 0; r < rows; r++) {
      int y = y0 + r;
      uint8_t b = rowB[y];
      int dy = y - iby;
      for (int x = 0; x < VIDEO_W; x++) {
        int dx = x - ibx;
        if (dx * dx + dy * dy <= 64) *o++ = 0xFFFF;  // the ball
        else *o++ = pal[(uint8_t)(colA[x] + b + diagC[x + y])];
      }
    }
    tft.startWrite();
    tft.setAddrWindow(originX, originY + y0, VIDEO_W, rows);
    tft.writePixels(strip, VIDEO_W * rows, true, false);  // native byte order, library swaps it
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
