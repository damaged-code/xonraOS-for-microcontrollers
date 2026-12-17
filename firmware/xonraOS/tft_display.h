// TFT display for xonraOS (build with -DXONRA_TFT). Replaces the SSD1306 OLED with a 2.8" ILI9341
// colour touchscreen. The OS still draws into a 128x64 one-bit picture (same page layout as the
// OLED, so the slide transition keeps working); display() scales it 2.5x onto the top 320x160 of the
// screen (centred, black bands above and below). The whole screen is the touch interface: see the
// gesture recogniser below. Taps and swipes in the bottom band act as a Home button.
//
// Wiring: VCC 3V3, GND GND, LED 3V3, CS D8, RESET D2, DC D1, SDI(MOSI) D7, SCK D5, SDO(MISO) D6,
//         T_CLK D5, T_DIN D7, T_DO D6, T_CS D0. Buzzer D4.
#pragma once
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <XPT2046_Touchscreen.h>

// Same names as the SSD1306 library, so the rest of the sketch does not change
#define SSD1306_BLACK 0
#define SSD1306_WHITE 1
#define SSD1306_INVERSE 2
#define SSD1306_SWITCHCAPVCC 0x02

#define TFT_CS D8
#define TFT_DC D1
#define TFT_RST D2
#define TOUCH_CS D0

const uint8_t TFT_ROTATION = 1;  // landscape, 320 x 240 (3 = upside down)
const bool TOUCH_FLIP_X = false;
const bool TOUCH_FLIP_Y = false;
const int TOUCH_RAW_MIN = 300, TOUCH_RAW_MAX = 3800;
const int SWIPE_PX = 30;  // screen pixels of finger travel that count as a swipe step

// Touch gestures. Coordinates are in OS pixels (0..127 x 0..63); y >= 64 is the black band below the picture.
enum TouchGesture { TG_NONE = 0, TG_TAP, TG_HOLD, TG_HOMEHOLD, TG_SWIPE_UP, TG_SWIPE_DOWN, TG_SWIPE_LEFT, TG_SWIPE_RIGHT };
const int PIC_Y = 40;  // screen row where the picture starts (320 x 160 picture centred on 320 x 240)

class TftDisplay : public Adafruit_GFX {
 public:
  TftDisplay() : Adafruit_GFX(128, 64), tft(TFT_CS, TFT_DC, TFT_RST), ts(TOUCH_CS) {
    memset(buf, 0, sizeof(buf));
    memset(prev, 0, sizeof(prev));
  }

  bool begin(uint8_t = 0, uint8_t = 0) {
    tft.begin(40000000);
    tft.setRotation(TFT_ROTATION);
    tft.fillScreen(ILI9341_BLACK);
    ts.begin();
    ts.setRotation(TFT_ROTATION);
    tft.fillRoundRect(130, 222, 60, 5, 2, 0x7BEF);  // small home indicator: tap or swipe here = Home
    return true;
  }

  // One bit per pixel, SSD1306 page layout: byte = column, bit = row within a page of 8 rows
  void drawPixel(int16_t x, int16_t y, uint16_t c) override {
    if (x < 0 || y < 0 || x >= 128 || y >= 64) return;
    uint8_t* p = &buf[x + (y >> 3) * 128];
    uint8_t m = 1 << (y & 7);
    if (c == SSD1306_WHITE) *p |= m;
    else if (c == SSD1306_BLACK) *p &= ~m;
    else *p ^= m;
  }

  void clearDisplay() { memset(buf, 0, sizeof(buf)); }
  uint8_t* getBuffer() { return buf; }

  // Brightness setting: the OLED contrast value becomes the brightness of the white
  void setContrast(uint8_t v) {
    uint8_t level = 90 + (uint16_t)v * 165 / 255;
    uint16_t c = ((level & 0xF8) << 8) | ((level & 0xFC) << 3) | (level >> 3);
    if (c != fg) { fg = c; force = true; }
  }

  // Scale the changed 8-row bands of the picture onto the screen
  void display() {
    for (int b = 0; b < 8; b++) {
      uint8_t* s = buf + b * 128;
      uint8_t* o = prev + b * 128;
      if (!force && memcmp(s, o, 128) == 0) continue;
      memcpy(o, s, 128);
      tft.startWrite();
      tft.setAddrWindow(0, PIC_Y + b * 20, 320, 20);
      for (int r = 0; r < 8; r++) {
        uint8_t bit = 1 << r;
        uint16_t* q = line;
        for (int x = 0; x < 128; x++) {
          uint16_t c = (s[x] & bit) ? fg : 0;
          int w = (((x + 1) * 5) >> 1) - ((x * 5) >> 1);  // 2 or 3 pixels wide
          *q++ = c;
          *q++ = c;
          if (w == 3) *q++ = c;
        }
        int h = (((b * 8 + r + 1) * 5) >> 1) - (((b * 8 + r) * 5) >> 1);  // 2 or 3 rows tall
        for (int k = 0; k < h; k++) tft.writePixels(line, 320, true, false);
      }
      tft.endWrite();
    }
    force = false;
  }

