// TFT display for xonraOS (build with -DXONRA_TFT). Replaces the SSD1306 OLED with a 2.8" ILI9341
// colour touchscreen. The OS still draws into a 128x64 one-bit picture (same page layout as the
// OLED, so the slide transition keeps working); display() scales it 2.5x across (320 px) and 3.5x
// down (224 px) onto the 320x240 screen. The 16 px strip at the bottom is the Home band: tap or
// swipe up there to go Home. The whole screen is the touch interface: see the gesture recogniser
// below.
//
// ESP8266 wiring (the ESP32-S3 wiring is in xonra_platform.h): VCC 3V3, GND GND, LED 3V3, CS D8, RESET D2, DC D1, SDI(MOSI) D7, SCK D5, SDO(MISO) D6,
//         T_CLK D5, T_DIN D7, T_DO D6, T_CS D0. Buzzer D4.
#pragma once
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <XPT2046_Touchscreen.h>
#include "xonra_platform.h"
#include "xonra_logo.h"  // real logo mark (4-bit greyscale, 112x101, flash-resident)

// Same names as the SSD1306 library, so the rest of the sketch does not change
#define SSD1306_BLACK 0
#define SSD1306_WHITE 1
#define SSD1306_INVERSE 2
#define SSD1306_SWITCHCAPVCC 0x02

const uint8_t TFT_ROTATION = 1;  // landscape, 320 x 240 (3 = upside down)
const bool TOUCH_FLIP_X = false;
const bool TOUCH_FLIP_Y = false;
const int TOUCH_RAW_MIN = 300, TOUCH_RAW_MAX = 3800;
const int SWIPE_PX = 30;  // screen pixels of finger travel that count as a swipe step
const int TAP_SLOP_PX = 12;  // finger drift allowed during a tap (also launcher drag start)

// Touch gestures. Coordinates are in OS pixels (0..127 x 0..63); y >= 64 is the black band below the picture.
enum TouchGesture { TG_NONE = 0, TG_TAP, TG_HOLD, TG_HOMEHOLD, TG_SWIPE_UP, TG_SWIPE_DOWN, TG_SWIPE_LEFT, TG_SWIPE_RIGHT };
const int PIC_Y = 0;    // screen row where the picture starts
const int PIC_H = 224;  // picture height: 64 OS rows x 3.5; the 16 px below are the Home band

class TftDisplay : public Adafruit_GFX {
 public:
  TftDisplay() : Adafruit_GFX(128, 64), tft(PIN_TFT_CS, PIN_TFT_DC, PIN_TFT_RST), ts(PIN_TOUCH_CS) {
    memset(buf, 0, sizeof(buf));
    memset(prev, 0, sizeof(prev));
  }