  // ----- touch -----
  // Call often. Recognises tap, hold (0.6 s), long hold (1.5 s) and swipes, and queues them.
  // A swipe fires as soon as the finger passes SWIPE_PX. A vertical drag keeps sending
  // up/down scroll steps while the finger moves; a horizontal swipe fires once per touch.
  void pollTouch() {
    unsigned long now = millis();
    if (now - lastPoll < 12) return;
    lastPoll = now;
    int sx = 0, sy = 0;
    bool t = readTouch(sx, sy);
    anyTouch = t;
    if (t) {
      miss = 0;
      if (!down) {
        down = true;
        x0 = sx; y0 = sy; ly = sy; t0 = now;
        axis = 0; holdFired = false; homeFired = false;
        inPicture = (sy >= PIC_Y && sy < PIC_Y + 160);
      }
      if (axis == 0) {
        int dx = sx - x0, dy = sy - y0;
        if (!holdFired && abs(dx) >= SWIPE_PX && abs(dx) >= abs(dy)) {
          axis = 1;  // horizontal: right = back, left = second button
          push(dx > 0 ? TG_SWIPE_RIGHT : TG_SWIPE_LEFT, x0, y0);
        } else if (!holdFired && abs(dy) >= SWIPE_PX) {
          axis = 2;  // vertical drag: first scroll step now, more as the finger keeps moving
          push(dy > 0 ? TG_SWIPE_DOWN : TG_SWIPE_UP, x0, y0);
          ly = sy;
        } else if (!holdFired && now - t0 >= 600) {
          holdFired = true; push(TG_HOLD, x0, y0);
        } else if (!homeFired && now - t0 >= 1500) {
          homeFired = true; push(TG_HOMEHOLD, x0, y0);
        }
      } else if (axis == 2) {
        int dy = sy - ly;
        if (abs(dy) >= SWIPE_PX) {
          push(dy > 0 ? TG_SWIPE_DOWN : TG_SWIPE_UP, x0, ly);
          ly = sy;
        }
      }
    } else if (down && ++miss >= 3) {  // finger lifted (3 empty reads in a row, so jitter does not count)
      down = false;
      if (axis == 0 && !holdFired) push(TG_TAP, x0, y0);
    }
  }
  bool touchDown() const { return down && inPicture; }  // finger is on the picture right now
  bool touchAny() const { return anyTouch; }
  TouchGesture takeGesture(int& gx, int& gy) {
    if (qHead == qTail) return TG_NONE;
    TouchGesture g = qG[qTail];
    gx = qX[qTail];
    gy = qY[qTail];
    qTail = (qTail + 1) & 3;
    return g;
  }
  void clearGestures() { qHead = qTail = 0; }

 private:
  Adafruit_ILI9341 tft;
  XPT2046_Touchscreen ts;
  uint8_t buf[128 * 8];
  uint8_t prev[128 * 8];
  uint16_t line[320];
  uint16_t fg = 0xFFFF;
  bool force = true;
  bool anyTouch = false, down = false, holdFired = false, homeFired = false, inPicture = false;
  int x0 = 0, y0 = 0, ly = 0, axis = 0, miss = 0;
  unsigned long t0 = 0, lastPoll = 0;
  TouchGesture qG[4];
  int qX[4], qY[4];
  uint8_t qHead = 0, qTail = 0;

  // Queue a gesture; screen coordinates become OS pixels (2.5 screen pixels per OS pixel)
  void push(TouchGesture g, int sx, int sy) {
    uint8_t n = (qHead + 1) & 3;
    if (n == qTail) return;  // queue full: drop
    qG[qHead] = g;
    qX[qHead] = sx * 2 / 5;
    qY[qHead] = (sy - PIC_Y) * 2 / 5;
    qHead = n;
  }

  bool readTouch(int& sx, int& sy) {
    if (!ts.touched()) return false;
    TS_Point p = ts.getPoint();
    int x = constrain(map(p.x, TOUCH_RAW_MIN, TOUCH_RAW_MAX, 0, tft.width()), 0, tft.width() - 1);
    int y = constrain(map(p.y, TOUCH_RAW_MIN, TOUCH_RAW_MAX, 0, tft.height()), 0, tft.height() - 1);
    if (TOUCH_FLIP_X) x = tft.width() - 1 - x;
    if (TOUCH_FLIP_Y) y = tft.height() - 1 - y;
    sx = x;
    sy = y;
    return true;
  }
};