  bool begin(uint8_t = 0, uint8_t = 0) {
#if defined(ESP32)
    SPI.begin(PIN_TFT_SCK, PIN_TFT_MISO, PIN_TFT_MOSI);
#endif
    pinMode(PIN_TOUCH_CS, OUTPUT);
    digitalWrite(PIN_TOUCH_CS, HIGH);  // keep the touch chip off the shared bus while the screen starts
    tft.begin(40000000);
    tft.setRotation(TFT_ROTATION);
    tft.fillScreen(ILI9341_BLACK);
    ts.begin();
    ts.setRotation(TFT_ROTATION);
    tft.fillRoundRect(140, 230, 40, 4, 2, 0x7BEF);  // small home indicator: tap or swipe here = Home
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

  // Colour themes: the one-bit picture is drawn in fg on bg, with acc in accent regions; brightness scales all
  void setColors(uint16_t f, uint16_t b) {
    if (f != fgBase || b != bgBase) { fgBase = f; bgBase = b; applyColors(); }
  }
  // Accent colour + one rectangle (OS pixels) drawn in the accent colour instead of fg.
  // Rows 0..8 (the title bar) always use the accent colour.
  void setAccent(uint16_t a) {
    if (a != acBase) { acBase = a; applyColors(); }
  }
  void setAccentRect(int16_t x, int16_t y, int16_t w, int16_t h) { accX = x; accY = y; accW = w; accH = h; }
  void clearAccentRect() { accW = 0; accH = 0; }
  // Brightness setting: the OLED contrast value becomes the brightness of the picture
  void setContrast(uint8_t v) {
    bright = 40 + (uint16_t)v * 60 / 255;  // 40..100 %
    applyColors();
  }
  void setAnim(bool on) {
    if (on == animOn) return;
    animOn = on;
    if (!on && fadeN) { fg = tgtFg; bg = tgtBg; ac = tgtAc; fadeN = 0; force = true; }
  }
  void invalidate() { force = true; }
  // Direct full-colour drawing access (used by the Home launcher, which draws straight to the TFT)
  Adafruit_ILI9341& panel() { return tft; }
  uint16_t* scanline() { return line; }
  void markLauncher() { launcher = true; }
  // Display sleep for the launcher's power-off button (panel goes black; reset / power cycle wakes)
  void panelOff() {
    tft.sendCommand(ILI9341_DISPOFF);
    tft.sendCommand(ILI9341_SLPIN);
  }

  // Premium boot animation drawn straight onto the TFT: the xonraOS gem logo fades in while
  // glowing blue light bands along the top and bottom edges keep moving.
  void bootAnim(const char* ver) {
    (void)ver;
    tft.fillScreen(0);
    unsigned long t0 = millis();
    drawBootBands(0);
    static const uint8_t lvls[5] = { 60, 110, 170, 225, 255 };
    for (int i = 0; i < 5; i++) {
      delay(40);
      drawBootBands(millis() - t0);
      drawBootLogo(lvls[i]);
    }
    while (millis() - t0 < 2500) {
      delay(45);
      drawBootBands(millis() - t0);
    }
    tft.fillRect(0, PIC_H, 320, 240 - PIC_H, 0);  // restore the black Home band + indicator
    tft.fillRoundRect(140, 230, 40, 4, 2, 0x7BEF);
  }

  // Full-brightness colour wheel, hue in degrees (scaled by the brightness setting)
  uint16_t rainbow(int h) {
    h %= 360;
    if (h < 0) h += 360;
    int s = h / 60, f = (h % 60) * 255 / 60;
    uint8_t r = 0, g = 0, b = 0;
    switch (s) {
      case 0: r = 255; g = f; break;
      case 1: r = 255 - f; g = 255; break;
      case 2: g = 255; b = f; break;
      case 3: g = 255 - f; b = 255; break;
      case 4: r = f; b = 255; break;
      default: r = 255; b = 255 - f; break;
    }
    uint16_t c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    return scale565(c, bright);
  }

  // Scale the changed 8-row bands of the picture onto the screen
  void display() {
    if (launcher) {  // left the full-colour launcher: redo the Home band and repaint the picture
      launcher = false;
      tft.fillRect(0, PIC_H, 320, 240 - PIC_H, 0);
      tft.fillRoundRect(140, 230, 40, 4, 2, 0x7BEF);
      force = true;
    }
    if (fadeN) {  // colour crossfade: blend from the old palette to the new one
      fadeP++;
      fg = blend(fadeFg, tgtFg, fadeP, fadeN);
      bg = blend(fadeBg, tgtBg, fadeP, fadeN);
      ac = blend(fadeAc, tgtAc, fadeP, fadeN);
      if (fadeP >= fadeN) { fg = tgtFg; bg = tgtBg; ac = tgtAc; fadeN = 0; }
      force = true;
    }
    started = true;
    bool hasRect = (accW > 0 && accH > 0);
    for (int b = 0; b < 8; b++) {
      uint8_t* s = buf + b * 128;
      uint8_t* o = prev + b * 128;
      if (!force && memcmp(s, o, 128) == 0) continue;
      memcpy(o, s, 128);
      tft.startWrite();
      tft.setAddrWindow(0, PIC_Y + b * 28, 320, 28);
      for (int r = 0; r < 8; r++) {
        uint8_t bit = 1 << r;
        int y = b * 8 + r;
        bool titleRow = (y < 9);
        bool rectRow = hasRect && y >= accY && y < accY + accH;
        uint16_t* q = line;
        for (int x = 0; x < 128; x++) {
          uint16_t c = bg;
          if (s[x] & bit) {
            bool hit = titleRow || (rectRow && x >= accX && x < accX + accW);
            c = hit ? ac : fg;
          }
          int w = (((x + 1) * 5) >> 1) - ((x * 5) >> 1);  // 2 or 3 pixels wide
          *q++ = c;
          *q++ = c;
          if (w == 3) *q++ = c;
        }
        int h = (((b * 8 + r + 1) * 7) >> 1) - (((b * 8 + r) * 7) >> 1);  // 3 or 4 rows tall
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
      curSx = sx; curSy = sy;
      miss = 0;
      if (!down) {
        down = true;
        x0 = sx; y0 = sy; ly = sy; t0 = now;
        axis = 0; holdFired = false; homeFired = false; moved = false;
        inPicture = (sy < PIC_H);
      }
      if (abs(sx - x0) >= TAP_SLOP_PX || abs(sy - y0) >= TAP_SLOP_PX) moved = true;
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
      if (axis == 0 && !holdFired) { lastTapMoved = moved; push(TG_TAP, x0, y0); }
    }
  }
  bool touchDown() const { return down && inPicture; }  // finger is on the picture right now
  bool touchAny() const { return anyTouch; }
  // Latest finger position in screen pixels while pressed (used by the launcher drag-scroll)
  bool touchScreenPos(int& sx, int& sy) const {
    if (!down) return false;
    sx = curSx; sy = curSy;
    return true;
  }
  bool tapWasMoved() const { return lastTapMoved; }  // last tap actually slid across the screen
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
  uint16_t fg = 0xFFFF, bg = 0x0000, ac = 0xFFFF;
  uint16_t fgBase = 0xFFFF, bgBase = 0x0000, acBase = 0xFFFF;
  uint16_t tgtFg = 0xFFFF, tgtBg = 0x0000, tgtAc = 0xFFFF;
  uint16_t fadeFg = 0xFFFF, fadeBg = 0x0000, fadeAc = 0xFFFF;
  uint8_t bright = 100;
  uint8_t fadeP = 0, fadeN = 0;
  bool force = true, animOn = true, started = false, launcher = false;
  int16_t accX = 0, accY = 0, accW = 0, accH = 0;
  bool anyTouch = false, down = false, holdFired = false, homeFired = false, inPicture = false;
  int x0 = 0, y0 = 0, ly = 0, axis = 0, miss = 0, curSx = 0, curSy = 0;
  bool moved = false, lastTapMoved = false;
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
    qY[qHead] = sy < PIC_H ? sy * 2 / 7 : 64 + (sy - PIC_H);  // picture rows 0..63, Home band 64+
    qHead = n;
  }

  static uint16_t tint(uint16_t c, uint8_t lv) { return blend(0, c, lv, 255); }

  // Moving electric-blue light bands along the top and bottom edges of the boot screen
  void drawBootBands(unsigned long t) {
    const int BH = 44;
    static uint8_t sheen[320];
    uint16_t pal[32];
    for (int q = 0; q < 32; q++) {
      int r = (q * 4) >> 5;
      int g = (q * 30) >> 5;
      pal[q] = (uint16_t)((r << 11) | (g << 5) | q);
    }
    tft.startWrite();
    for (int band = 0; band < 2; band++) {
      int shift = (band == 0 ? 1 : -1) * (int)(t / 10) + (band ? 40 : 0);
      for (int x = 0; x < 320; x++) {
        int ph = (x + shift) & 255;
        int tri = ph < 128 ? ph : 255 - ph;  // triangular wave, slow travelling glow
        sheen[x] = 140 + (tri * 115 >> 7);
      }
      int bp = (int)((t / 18 + band * 37) & 127);
      int bt = bp < 64 ? bp : 127 - bp;
      int breathe = 205 + (bt * 50 >> 6);
      for (int i = 0; i < BH; i++) {
        int fall = (band == 0) ? (BH - 1 - i) : i;  // 0 at the inner edge, 43 at the screen edge
        int base = (fall * fall * 255) / ((BH - 1) * (BH - 1));
        base = (base * breathe) >> 8;
        uint16_t* lp = line;
        for (int x = 0; x < 320; x++) {
          int v = (base * sheen[x]) >> 8;  // 0..255
          *lp++ = pal[v >> 3];
        }
        tft.setAddrWindow(0, band == 0 ? i : 240 - BH + i, 320, 1);
        tft.writePixels(line, 320, true, false);
      }
    }
    tft.endWrite();
  }

  // The real xonraOS logo mark (rendered from the logo SVG, stored as 4-bit greyscale in flash)
  // followed by the bold italic "xonraos" wordmark. lv is the fade-in brightness (0..255).
  void drawBootLogo(uint8_t lv) {
    uint16_t pal[16];
    for (int q = 0; q < 16; q++) {
      int v = (q * lv * 17) >> 8;
      int r = v >> 3, g = v >> 2, b = v >> 3;
      pal[q] = (uint16_t)((r << 11) | (g << 5) | b);
    }
    const int lw = XONRA_LOGO_W;
    const uint8_t* p = XONRA_LOGO4;
    tft.startWrite();
    for (int y = 0; y < XONRA_LOGO_H; y++) {
      uint16_t* lp = line;
      for (int x = 0; x < lw; x += 2) {
        uint8_t b = pgm_read_byte(p++);
        *lp++ = pal[b >> 4];
        if (x + 1 < lw) *lp++ = pal[b & 15];
      }
      tft.setAddrWindow(XONRA_LOGO_X, XONRA_LOGO_Y + y, lw, 1);
      tft.writePixels(line, lw, true, false);
    }
    tft.endWrite();
    // Bold italic "xonraos" from a small custom 5x7 font
    static const uint8_t gl[6][7] = {
      { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 },  // x
      { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E },  // o
      { 0x10, 0x10, 0x16, 0x19, 0x11, 0x11, 0x11 },  // n
      { 0x10, 0x10, 0x16, 0x19, 0x10, 0x10, 0x10 },  // r
      { 0x0E, 0x01, 0x01, 0x0F, 0x11, 0x11, 0x0F },  // a
      { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E }   // s
    };
    static const uint8_t order[7] = { 0, 1, 2, 3, 4, 1, 5 };
    uint16_t wc = tint(0xC618, lv);
    int wx = 92;
    for (int k = 0; k < 7; k++) {
      for (int row = 0; row < 7; row++) {
        uint8_t bits = gl[order[k]][row];
        int slant = 6 - row;  // italic lean
        for (int col = 0; col < 5; col++) {
          if (bits & (1 << (4 - col)))
            tft.fillRect(wx + col * 3 + slant, 170 + row * 3, 4, 3, wc);
        }
      }
      wx += 19;
    }
  }

  void applyColors() {
    uint16_t nf = scale565(fgBase, bright);
    uint16_t nb = scale565(bgBase, bright);
    uint16_t na = scale565(acBase, bright);
    if (nf == tgtFg && nb == tgtBg && na == tgtAc) return;
    if (animOn && started) {  // crossfade from what is on screen now
      fadeFg = fg; fadeBg = bg; fadeAc = ac;
      fadeP = 0; fadeN = 6;
    } else {
      fg = fadeFg = nf; bg = fadeBg = nb; ac = fadeAc = na;
      fadeN = 0;
    }
    tgtFg = nf; tgtBg = nb; tgtAc = na;
    force = true;
  }

  static uint16_t blend(uint16_t a, uint16_t b, uint8_t p, uint8_t n) {
    int ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
    int br = (b >> 11) & 0x1F, bgc = (b >> 5) & 0x3F, bb = b & 0x1F;
    ar += (br - ar) * p / n; ag += (bgc - ag) * p / n; ab += (bb - ab) * p / n;
    return (ar << 11) | (ag << 5) | ab;
  }

  static uint16_t scale565(uint16_t c, uint8_t pct) {
    uint16_t r = ((c >> 11) & 0x1F) * pct / 100;
    uint16_t g = ((c >> 5) & 0x3F) * pct / 100;
    uint16_t b = (c & 0x1F) * pct / 100;
    return (r << 11) | (g << 5) | b;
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
