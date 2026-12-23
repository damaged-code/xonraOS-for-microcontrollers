// xonraOS: a phone-style OS on an ESP8266 (NodeMCU) + 0.96" OLED + 2 buttons.
//
// Wiring:
//   OLED   VCC -> 3V3, GND -> GND, SCL -> D1, SDA -> D2
//   Button D3 (main): one leg -> D3, diagonally opposite leg -> GND
//   Button D4 (second): one leg -> D4, diagonally opposite leg -> GND
//
// Home screen apps: Clock, Jump, Snake, Store (empty for now), Settings.
// Controls (main button D7):
//   Tap  = next / "do it" in games.   Hold 0.6 s (acts on release) = select / open.
//   Hold 1.5 s (a line fills along the top) = back to Home.
// Second button D6 (Settings > D6 button): Off, Home (always goes Home) or Back (previous / left / jump).
//
// Apps are loaded only while open: their memory (Snake's board, the phone-setup web server,
// the Wi-Fi scan list) is allocated when you open them and freed when you leave.
// Wi-Fi setup lives inside Settings. Wi-Fi name and password fall back to secrets.h.

#include "xonra_platform.h"  // pins and chip-specific calls (ESP8266 or ESP32-S3)
#include <DNSServer.h>
#include <EEPROM.h>
#include <time.h>
#include <math.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#ifdef XONRA_TFT
#include "tft_display.h"  // colour touchscreen build (see that file for the wiring)
#include <Fonts/FreeSans9pt7b.h>  // launcher app-label font
#else
#include <Adafruit_SSD1306.h>
#endif
#include <stddef.h>
extern "C" {
#include "elk.h"  // tiny JavaScript engine used for Store apps
}
#include "secrets.h"

// Firmware build number. Raise it for every release you publish (see tools/release-firmware.js).
const int FW_VERSION = 10;
const char* FW_VERSION_LABEL = "V2.0.8";

// STORE_URL (the app server that serves manifest.txt and apps/<id>.js) comes from secrets.h.

// Saudi Arabia, UTC+3, no summer time. (UAE/Oman would be "<+04>-4".)
const char* TIME_ZONE = "<+03>-3";

const int SCREEN_WIDTH = 128;
const int SCREEN_HEIGHT = 64;
const int FRAME_BYTES = SCREEN_WIDTH * SCREEN_HEIGHT / 8;
const uint8_t OLED_ADDR = 0x3C;
// Button, buzzer and display pins are in xonra_platform.h
#if defined(ESP32)
SET_LOOP_TASK_STACK_SIZE(16 * 1024);  // the JavaScript engine is recursive and needs more than the default 8 KB
#endif

const unsigned long DEBOUNCE_MS = 30;
const unsigned long LONG_PRESS_MS = 600;
const unsigned long HOME_PRESS_MS = 1500;  // hold this long to go back to Home
const unsigned long FRAME_MS = 40;         // 25 frames per second
const unsigned long TRANS_MS = 280;        // slide transition length

#ifdef XONRA_TFT
TftDisplay display;
#else
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
#endif

// ---------- Saved settings ----------
struct Prefs {
  uint32_t magic;
  uint8_t use24, bright, secs, anim, ctrl, sound, water, theme;  // ctrl: D6 button 0 off, 1 Home, 2 Back; water: water alert on/off; theme: TFT colour palette
};
const uint32_t PREFS_MAGIC = 0xC10C0007;
const char* CTRL_NAMES[3] = { "Off", "Home", "Back" };
Prefs prefs;

const uint8_t BRIGHT_LEVELS[3] = { 0x08, 0x7F, 0xFF };
const char* BRIGHT_NAMES[3] = { "Low", "Med", "High" };

struct HiScore { uint16_t magic; uint16_t best; };
const int HI_ADDR = 32;   // Jump best score
const int HI2_ADDR = 40;  // Snake best score
const uint16_t HI_MAGIC = 0xB357;
uint16_t gBest = 0, snBest = 0;

void savePrefs() {
  EEPROM.put(0, prefs);
  EEPROM.commit();
}

void saveBest(int addr, uint16_t v) {
  HiScore h = { HI_MAGIC, v };
  EEPROM.put(addr, h);
  EEPROM.commit();
}

// Wi-Fi network chosen in Settings (falls back to secrets.h when nothing is saved)
struct Creds { uint32_t magic; char ssid[33]; char pass[65]; };
const int NET_ADDR = 64;
const uint32_t NET_MAGIC = 0x57F1C0DE;
char curSsid[33];
char curPass[65];

void useDefaultCreds() {
  strlcpy(curSsid, WIFI_NAME, sizeof(curSsid));
  strlcpy(curPass, WIFI_PASSWORD, sizeof(curPass));
}

void loadCreds() {
  Creds c;
  EEPROM.get(NET_ADDR, c);
  if (c.magic == NET_MAGIC && c.ssid[0]) {
    c.ssid[32] = 0;
    c.pass[64] = 0;
    strlcpy(curSsid, c.ssid, sizeof(curSsid));
    strlcpy(curPass, c.pass, sizeof(curPass));
  } else {
    useDefaultCreds();
  }
}

void saveCreds(bool clearIt) {
  Creds c;
  memset(&c, 0, sizeof(c));
  if (!clearIt) {
    c.magic = NET_MAGIC;
    strlcpy(c.ssid, curSsid, sizeof(c.ssid));
    strlcpy(c.pass, curPass, sizeof(c.pass));
  }
  EEPROM.put(NET_ADDR, c);
  EEPROM.commit();
}

void loadPrefs() {
  EEPROM.begin(256);
  EEPROM.get(0, prefs);
  if (prefs.magic != PREFS_MAGIC) {
    prefs = { PREFS_MAGIC, 0, 2, 1, 1, 2, 1, 0, 0 };  // 12h, high, seconds on, animations on, D6 = Back, sound on
    savePrefs();
  }
  HiScore h;
  EEPROM.get(HI_ADDR, h);
  if (h.magic == HI_MAGIC) gBest = h.best;
  EEPROM.get(HI2_ADDR, h);
  if (h.magic == HI_MAGIC) snBest = h.best;
}

void applyBrightness() {
#ifdef XONRA_TFT
  display.setContrast(BRIGHT_LEVELS[prefs.bright % 3]);
#else
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command(BRIGHT_LEVELS[prefs.bright % 3]);
#endif
}

// ---------- State ----------
enum App { APP_HOME, APP_CLOCK, APP_GAME, APP_SNAKE, APP_STORE, APP_SETTINGS, APP_SCRIPT };
int app = APP_HOME;  // boots to the app selection screen

#ifdef XONRA_TFT
// ---------- Colour themes (colour touchscreen build) ----------
// The one-bit OS picture is drawn in the theme colour on its dark background, and every screen
// gets its own accent colour. Settings > Theme picks the palette.
extern bool waterAlarm;
const int THEME_COUNT = 20;
// The first 6 keep their old index so saved settings from earlier builds still show the same theme.
const uint16_t THEME_FG[THEME_COUNT] = {
  0xFFFF, 0x07FF, 0x07E0, 0xFD20, 0xF81F, 0x5D9F,  // Mono Cyan Green Amber Pink Blue
  0x8FF8, 0x6E9F, 0xFCEC, 0xC3FF, 0xFE8C, 0xFBED,  // Mint Ocean Sunset Violet Gold Coral
  0xBF5F, 0xB7EB, 0xD5FF, 0xFAFC, 0xFA6D, 0xFE14,  // Ice Lime Lavender Fuchsia Ruby Peach
  0x3FE2, 0xCEBC                                   // Neon Steel
};
const uint16_t THEME_BG[THEME_COUNT] = {
  0x0000, 0x000F, 0x0200, 0x2100, 0x2008, 0x0010,
  0x00C2, 0x08C5, 0x2861, 0x1845, 0x18C0, 0x2842,
  0x08A4, 0x1101, 0x1065, 0x2044, 0x2822, 0x28A2,
  0x0040, 0x08A3
};
const uint16_t THEME_ACC[THEME_COUNT] = {
  0xFFFF, 0xFFE0, 0xB7EB, 0xFFE0, 0xD5FF, 0x07FF,
  0xFFE0, 0xFFFF, 0xF81F, 0xFFE0, 0xFFFF, 0xFFE0,
  0xFFFF, 0xFFFF, 0xFFE0, 0x07FF, 0xFFE0, 0xFFFF,
  0x07FF, 0xFFE0
};
const char* THEME_NAMES[THEME_COUNT] = {
  "Mono", "Cyan", "Green", "Amber", "Pink", "Blue",
  "Mint", "Ocean", "Sunset", "Violet", "Gold", "Coral",
  "Ice", "Lime", "Lavender", "Fuchsia", "Ruby", "Peach",
  "Neon", "Steel"
};

void applyScreenColors() {
  uint8_t t = prefs.theme % THEME_COUNT;
  uint16_t f = THEME_FG[t], b = THEME_BG[t], a = THEME_ACC[t];
  if (waterAlarm) { f = 0xFFFF; b = 0xD000; a = 0xFFFF; }                    // red warning background
  else if (app == APP_STORE) { f = 0xFD20; b = 0x2100; a = 0xFFE0; }         // amber store + gold accent
  else if (app == APP_GAME || app == APP_SNAKE) { f = 0x07E0; b = 0x0200; a = 0x07FF; }  // green games + cyan accent
  else if (app == APP_SETTINGS) { f = 0x07FF; b = 0x000F; a = 0xFFE0; }     // cyan settings + gold accent
  display.setAnim(prefs.anim);
  display.setColors(f, b);
  display.setAccent(a);
}
#endif

// Apps installed from the Store (scripts in flash, /apps/<id>.js). First line: //Name|version|Short
const int MAX_INST = 8;
char instId[MAX_INST][14];
char instName[MAX_INST][12];
char instVer[MAX_INST][8];
char instShort[MAX_INST][6];
int instN = 0;
int scriptIdx = 0;  // which installed app is open

const int HOME_BUILTIN = 5;           // Clock, Jump, Snake, Store, Settings
#define HOME_N (HOME_BUILTIN + instN)  // apps on Home (4 tiles per page)
int homeSel = 0;                       // tile on Home (built-ins: app = homeSel + 1)
#ifdef XONRA_TFT
bool homeSelVisible = false;   // launcher focus ring appears only after button/swipe selection
bool launcherNeedFull = true;  // next launcher frame repaints the whole screen
#endif

// Settings app
#ifdef XONRA_TFT
const int SET_N = 11;  // Includes Storage/Memory, Water alert and Theme after Firmware
#else
const int SET_N = 10;  // Includes Storage/Memory and Water alert after Firmware
#endif
int setCursor = 0;
float setScroll = 0, setBar = 0;  // animated list scroll and highlight positions in pixels
bool inNet = false;   // inside Settings > Wi-Fi setup
bool inFw = false;    // inside Settings > Firmware
bool inMemory = false;  // inside Settings > Storage/Memory

// Wi-Fi setup state (the web server and scan list only exist while the portal is open)
enum NetState { N_MENU, N_SCAN, N_PORTAL, N_TRYING, N_OK };
int netState = N_MENU;
int netCursor = 0;
unsigned long netT = 0;
bool portalUp = false;
String netMsg;
char pendSsid[33], pendPass[65];
String* scanName = nullptr;
int* scanPct = nullptr;
int scanN = 0;
XWebServer* web = nullptr;
DNSServer* dnsSrv = nullptr;
const char* AP_NAME = "xonraOS-Setup";
const char* AP_PASS = "esp12345";

// Snake (32 x 13 grid of 4-pixel cells, edges wrap around). Buffers exist only while the app is open.
const int SN_COLS = 32, SN_ROWS = 13, SN_MAX = SN_COLS * SN_ROWS;
uint8_t* snX = nullptr;
uint8_t* snY = nullptr;
int snLen = 3, snDir = 0, snNext = 0, snScore = 0, snState = 0;
int foodX = 0, foodY = 0;
unsigned long snLast = 0, snOverAt = 0;

// Jump game
enum GameState { G_IDLE, G_RUN, G_OVER };
int gState = G_IDLE;
const int GROUND_Y = 58;
float gH = 0, gV = 0;  // player height above ground and vertical speed
float gX[2];
int gW[2], gHt[2];
bool gAct[2], gScored[2];
int gScore = 0, gGap = 0;
unsigned long gFrame = 0, gOverAt = 0;

// Button
bool pressed = false, lastReading = false, longDone = false;
unsigned long lastChange = 0, pressStart = 0;

// Animation
uint8_t lastFrame[FRAME_BYTES];
uint8_t newFrame[FRAME_BYTES];
bool transActive = false;
unsigned long transStart = 0;
int lastSec = -1;
unsigned long secStartMs = 0;
unsigned long lastDraw = 0;

const char* DAYS3[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
const char* MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

bool timeIsSet() { return time(nullptr) > 1700000000; }  // after Nov 2023

// Sound effect on the buzzer (non-blocking), respects Settings > Sound
void sfx(int freq, int ms) {
  if (prefs.sound) buzz(freq, ms);
}

// ---------- Drawing helpers ----------
// Smooth scrolling: move a value toward its target a bit each frame (snaps when animations are off)
float smoothTo(float cur, float target) {
  if (!prefs.anim) return target;
  cur += (target - cur) * 0.4f;
  if (fabsf(target - cur) < 0.4f) cur = target;
  return cur;
}

void centerText(const char* s, int y, int size) {
  display.setTextSize(size);
  int w = strlen(s) * 6 * size;
  display.setCursor((SCREEN_WIDTH - w) / 2, y);
  display.print(s);
}

void drawWifi(int x, int y) {
  if (WiFi.status() != WL_CONNECTED) {
    display.drawLine(x, y, x + 6, y + 7, SSD1306_WHITE);
    display.drawLine(x + 6, y, x, y + 7, SSD1306_WHITE);
    return;
  }
  long r = WiFi.RSSI();
  int lvl = r > -55 ? 4 : r > -65 ? 3 : r > -75 ? 2 : 1;
  for (int i = 0; i < 4; i++) {
    int h = 2 + i * 2;
    if (i < lvl) display.fillRect(x + i * 3, y + 8 - h, 2, h, SSD1306_WHITE);
    else display.drawPixel(x + i * 3, y + 7, SSD1306_WHITE);
  }
}

// ---------- Clock app: just a clock ----------
void drawConnecting() {
  display.setTextSize(1);
  int active = (millis() / 100) % 8;
  for (int i = 0; i < 8; i++) {
    float a = i * 0.7854f;
    int x = 64 + (int)(13 * sinf(a));
    int y = 18 - (int)(13 * cosf(a));
    if (i == active) display.fillCircle(x, y, 2, SSD1306_WHITE);
    else if (i == (active + 7) % 8) display.fillCircle(x, y, 1, SSD1306_WHITE);
    else display.drawPixel(x, y, SSD1306_WHITE);
  }
  if (WiFi.status() != WL_CONNECTED) {
    centerText("Connecting to", 40, 1);
    centerText(curSsid, 52, 1);
  } else {
    centerText("Connected!", 40, 1);
    centerText("Getting the time...", 52, 1);
  }
}

void drawClock(const tm& t) {
  drawWifi(0, 0);

  int hour = t.tm_hour;
  const char* ampm = "";
  if (!prefs.use24) {
    ampm = hour < 12 ? "AM" : "PM";
    hour = hour % 12;
    if (hour == 0) hour = 12;
  }
  char hm[8];
  if (prefs.use24) snprintf(hm, sizeof(hm), "%02d:%02d", hour, t.tm_min);
  else snprintf(hm, sizeof(hm), "%d:%02d", hour, t.tm_min);

  // Blinking colon (half a second on, half off) when animations are on
  unsigned long frac = millis() - secStartMs;
  if (prefs.anim && frac >= 500) {
    char* c = strchr(hm, ':');
    if (c) *c = ' ';
  }

  int w = strlen(hm) * 18;
  display.setTextSize(3);
  if (prefs.secs) {
    display.setCursor(94 - w, 20);
    display.print(hm);
    char ss[3];
    snprintf(ss, sizeof(ss), "%02d", t.tm_sec);
    display.setTextSize(2);
    display.setCursor(100, 20);
    display.print(ss);
    if (!prefs.use24) {
      display.setTextSize(1);
      display.setCursor(104, 40);
      display.print(ampm);
    }
  } else {
    int total = w + (prefs.use24 ? 0 : 16);
    int x = (SCREEN_WIDTH - total) / 2;
    display.setCursor(x, 20);
    display.print(hm);
    if (!prefs.use24) {
      display.setTextSize(1);
      display.setCursor(x + w + 4, 36);
      display.print(ampm);
    }
  }

  // Short date line and a smooth seconds bar
  char dl[20];
  snprintf(dl, sizeof(dl), "%s %d %s", DAYS3[t.tm_wday], t.tm_mday, MONTHS[t.tm_mon]);
  centerText(dl, 48, 1);
  if (frac > 999) frac = 999;
  int bar = (int)((t.tm_sec * 1000UL + (prefs.anim ? frac : 0)) * SCREEN_WIDTH / 60000UL);
#ifdef XONRA_TFT
  display.setAccentRect(0, 60, SCREEN_WIDTH, 4);  // seconds bar in the accent colour
#endif
  display.drawFastHLine(0, 61, SCREEN_WIDTH, SSD1306_WHITE);
  display.fillRect(0, 60, bar, 3, SSD1306_WHITE);
}

// ---------- Installed apps (scripts stored in flash) ----------
void parseHeader(const String& line, int slot) {  // "//Name|ver|Short"
  String s = line;
  if (s.startsWith("//")) s = s.substring(2);
  s.trim();
  int a = s.indexOf('|');
  String name = a < 0 ? s : s.substring(0, a);
  String rest = a < 0 ? "" : s.substring(a + 1);
  int b = rest.indexOf('|');
  String ver = b < 0 ? rest : rest.substring(0, b);
  String shortName = b < 0 ? "" : rest.substring(b + 1);
  if (shortName.length() == 0) shortName = name;
  strlcpy(instName[slot], name.c_str(), sizeof(instName[slot]));
  strlcpy(instVer[slot], ver.c_str(), sizeof(instVer[slot]));
  strlcpy(instShort[slot], shortName.c_str(), sizeof(instShort[slot]));
}

void refreshInstalled() {
  instN = 0;
#if defined(ESP32)
  File dir = LittleFS.open("/apps");
  while (dir && instN < MAX_INST) {
    File f = dir.openNextFile();
    if (!f) break;
    String fn = f.name();
    if (!fn.endsWith(".js")) continue;
#else
  Dir d = LittleFS.openDir("/apps");
  while (d.next() && instN < MAX_INST) {
    String fn = d.fileName();
    if (!fn.endsWith(".js")) continue;
    File f = d.openFile("r");
    if (!f) continue;
#endif
    String first = f.readStringUntil('\n');
    f.close();
    strlcpy(instId[instN], fn.substring(0, fn.length() - 3).c_str(), sizeof(instId[instN]));
    parseHeader(first, instN);
    instN++;
  }
  if (homeSel >= HOME_N) homeSel = HOME_N - 1;
}

int findInstalled(const char* id) {
  for (int i = 0; i < instN; i++)
    if (strcmp(instId[i], id) == 0) return i;
  return -1;
}

bool httpGetText(const String& url, String& out, size_t maxLen) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClient c;
  HTTPClient h;
  h.setTimeout(5000);
  h.useHTTP10(true);
  if (!h.begin(c, url)) return false;
  int code = h.GET();
  bool ok = false;
  if (code == 200) {
    int len = h.getSize();
    if (len < 0 || (size_t)len <= maxLen) {
      out = h.getString();
      ok = out.length() <= maxLen;
    }
  }
  h.end();
  return ok;
}

// ---------- Store app (downloads apps from your app server) ----------
void goHome();
enum StoreState { ST_FETCH, ST_LIST, ST_BUSY, ST_ERR };
enum StoreLevel { SL_CAT, SL_APP, SL_DETAIL };
const int ST_MAX = 24;
const int ST_CAT_N = 5;
const char* ST_CATS[ST_CAT_N] = { "Tools", "Games", "Timers", "Sound", "Other" };
int stState = ST_FETCH, stLevel = SL_CAT, stSel = 0, stCategory = 0, stCur = 0, stN = 0;
unsigned long stReq = 0, stMsgAt = 0;
char stId[ST_MAX][14], stName[ST_MAX][12], stVer[ST_MAX][8];
uint8_t stCat[ST_MAX];
String stMsg, stDesc;
bool stDescPending = false;

int storeCatIndex(String name) {
  name.trim();
  for (int i = 0; i < ST_CAT_N - 1; i++) if (name.equalsIgnoreCase(ST_CATS[i])) return i;
  return ST_CAT_N - 1;
}

int storeCount(int cat) {
  int n = 0;
  for (int i = 0; i < stN; i++) if (stCat[i] == cat) n++;
  return n;
}

int storeCategoryAt(int pos) {
  for (int c = 0; c < ST_CAT_N; c++) if (storeCount(c) && pos-- == 0) return c;
  return -1;
}

int storeAppAt(int pos) {
  for (int i = 0; i < stN; i++) if (stCat[i] == stCategory && pos-- == 0) return i;
  return -1;
}

int storeChoices() {
  if (stLevel == SL_DETAIL) return 0;
  if (stLevel == SL_APP) return storeCount(stCategory);
  int n = 0;
  for (int c = 0; c < ST_CAT_N; c++) if (storeCount(c)) n++;
  return n;
}

void storeOpen() {
  stState = ST_FETCH;
  stLevel = SL_CAT;
  stSel = stCur = stCategory = stN = 0;
  stReq = millis();
  stMsg = stDesc = "";
  stDescPending = false;
}

void storeFetch() {
  String body;
  if (!httpGetText(String(STORE_URL) + "/manifest.txt", body, 2000)) { stState = ST_ERR; return; }
  stN = 0;
  int pos = 0;
  while (pos < (int)body.length() && stN < ST_MAX) {
    int e = body.indexOf('\n', pos);
    if (e < 0) e = body.length();
    String row = body.substring(pos, e);
    pos = e + 1;
    row.trim();
    int a = row.indexOf('|'), b = row.indexOf('|', a + 1);
    if (a <= 0 || b < 0) continue;
    int c = row.indexOf('|', b + 1);
    strlcpy(stId[stN], row.substring(0, a).c_str(), sizeof(stId[stN]));
    strlcpy(stName[stN], row.substring(a + 1, b).c_str(), sizeof(stName[stN]));
    strlcpy(stVer[stN], row.substring(b + 1, c < 0 ? row.length() : c).c_str(), sizeof(stVer[stN]));
    stCat[stN] = c < 0 ? ST_CAT_N - 1 : storeCatIndex(row.substring(c + 1));
    stN++;
  }
  stSel = 0;
  stLevel = SL_CAT;
  stState = ST_LIST;
}

void storeNext() {
  if (stState == ST_ERR) { storeOpen(); return; }
  int n = storeChoices();
  if (stState == ST_LIST && n) stSel = (stSel + 1) % n;
}

void storeSelect() {
  if (stState == ST_ERR) { storeOpen(); return; }
  if (stState != ST_LIST || !stN) return;
  stMsg = "";
  if (stLevel == SL_CAT) {
    stCategory = storeCategoryAt(stSel);
    if (stCategory < 0) return;
    stSel = 0;
    stLevel = SL_APP;
  } else if (stLevel == SL_APP) {
    stCur = storeAppAt(stSel);
    if (stCur < 0) return;
    stLevel = SL_DETAIL;
    stDesc = "Loading...";
    stDescPending = true;
    stReq = millis();
  } else {
    stState = ST_BUSY;
    stReq = millis();
  }
}

bool storeBack() {
  if (stState != ST_LIST || stLevel == SL_CAT) return false;
  stMsg = "";
  stDescPending = false;
  if (stLevel == SL_DETAIL) {
    stLevel = SL_APP;  // stSel still identifies the app we opened
    stDesc = "";
  } else {
    stLevel = SL_CAT;
    stSel = 0;
    for (int c = 0; c < stCategory; c++) if (storeCount(c)) stSel++;
  }
  return true;
}

void storePrevious() {
  if (stState == ST_ERR) { storeOpen(); return; }
  if (stState != ST_LIST) return;
  if (stLevel == SL_DETAIL) { storeBack(); return; }
  int n = storeChoices();
  if (n) stSel = (stSel + n - 1) % n;
}

void storeFetchDesc() {
  stDescPending = false;
  stDesc = "";
  String body;
  if (httpGetText(String(STORE_URL) + "/apps/" + stId[stCur] + ".js", body, 9000)) {
    int pos = body.indexOf('\n') + 1;
    while (pos > 0 && pos < (int)body.length() && stDesc.length() < 48) {
      int e = body.indexOf('\n', pos);
      if (e < 0) e = body.length();
      String row = body.substring(pos, e);
      pos = e + 1;
      row.trim();
      if (!row.startsWith("//")) break;
      row = row.substring(2);
      row.trim();
      if (!row.length()) break;
      if (stDesc.length()) stDesc += " ";
      stDesc += row;
    }
  }
  if (!stDesc.length()) stDesc = "No description";
  if (stDesc.length() > 48) stDesc = stDesc.substring(0, 45) + "...";
}

void storeAct() {
  int idx = findInstalled(stId[stCur]);
  String path = String("/apps/") + stId[stCur] + ".js";
  if (idx >= 0 && strcmp(instVer[idx], stVer[stCur]) == 0) {
    if (LittleFS.remove(path)) {
      LittleFS.remove(String("/d_") + stId[stCur] + ".txt");
      refreshInstalled();
      stMsg = "Removed";
    } else stMsg = "Remove failed";
  } else if (idx < 0 && instN >= MAX_INST) {
    stMsg = "8 apps: remove one";
  } else {
    String body;
    if (!httpGetText(String(STORE_URL) + "/apps/" + stId[stCur] + ".js", body, 9000) || !body.startsWith("//")) {
      stMsg = "Download failed";
    } else {
      // Stage the download so a failed write does not destroy an installed app.
      File f = LittleFS.open("/store.tmp", "w");
      if (!f) stMsg = "Flash full?";
      else {
        size_t written = f.print(body);
        f.close();
        if (written == body.length() && LittleFS.rename("/store.tmp", path)) {
          refreshInstalled();
          stMsg = "Installed";
        } else {
          LittleFS.remove("/store.tmp");
          stMsg = "Install failed";
        }
      }
    }
  }
  stMsgAt = millis();
  stState = ST_LIST;
}

void updateStore() {
  if (app != APP_STORE || transActive || millis() - stReq < 150) return;
  if (stState == ST_FETCH) storeFetch();
  else if (stState == ST_BUSY) storeAct();
  else if (stLevel == SL_DETAIL && stDescPending) storeFetchDesc();
}

void storeIcon(int x, int y, int cat, uint16_t ink) {
  if (cat == 1) {  // gamepad
    display.drawRoundRect(x, y + 2, 11, 7, 2, ink);
    display.drawLine(x + 2, y + 5, x + 4, y + 5, ink);
    display.drawLine(x + 3, y + 4, x + 3, y + 6, ink);
    display.drawPixel(x + 7, y + 4, ink); display.drawPixel(x + 8, y + 6, ink);
  } else if (cat == 0) {  // wrench
    display.drawCircle(x + 7, y + 3, 3, ink);
    display.drawLine(x + 5, y + 5, x + 1, y + 9, ink);
    display.drawLine(x + 6, y + 6, x + 2, y + 10, ink);
  } else if (cat == 2) {
    display.drawCircle(x + 5, y + 6, 4, ink);
    display.drawLine(x + 5, y + 6, x + 5, y + 3, ink);
    display.drawLine(x + 3, y, x + 7, y, ink);
  } else if (cat == 3) {
    display.drawLine(x + 7, y + 1, x + 7, y + 8, ink);
    display.drawLine(x + 7, y + 1, x + 10, y + 3, ink);
    display.fillCircle(x + 5, y + 8, 2, ink);
  } else {
    for (int i = 0; i < 4; i++) display.drawRect(x + (i % 2) * 6, y + (i / 2) * 6, 4, 4, ink);
  }
}

void storeText(const char* text, int x, int y, int limit) {
  display.setCursor(x, y);
  int n = strlen(text);
  for (int i = 0; i < n && i < limit; i++) display.print(i == limit - 1 && n > limit ? '.' : text[i]);
}

void drawStore() {
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setTextWrap(false);
  String crumb = "appstore";
  if (stLevel != SL_CAT) crumb += String(">") + ST_CATS[stCategory];
  // Full app name lives below; shortened path fits the OLED's 21 characters.
  if (stLevel == SL_DETAIL) crumb = String("store>") + ST_CATS[stCategory] + ">" + stName[stCur];
  storeText(crumb.c_str(), 0, 0, 21);
  if (stState == ST_FETCH) centerText("Loading...", 28, 1);
  else if (stState == ST_BUSY) centerText("Working...", 28, 1);
  else if (stState == ST_ERR) {
    centerText("Can't reach server", 20, 1);
    centerText("Check Wi-Fi", 32, 1);
    centerText("Tap: retry", 55, 1);
  } else if (!stN) centerText("No apps yet", 28, 1);
  else if (stLevel != SL_DETAIL) {
    int n = storeChoices(), first = (stSel / 4) * 4;
    for (int i = first; i < n && i < first + 4; i++) {
      int x = ((i - first) % 2) * 65, y = 14 + ((i - first) / 2) * 19;
      bool selected = i == stSel;
      uint16_t ink = selected ? SSD1306_BLACK : SSD1306_WHITE;
#ifdef XONRA_TFT
      if (selected) display.setAccentRect(x, y, 63, 17);  // selected tile in the accent colour
#endif
      if (selected) display.fillRoundRect(x, y, 63, 17, 2, SSD1306_WHITE);
      else display.drawRoundRect(x, y, 63, 17, 2, SSD1306_WHITE);
      int item = stLevel == SL_CAT ? storeCategoryAt(i) : storeAppAt(i);
      int cat = stLevel == SL_CAT ? item : stCat[item];
      storeIcon(x + 3, y + 3, cat, ink);
      display.setTextColor(ink);
      storeText(stLevel == SL_CAT ? ST_CATS[item] : stName[item], x + 17, y + 5, 7);
    }
    display.setTextColor(SSD1306_WHITE);
    char footer[22];
#ifdef XONRA_TFT
    snprintf(footer, sizeof(footer), "Tap:open         %d/%d", stSel / 4 + 1, (n + 3) / 4);
#else
    snprintf(footer, sizeof(footer), "Hold:open        %d/%d", stSel / 4 + 1, (n + 3) / 4);
#endif
    storeText(footer, 0, 55, 21);
  } else {
    int idx = findInstalled(stId[stCur]);
    const char* action = idx < 0 ? "get" : (strcmp(instVer[idx], stVer[stCur]) == 0 ? "remove" : "update");
    storeIcon(0, 13, stCat[stCur], SSD1306_WHITE);
    storeText(stName[stCur], 15, 15, 11);
    int w = strlen(action) * 6 + 6;
    display.drawRoundRect(128 - w, 12, w, 13, 2, SSD1306_WHITE);
    storeText(action, 131 - w, 15, 6);
    // Three bounded lines leave room for the supplied screenshot/artwork later.
    int pos = 0;
    for (int line = 0; line < 3; line++) {
      int end = min(pos + 16, (int)stDesc.length());
      if (line < 2 && end < (int)stDesc.length() && stDesc[end] != ' ') {
        int space = end;
        while (space > pos && stDesc[space] != ' ') space--;
        if (space > pos) end = space;
      }
      String part = stDesc.substring(pos, end);
      if (line == 2 && end < (int)stDesc.length()) part = part.substring(0, 13) + "...";
      storeText(part.c_str(), 0, 29 + line * 8, 16);
      pos = end;
      while (pos < (int)stDesc.length() && stDesc[pos] == ' ') pos++;
    }
    display.drawRect(101, 29, 27, 23, SSD1306_WHITE);
    display.drawCircle(108, 35, 2, SSD1306_WHITE);
    display.drawLine(103, 49, 112, 40, SSD1306_WHITE);
    display.drawLine(112, 40, 118, 46, SSD1306_WHITE);
    display.drawLine(118, 46, 123, 41, SSD1306_WHITE);
    display.drawLine(123, 41, 125, 49, SSD1306_WHITE);
    // Outline stars mean unrated; there is no ratings service in the catalog.
    for (int s = 0; s < 5; s++) {
      int x = s * 7;
      display.drawLine(x + 3, 55, x + 4, 57, SSD1306_WHITE);
      display.drawLine(x + 4, 57, x + 6, 57, SSD1306_WHITE);
      display.drawLine(x + 6, 57, x + 4, 59, SSD1306_WHITE);
      display.drawLine(x + 4, 59, x + 5, 61, SSD1306_WHITE);
      display.drawLine(x + 5, 61, x + 3, 60, SSD1306_WHITE);
      display.drawLine(x + 3, 60, x + 1, 61, SSD1306_WHITE);
      display.drawLine(x + 1, 61, x + 2, 59, SSD1306_WHITE);
      display.drawLine(x + 2, 59, x, 57, SSD1306_WHITE);
      display.drawLine(x, 57, x + 2, 57, SSD1306_WHITE);
      display.drawLine(x + 2, 57, x + 3, 55, SSD1306_WHITE);
    }
#ifdef XONRA_TFT
    String hint = String("Tap:") + action;
#else
    String hint = String("Hold:") + action;
#endif
    storeText(hint.c_str(), 128 - hint.length() * 6, 55, 15);
  }
  if (stMsg.length() && millis() - stMsgAt < 2500) {
    display.fillRect(0, 54, 128, 10, SSD1306_BLACK);
    centerText(stMsg.c_str(), 55, 1);
  }
  display.setTextWrap(true);
}


// ---------- Script apps (Elk JavaScript) ----------
// An app defines any of: draw() each frame, tap() (main button), hold() (main button held),
// prev() (D6 button). It can draw and use the functions registered in scriptLoad().
const size_t JS_HEAP = 12000;
char* jsHeap = nullptr;
struct js* jsEng = nullptr;
String jsErr;
bool scriptExitReq = false;

static char rbuf[4][160];
static int rbi = 0;
static char* nextBuf() { rbi = (rbi + 1) & 3; rbuf[rbi][0] = 0; return rbuf[rbi]; }
static char httpBuf[1000];

static void n_text(int x, int y, int sz, char* s) { display.setTextSize(sz < 1 ? 1 : sz); display.setCursor(x, y); display.print(s); }
static void n_ctext(int y, int sz, char* s) { centerText(s, y, sz < 1 ? 1 : sz); }
static void n_rect(int x, int y, int w, int h, int fill) { if (fill) display.fillRect(x, y, w, h, SSD1306_WHITE); else display.drawRect(x, y, w, h, SSD1306_WHITE); }
static void n_line(int a, int b, int c, int d) { display.drawLine(a, b, c, d, SSD1306_WHITE); }
static void n_dot(int x, int y) { display.drawPixel(x, y, SSD1306_WHITE); }
static void n_circle(int x, int y, int r, int fill) { if (fill) display.fillCircle(x, y, r, SSD1306_WHITE); else display.drawCircle(x, y, r, SSD1306_WHITE); }
static const char* n_str(int v) { char* b = nextBuf(); snprintf(b, 160, "%d", v); return b; }
static int n_num(char* s) { return atoi(s); }
static int n_find(char* s, char* t) { char* p = strstr(s, t); return p ? (int)(p - s) : -1; }
static const char* n_sub(char* s, int i, int n) {
  char* b = nextBuf();
  int len = strlen(s);
  if (i < 0) i = 0;
  if (i > len) i = len;
  if (n > len - i) n = len - i;
  if (n > 159) n = 159;
  if (n < 0) n = 0;
  memcpy(b, s + i, n);
  b[n] = 0;
  return b;
}
static int n_div(int a, int b) { return b ? a / b : 0; }
static int n_mod(int a, int b) { return b ? a % b : 0; }
static int n_ms() { return (int)(millis() & 0x3FFFFFFF); }
static int n_timeok() { return timeIsSet() ? 1 : 0; }
static int n_hour() { time_t n = time(nullptr); tm t; localtime_r(&n, &t); return t.tm_hour; }
static int n_minute() { time_t n = time(nullptr); tm t; localtime_r(&n, &t); return t.tm_min; }
static int n_second() { time_t n = time(nullptr); tm t; localtime_r(&n, &t); return t.tm_sec; }
static int n_wifi() { return WiFi.status() == WL_CONNECTED ? 1 : 0; }
static void n_exit() { scriptExitReq = true; buzzOff(); }
static void n_clear(int x, int y, int w, int h) { display.fillRect(x, y, w, h, SSD1306_BLACK); }
static int n_lines(char* s) {  // how many text lines size-1 text takes (21 columns, \n breaks)
  int lines = 1, col = 0;
  for (; *s; s++) {
    if (*s == '\n') { lines++; col = 0; }
    else if (*s != '\r') { if (++col > 21) { lines++; col = 1; } }
  }
  return lines;
}
static const char* n_server() { return STORE_URL; }  // base URL of the app server, e.g. for http(server() + '/data.txt')
static int n_knob() { return analogRead(PIN_ANALOG); }  // potentiometer on the analog pin: 0..1023
static void n_beep(int freq, int dur) {  // non-blocking tone; freq 0 = silence
  if (freq <= 0) { buzzOff(); return; }
  if (dur < 1) dur = 1;
  if (dur > 5000) dur = 5000;
  sfx(freq, dur);
}
static const char* n_http(char* url) {
  httpBuf[0] = 0;
  String body;
  if (httpGetText(String(url), body, 4000)) strlcpy(httpBuf, body.c_str(), sizeof(httpBuf));
  return httpBuf;
}
static String dataPath() { return String("/d_") + instId[scriptIdx] + ".txt"; }
static void n_save(char* s) { File f = LittleFS.open(dataPath(), "w"); if (f) { f.print(s); f.close(); } }
static const char* n_load() {
  char* b = nextBuf();
  File f = LittleFS.open(dataPath(), "r");
  if (f) { size_t n = f.readBytes(b, 159); b[n] = 0; f.close(); }
  return b;
}

static void reg(const char* name, uintptr_t fn, const char* sig) { js_set(jsEng, js_glob(jsEng), name, js_import(jsEng, fn, sig)); }

void scriptUnload() {
  jsEng = nullptr;
  free(jsHeap);
  jsHeap = nullptr;
}

void scriptLoad() {
  scriptUnload();
  jsErr = "";
  scriptExitReq = false;
  if (scriptIdx >= instN) { jsErr = "App missing"; return; }
  File f = LittleFS.open(String("/apps/") + instId[scriptIdx] + ".js", "r");
  if (!f) { jsErr = "Can't open app"; return; }
  String code = f.readString();
  f.close();
  jsHeap = (char*)malloc(JS_HEAP);
  if (!jsHeap) { jsErr = "Out of memory"; return; }
  jsEng = js_create(jsHeap, JS_HEAP);
  if (!jsEng) { jsErr = "Engine failed"; scriptUnload(); return; }
  reg("text", (uintptr_t)n_text, "viiis");
  reg("ctext", (uintptr_t)n_ctext, "viis");
  reg("rect", (uintptr_t)n_rect, "viiiii");
  reg("line", (uintptr_t)n_line, "viiii");
  reg("dot", (uintptr_t)n_dot, "vii");
  reg("circle", (uintptr_t)n_circle, "viiii");
  reg("str", (uintptr_t)n_str, "si");
  reg("num", (uintptr_t)n_num, "is");
  reg("find", (uintptr_t)n_find, "iss");
  reg("sub", (uintptr_t)n_sub, "ssii");
  reg("div", (uintptr_t)n_div, "iii");
  reg("mod", (uintptr_t)n_mod, "iii");
  reg("ms", (uintptr_t)n_ms, "i");
  reg("timeok", (uintptr_t)n_timeok, "i");
  reg("hour", (uintptr_t)n_hour, "i");
  reg("minute", (uintptr_t)n_minute, "i");
  reg("second", (uintptr_t)n_second, "i");
  reg("wifi", (uintptr_t)n_wifi, "i");
  reg("http", (uintptr_t)n_http, "ss");
  reg("save", (uintptr_t)n_save, "vs");
  reg("load", (uintptr_t)n_load, "s");
  reg("exit", (uintptr_t)n_exit, "v");
  reg("beep", (uintptr_t)n_beep, "vii");
  reg("knob", (uintptr_t)n_knob, "i");
  reg("clear", (uintptr_t)n_clear, "viiii");
  reg("lines", (uintptr_t)n_lines, "is");
  reg("server", (uintptr_t)n_server, "s");
  jsval_t r = js_eval(jsEng, code.c_str(), ~0);
  const char* s = js_str(jsEng, r);
  if (strncmp(s, "ERROR", 5) == 0) jsErr = s;
}

void scriptEvent(const char* call) {  // missing handlers just give an ignored error
  if (jsEng) js_eval(jsEng, call, ~0);
}

void drawScript() {
  display.setTextSize(1);
  if (!jsEng) {
    centerText("App failed", 20, 1);
    centerText(jsErr.c_str(), 34, 1);
    return;
  }
  jsval_t r = js_eval(jsEng, "draw();", ~0);
  const char* s = js_str(jsEng, r);
  if (strncmp(s, "ERROR", 5) == 0) {
    display.setTextSize(1);
    display.setCursor(0, 56);
    display.print(s);
  }
  if (jsErr.length()) { display.setTextSize(1); display.setCursor(0, 56); display.print(jsErr.c_str()); }
}

// ---------- Jump game (tap to jump over the cacti) ----------
void gameReset() {
  gH = 0; gV = 0; gScore = 0; gFrame = 0; gGap = 0;
  for (int i = 0; i < 2; i++) gAct[i] = false;
}

void gameTap() {
  if (gState == G_IDLE) {
    gameReset();
    gState = G_RUN;
    gV = 5.5f;
    sfx(1200, 30);
  } else if (gState == G_RUN) {
    if (gH <= 0.5f) { gV = 5.5f; sfx(1200, 30); }
  } else if (millis() - gOverAt > 700) {  // game over: tap to retry (short delay avoids accidents)
    gameReset();
    gState = G_RUN;
  }
}

void stepGame() {
  if (gState != G_RUN) return;
  gFrame++;
  if (gH > 0 || gV > 0) {
    gH += gV;
    gV -= 0.55f;
    if (gH <= 0) { gH = 0; gV = 0; }
  }
  float speed = 2.6f + gScore * 0.12f;
  if (speed > 4.8f) speed = 4.8f;

  float lastX = -100;
  for (int i = 0; i < 2; i++) {
    if (!gAct[i]) continue;
    gX[i] -= speed;
    if (!gScored[i] && gX[i] + gW[i] < 12) { gScored[i] = true; gScore++; }
    if (gX[i] + gW[i] < 0) gAct[i] = false;
    else if (gX[i] > lastX) lastX = gX[i];
  }
  if (lastX < 128 - gGap) {
    for (int i = 0; i < 2; i++) {
      if (gAct[i]) continue;
      gX[i] = 128;
      gW[i] = random(5, 10);
      gHt[i] = random(8, 17);
      gAct[i] = true;
      gScored[i] = false;
      gGap = random(55, 110) + (int)(speed * 10);
      break;
    }
  }

  // Collision: player is a box about x 13..19, obstacles are boxes standing on the ground
  int bottom = GROUND_Y - (int)gH;
  for (int i = 0; i < 2; i++) {
    if (!gAct[i]) continue;
    if (19 > gX[i] && 13 < gX[i] + gW[i] && bottom > GROUND_Y - gHt[i] + 1) {
      gState = G_OVER;
      gOverAt = millis();
      if (gScore > gBest) { gBest = gScore; saveBest(HI_ADDR, gBest); }
      sfx(180, 300);
      return;
    }
  }
}

void drawGame() {
  display.setTextSize(1);
  char b[16];
  snprintf(b, sizeof(b), "Score %d", gScore);
  display.setCursor(0, 0);
  display.print(b);
  snprintf(b, sizeof(b), "Best %u", gBest);
  display.setCursor(SCREEN_WIDTH - strlen(b) * 6, 0);
  display.print(b);

  display.drawFastHLine(0, GROUND_Y + 1, SCREEN_WIDTH, SSD1306_WHITE);
  for (int i = 0; i < 6; i++) {  // scrolling ground specks
    int x = (i * 23 - (int)(gFrame * 3)) % 128;
    if (x < 0) x += 128;
    display.drawPixel(x, GROUND_Y + 4, SSD1306_WHITE);
  }
  for (int i = 0; i < 2; i++)
    if (gAct[i]) display.fillRoundRect((int)gX[i], GROUND_Y - gHt[i], gW[i], gHt[i], 2, SSD1306_WHITE);

  int top = GROUND_Y - (int)gH - 10;  // little runner with an eye and moving legs
  display.fillRect(12, top, 8, 7, SSD1306_WHITE);
  display.drawPixel(17, top + 2, SSD1306_BLACK);
  if (gH > 0 || gState != G_RUN) {
    display.fillRect(13, top + 7, 2, 3, SSD1306_WHITE);
    display.fillRect(17, top + 7, 2, 3, SSD1306_WHITE);
  } else {
    display.fillRect((gFrame / 3) % 2 ? 13 : 17, top + 7, 2, 3, SSD1306_WHITE);
  }

  if (gState == G_IDLE) {
    centerText("JUMP", 14, 2);
    centerText((millis() / 2500) % 2 == 0 ? "Tap to start" : "Hold long: Home", 34, 1);
  } else if (gState == G_OVER) {
    centerText("GAME OVER", 14, 2);
    snprintf(b, sizeof(b), "Score %d", gScore);
    centerText(b, 32, 1);
    centerText("Tap: retry", 42, 1);
  }
}

// ---------- Snake (tap = turn right, edges wrap around) ----------
void placeFood() {
  for (int t = 0; t < 200; t++) {
    int x = random(0, SN_COLS), y = random(0, SN_ROWS);
    bool ok = true;
    for (int i = 0; i < snLen; i++)
      if (snX[i] == x && snY[i] == y) { ok = false; break; }
    if (ok) { foodX = x; foodY = y; return; }
  }
  foodX = -1;
}

void snakeReset() {
  if (!snX) return;
  snLen = 3; snDir = 0; snNext = 0; snScore = 0;
  for (int i = 0; i < snLen; i++) { snX[i] = 10 - i; snY[i] = 6; }
  placeFood();
  snLast = millis();
}

void snakeLoad() {  // called when the app opens
  if (!snX) snX = new uint8_t[SN_MAX];
  if (!snY) snY = new uint8_t[SN_MAX];
  snState = G_IDLE;
  snakeReset();
}

void snakeUnload() {  // called when the app closes
  delete[] snX; snX = nullptr;
  delete[] snY; snY = nullptr;
}

void snakeTurn(int step) {  // step 1 = clockwise, 3 = counter-clockwise
  if (!snX) return;
  if (snState == G_IDLE) {
    snakeReset();
    snState = G_RUN;
  } else if (snState == G_RUN) {
    int cand = (snNext + step) % 4;  // 0 right, 1 down, 2 left, 3 up
    if (cand != (snDir + 2) % 4) snNext = cand;
  } else if (millis() - snOverAt > 700) {
    snakeReset();
    snState = G_RUN;
  }
}

void snakeTap() { snakeTurn(1); }

void updateSnake() {
  if (app != APP_SNAKE || !snX || snState != G_RUN || transActive) return;
  unsigned long interval = 230 - snScore * 6;
  if (interval < 90) interval = 90;
  if (millis() - snLast < interval) return;
  snLast = millis();
  snDir = snNext;
  int nx = snX[0], ny = snY[0];
  if (snDir == 0) nx++;
  else if (snDir == 1) ny++;
  else if (snDir == 2) nx--;
  else ny--;
  nx = (nx + SN_COLS) % SN_COLS;
  ny = (ny + SN_ROWS) % SN_ROWS;
  bool eat = (nx == foodX && ny == foodY);
  int check = snLen - (eat ? 0 : 1);  // the tail moves away unless we grow
  for (int i = 0; i < check; i++) {
    if (snX[i] == nx && snY[i] == ny) {
      snState = G_OVER;
      snOverAt = millis();
      if (snScore > snBest) { snBest = snScore; saveBest(HI2_ADDR, snBest); }
      sfx(180, 300);
      return;
    }
  }
  if (eat && snLen < SN_MAX) {
    memmove(snX + 1, snX, snLen);
    memmove(snY + 1, snY, snLen);
    snLen++;
  } else {
    memmove(snX + 1, snX, snLen - 1);
    memmove(snY + 1, snY, snLen - 1);
  }
  snX[0] = nx;
  snY[0] = ny;
  if (eat) {
    snScore++;
    sfx(1500, 40);
    placeFood();
  }
}

void drawSnake() {
  if (!snX) return;
  display.setTextSize(1);
  char b[16];
  snprintf(b, sizeof(b), "Score %d", snScore);
  display.setCursor(0, 0);
  display.print(b);
  snprintf(b, sizeof(b), "Best %u", snBest);
  display.setCursor(SCREEN_WIDTH - strlen(b) * 6, 0);
  display.print(b);

  for (int i = 0; i < snLen; i++)
    display.fillRect(snX[i] * 4, 10 + snY[i] * 4, i == 0 ? 4 : 3, i == 0 ? 4 : 3, SSD1306_WHITE);
  if (foodX >= 0) {
    if ((millis() / 250) % 2) display.fillRect(foodX * 4, 10 + foodY * 4, 3, 3, SSD1306_WHITE);
    else display.drawRect(foodX * 4, 10 + foodY * 4, 3, 3, SSD1306_WHITE);
  }

  if (snState != G_RUN) {
    display.fillRect(8, 12, 112, 44, SSD1306_BLACK);
    display.drawRect(8, 12, 112, 44, SSD1306_WHITE);
    if (snState == G_IDLE) {
      centerText("SNAKE", 18, 2);
#ifdef XONRA_TFT
      centerText((millis() / 2500) % 2 == 0 ? "Tap:right Swipe:left" : "Hold long: Home", 38, 1);
#else
      centerText((millis() / 2500) % 2 == 0 ? "Tap = turn right" : "Hold long: Home", 38, 1);
#endif
    } else {
      centerText("GAME OVER", 16, 2);
      snprintf(b, sizeof(b), "Score %d", snScore);
      centerText(b, 34, 1);
      centerText("Tap: retry", 44, 1);
    }
  }
}

// ---------- Wi-Fi setup (inside Settings; phone opens a page on the device's own network) ----------
String htmlEsc(const String& s) {
  String o;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '<') o += "&lt;";
    else if (c == '>') o += "&gt;";
    else if (c == '&') o += "&amp;";
    else if (c == '"') o += "&quot;";
    else if (c == '\'') o += "&#39;";
    else o += c;
  }
  return o;
}

void freeScan() {
  delete[] scanName; scanName = nullptr;
  delete[] scanPct; scanPct = nullptr;
  scanN = 0;
}

void doScan() {
  if (!scanName) scanName = new String[12];
  if (!scanPct) scanPct = new int[12];
  wifiBeforeScan();
  int n = WiFi.scanNetworks();
  scanN = 0;
  for (int i = 0; i < n && scanN < 12; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue;
    bool dup = false;
    for (int j = 0; j < scanN; j++)
      if (scanName[j] == s) dup = true;
    if (dup) continue;
    scanName[scanN] = s;
    scanPct[scanN] = constrain(2 * (WiFi.RSSI(i) + 100), 0, 100);
    scanN++;
  }
  WiFi.scanDelete();
}

void portalPage() {
  String h = F("<!DOCTYPE html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>xonraOS Wi-Fi</title><style>body{font-family:sans-serif;margin:16px;max-width:420px}input,select,button{width:100%;padding:12px;margin:6px 0;font-size:16px;box-sizing:border-box}button{background:#0a7;color:#fff;border:0;border-radius:6px}</style></head><body><h2>xonraOS Wi-Fi setup</h2>");
  if (netMsg.length()) h += "<p><b>" + htmlEsc(netMsg) + "</b></p>";
  h += F("<form method=POST action=/save><label>Pick your network</label><select name=s>");
  for (int i = 0; i < scanN; i++) {
    String e = htmlEsc(scanName[i]);
    h += "<option value=\"" + e + "\">" + e + " (" + String(scanPct[i]) + "%)</option>";
  }
  h += F("</select><label>or type the name (hidden networks)</label><input name=m><label>Password</label><input name=p type=password><button>Connect</button></form><form action=/rescan><button style='background:#666'>Scan again</button></form></body></html>");
  web->send(200, "text/html", h);
}

void portalSave() {
  String s = web->arg("m");
  if (s.length() == 0) s = web->arg("s");
  String p = web->arg("p");
  if (s.length() == 0 || s.length() > 32 || p.length() > 64) {
    netMsg = "Check the name and password";
    portalPage();
    return;
  }
  strlcpy(pendSsid, s.c_str(), sizeof(pendSsid));
  strlcpy(pendPass, p.c_str(), sizeof(pendPass));
  wifiJoin(pendSsid, pendPass);
  netState = N_TRYING;
  netT = millis();
  netMsg = "";
  web->send(200, "text/html", F("<html><head><meta name=viewport content='width=device-width,initial-scale=1'></head><body style='font-family:sans-serif;margin:16px'><h2>Connecting...</h2><p>Watch the xonraOS screen. When it says Connected, this setup network switches off.</p></body></html>"));
}

void startPortal() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_NAME, AP_PASS);
  dnsSrv = new DNSServer();
  dnsSrv->start(53, "*", WiFi.softAPIP());
  web = new XWebServer(80);
  web->on("/", portalPage);
  web->on("/save", HTTP_POST, portalSave);
  web->on("/rescan", []() { doScan(); portalPage(); });
  web->onNotFound([]() {
    web->sendHeader("Location", "http://192.168.4.1/");
    web->send(302, "text/plain", "");
  });
  web->begin();
  portalUp = true;
  netState = N_PORTAL;
}

void stopPortal() {
  if (portalUp) {
    web->stop();
    delete web; web = nullptr;
    dnsSrv->stop();
    delete dnsSrv; dnsSrv = nullptr;
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    portalUp = false;
  }
  freeScan();
}

// Back out of a portal step to the Wi-Fi menu (also used when leaving Settings)
void netCancel() {
  bool wasTrying = (netState == N_TRYING);
  stopPortal();
  netState = N_MENU;
  netMsg = "";
  if (wasTrying || (WiFi.status() != WL_CONNECTED && !WiFi.isConnected())) wifiJoin(curSsid, curPass);
}

void netSelect() {
  if (netCursor == 0) {
    netState = N_SCAN;
    netT = millis();
    netMsg = "";
  } else if (netCursor == 1) {
    useDefaultCreds();
    saveCreds(true);
    WiFi.disconnect();
    wifiJoin(curSsid, curPass);
  } else if (netCursor == 2) {
    WiFi.disconnect();
    wifiJoin(curSsid, curPass);
  } else {
    inNet = false;  // Back
  }
}

void updateNet() {
  if (portalUp) {
    dnsSrv->processNextRequest();
    web->handleClient();
  }
  if (app != APP_SETTINGS || !inNet) return;
  if (netState == N_SCAN && millis() - netT > 200) {
    doScan();
    startPortal();
  } else if (netState == N_TRYING) {
    if (millis() - netT > 1500 && WiFi.status() == WL_CONNECTED && WiFi.SSID().equals(pendSsid)) {
      strlcpy(curSsid, pendSsid, sizeof(curSsid));
      strlcpy(curPass, pendPass, sizeof(curPass));
      saveCreds(false);
      stopPortal();
      netState = N_OK;
      netT = millis();
    } else if (millis() - netT > 20000) {
      wifiJoin(curSsid, curPass);
      netMsg = "Couldn't connect";
      netState = N_PORTAL;
    }
  }
}

void drawNet() {
  display.setTextSize(1);
  display.setCursor(0, 0);
  char b[24];
  if (netState == N_MENU) {
    display.print("Wi-Fi setup");
#ifdef XONRA_TFT
    display.setCursor(92, 0);
    display.print("Tap=OK");
#else
    display.setCursor(86, 0);
    display.print("Hold=OK");
#endif
    strlcpy(b, curSsid, 22);
    display.setCursor(0, 10);
    display.print(b);
    display.setCursor(0, 19);
    if (WiFi.status() == WL_CONNECTED) display.print(WiFi.localIP().toString());
    else display.print("Not connected");
    drawWifi(118, 18);
    const char* items[4] = { "Add new network", "Use default network", "Reconnect", "Back" };
    for (int i = 0; i < 4; i++) {
      int top = 29 + i * 9;
      bool sel = (i == netCursor);
      if (sel) display.fillRect(0, top, 128, 9, SSD1306_WHITE);
      display.setTextColor(sel ? SSD1306_BLACK : SSD1306_WHITE);
      display.setCursor(4, top + 1);
      display.print(items[i]);
    }
    display.setTextColor(SSD1306_WHITE);
  } else if (netState == N_SCAN) {
    display.print("Wi-Fi setup");
    centerText("Scanning networks...", 28, 1);
  } else if (netState == N_PORTAL) {
    display.print("Setup from phone");
    display.setCursor(0, 11);
    display.print("1 Join this Wi-Fi:");
    display.setCursor(6, 20);
    display.print(AP_NAME);
    display.setCursor(6, 29);
    display.print("pass ");
    display.print(AP_PASS);
    display.setCursor(0, 39);
    display.print("2 Open 192.168.4.1");
    if (netMsg.length()) { display.setCursor(0, 48); display.print(netMsg); }
    display.setCursor(0, 57);
    display.print("Tap: cancel");
  } else if (netState == N_TRYING) {
    display.print("Wi-Fi setup");
    centerText("Connecting to", 20, 1);
    strlcpy(b, pendSsid, 22);
    centerText(b, 32, 1);
    int dots = (millis() / 400) % 4;
    char d[5] = "    ";
    for (int i = 0; i < dots; i++) d[i] = '.';
    centerText(d, 44, 1);
  } else {
    display.print("Wi-Fi setup");
    centerText("Connected!", 14, 2);
    strlcpy(b, curSsid, 22);
    centerText(b, 34, 1);
    centerText(WiFi.localIP().toString().c_str(), 44, 1);
    centerText("Saved. Tap: done", 56, 1);
  }
}

// ---------- Firmware update (downloads a signed build from the app server) ----------
// The server serves firmware/version.txt (a number) and firmware/xonraos.bin (the build, signed with
// the private key that matches public.key in this folder). The board only accepts signed builds.
enum FwState { FW_CHECK, FW_UPTODATE, FW_AVAIL, FW_BUSY, FW_FAIL };
int fwState = FW_CHECK, fwLatest = 0;
unsigned long fwReq = 0;
String fwMsg;

void fwOpen() {
  inFw = true;
  fwState = FW_CHECK;
  fwReq = millis();
  fwMsg = "";
}

void updateFw() {
  if (app != APP_SETTINGS || !inFw || transActive || millis() - fwReq < 150) return;  // let one frame draw first
  if (!XONRA_OTA) { fwState = FW_FAIL; fwMsg = "Update over USB"; return; }  // no release files for this chip yet
  if (fwState == FW_CHECK) {
    String body;
    if (!httpGetText(String(STORE_URL) + "/firmware/version.txt", body, 32)) { fwState = FW_FAIL; fwMsg = "Can't reach server"; return; }
    fwLatest = body.toInt();
    if (fwLatest <= 0) { fwState = FW_FAIL; fwMsg = "No update info"; return; }
    fwState = fwLatest > FW_VERSION ? FW_AVAIL : FW_UPTODATE;
#if XONRA_OTA
  } else if (fwState == FW_BUSY) {
    WiFiClient c;
    ESPhttpUpdate.rebootOnUpdate(true);
    ESPhttpUpdate.update(c, String(STORE_URL) + "/firmware/xonraos.bin");  // reboots by itself when it succeeds
    fwState = FW_FAIL;  // only reached when the update did not happen
    fwMsg = ESPhttpUpdate.getLastErrorString().substring(0, 21);
    if (fwMsg.length() == 0) fwMsg = "Update failed";
#endif
  }
}

void drawFw() {
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("Firmware");
  char b[24];
  if (fwState == FW_CHECK) { centerText("Checking...", 28, 1); return; }
  if (fwState == FW_BUSY) {
    centerText("Updating...", 18, 2);
    centerText("Don't unplug!", 42, 1);
    return;
  }
  if (fwState == FW_FAIL) {
    centerText("Failed", 14, 2);
    centerText(fwMsg.c_str(), 36, 1);
    centerText("Hold: retry  Tap: back", 56, 1);
    return;
  }
  snprintf(b, sizeof(b), "Installed: %s", FW_VERSION_LABEL);
  centerText(b, 14, 1);
  snprintf(b, sizeof(b), "Latest build: %d", fwLatest);
  centerText(b, 26, 1);
  if (fwState == FW_AVAIL) {
    centerText("Update available", 40, 1);
    centerText("Hold: install  Tap: back", 56, 1);
  } else {
    centerText("Up to date", 40, 1);
    centerText("Tap: back", 56, 1);
  }
}

// ---------- Settings app ----------
FsUsage storageInfo;
bool storageOk = false;

void memoryOpen() {
  inMemory = true;
  storageOk = fsUsage(storageInfo);
}

void drawMemory() {
  char b[32];
  centerText("Storage / Memory", 0, 1);
  if (storageOk) {
    snprintf(b, sizeof(b), "Used: %lu/%lu KiB", (unsigned long)(storageInfo.usedBytes / 1024),
             (unsigned long)(storageInfo.totalBytes / 1024));
    centerText(b, 12, 1);
    size_t freeBytes = storageInfo.totalBytes > storageInfo.usedBytes ? storageInfo.totalBytes - storageInfo.usedBytes : 0;
    snprintf(b, sizeof(b), "Free: %lu KiB", (unsigned long)(freeBytes / 1024));
    centerText(b, 22, 1);
  } else {
    centerText("Storage unavailable", 12, 1);
  }
#if defined(ESP32)
  snprintf(b, sizeof(b), "RAM %luK PSRAM %luK", (unsigned long)(ESP.getFreeHeap() / 1024),
           (unsigned long)(ESP.getFreePsram() / 1024));
#else
  snprintf(b, sizeof(b), "RAM free: %lu KiB", (unsigned long)(ESP.getFreeHeap() / 1024));
#endif
  centerText(b, 32, 1);
  snprintf(b, sizeof(b), "Apps: %d/%d", instN, MAX_INST);
  centerText(b, 42, 1);
  centerText("Tap back Hold refresh", 56, 1);
}

#ifdef XONRA_TFT
const char* settingLabel[SET_N] = { "Time format", "Brightness", "Seconds", "Animations", "D6 button", "Sound", "Wi-Fi setup", "Firmware", "Storage/Memory", "Water alert", "Theme" };
#else
const char* settingLabel[SET_N] = { "Time format", "Brightness", "Seconds", "Animations", "D6 button", "Sound", "Wi-Fi setup", "Firmware", "Storage/Memory", "Water alert" };
#endif
const char* settingValue(int i) {
  switch (i) {
    case 0: return prefs.use24 ? "24h" : "12h";
    case 1: return BRIGHT_NAMES[prefs.bright % 3];
    case 2: return prefs.secs ? "On" : "Off";
    case 3: return prefs.anim ? "On" : "Off";
    case 4: return CTRL_NAMES[prefs.ctrl % 3];
    case 5: return prefs.sound ? "On" : "Off";
    case 7: return FW_VERSION_LABEL;
    case 9: return prefs.water ? "On" : "Off";
#ifdef XONRA_TFT
    case 10: {
      static char tb[16];
      uint8_t t = prefs.theme % THEME_COUNT;
      snprintf(tb, sizeof(tb), "%d/%d %s", t + 1, THEME_COUNT, THEME_NAMES[t]);
      return tb;
    }
#endif
    default: return ">";
  }
}

void settingsActivate() {
  switch (setCursor) {
    case 0: prefs.use24 = !prefs.use24; break;
    case 1: prefs.bright = (prefs.bright + 1) % 3; applyBrightness(); break;
    case 2: prefs.secs = !prefs.secs; break;
    case 3: prefs.anim = !prefs.anim; break;
    case 4: prefs.ctrl = (prefs.ctrl + 1) % 3; break;
    case 5: prefs.sound = !prefs.sound; if (prefs.sound) sfx(1000, 60); break;
    case 7: fwOpen(); return;
    case 8: memoryOpen(); return;
    case 9: prefs.water = !prefs.water; break;
#ifdef XONRA_TFT
    case 10: prefs.theme = (prefs.theme + 1) % THEME_COUNT; applyScreenColors(); break;
#endif
    default:
      inNet = true;
      netState = N_MENU;
      netCursor = 0;
      return;
  }
  savePrefs();
}

void drawSettings() {
  if (inMemory) { drawMemory(); return; }
  if (inNet) { drawNet(); return; }
  if (inFw) { drawFw(); return; }
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("Settings");
  display.setCursor(62, 0);
#ifdef XONRA_TFT
  display.print("Tap=change");
#else
  display.print("Hold=change");
#endif
  int top = setCursor > 4 ? setCursor - 4 : 0;  // 5 rows visible, the list scrolls smoothly
  setScroll = smoothTo(setScroll, top * 10);
  setBar = smoothTo(setBar, setCursor * 10);
  display.fillRect(0, 10 + (int)(setBar - setScroll), SCREEN_WIDTH, 10, SSD1306_WHITE);
#ifdef XONRA_TFT
  display.setAccentRect(0, 10 + (int)(setBar - setScroll), SCREEN_WIDTH, 10);  // sliding highlight in accent colour
#endif
  for (int i = 0; i < SET_N; i++) {
    int ty = 11 + i * 10 - (int)setScroll;
    if (ty < -8 || ty > 60) continue;
    bool sel = fabsf(i * 10 - setBar) < 5;
    display.setTextColor(sel ? SSD1306_BLACK : SSD1306_WHITE);
    display.setCursor(4, ty);
    display.print(settingLabel[i]);
    const char* v = settingValue(i);
    display.setCursor(SCREEN_WIDTH - 4 - strlen(v) * 6, ty);
    display.print(v);
  }
  display.setTextColor(SSD1306_WHITE);
  display.fillRect(0, 0, SCREEN_WIDTH, 10, SSD1306_BLACK);  // clip under the title
  display.setCursor(0, 0);
  display.print("Settings");
  display.setCursor(62, 0);
#ifdef XONRA_TFT
  display.print("Tap=change");
#else
  display.print("Hold=change");
#endif
}

// ---------- Home screen (2 x 2 tiles, pages of 4) ----------
void drawClockIcon(int cx, int cy, uint16_t c) {
  display.drawCircle(cx, cy, 8, c);
  display.drawLine(cx, cy, cx, cy - 6, c);
  display.drawLine(cx, cy, cx + 4, cy + 2, c);
}

void drawGameIcon(int cx, int cy, uint16_t c) {
  display.fillRect(cx - 9, cy - 5, 5, 5, c);
  display.fillRect(cx - 8, cy, 1, 3, c);
  display.fillRect(cx - 6, cy, 1, 3, c);
  display.fillRect(cx + 4, cy - 4, 3, 7, c);
  display.drawFastHLine(cx - 10, cy + 4, 20, c);
}

void drawSnakeIcon(int cx, int cy, uint16_t c) {
  const int8_t bx[6] = { -9, -6, -3, -3, 0, 3 };
  const int8_t by[6] = { 3, 3, 3, 0, 0, 0 };
  for (int i = 0; i < 6; i++) display.fillRect(cx + bx[i], cy + by[i] - 2, 3, 3, c);
  display.drawRect(cx + 7, cy - 1, 3, 3, c);  // food
}

void drawStoreIcon(int cx, int cy, uint16_t c) {  // shopping bag
  display.drawRect(cx - 7, cy - 3, 14, 11, c);
  display.drawFastHLine(cx - 4, cy - 6, 8, c);
  display.drawFastVLine(cx - 4, cy - 6, 3, c);
  display.drawFastVLine(cx + 3, cy - 6, 3, c);
}

void drawGearIcon(int cx, int cy, uint16_t c) {
  display.drawCircle(cx, cy, 5, c);
  display.fillCircle(cx, cy, 1, c);
  for (int a = 0; a < 8; a++) {
    float t = a * 0.7854f;
    display.drawLine(cx + (int)lroundf(6 * cosf(t)), cy + (int)lroundf(6 * sinf(t)),
                     cx + (int)lroundf(9 * cosf(t)), cy + (int)lroundf(9 * sinf(t)), c);
  }
}

float homeScroll = 0;  // pixels, animated

void drawHome() {
  // Tiles in rows of two; two rows are visible and the rows scroll smoothly to keep the selection in view
  static int topRow = 0;
  int selRow = homeSel / 2;
  if (selRow < topRow) topRow = selRow;
  if (selRow > topRow + 1) topRow = selRow - 1;
  homeScroll = smoothTo(homeScroll, topRow * 24);
#ifdef XONRA_TFT
  // Selection pop: the highlighted tile briefly grows and settles when the selection changes
  static int prevSel = -1;
  static unsigned long popAt = 0;
  if (homeSel != prevSel) { prevSel = homeSel; popAt = millis(); }
  int grow = 0;
  if (prefs.anim) {
    unsigned long dt = millis() - popAt;
    if (dt < 220) { float pp = 1.0f - dt / 220.0f; grow = (int)(pp * pp * 2.0f + 0.5f); }
  }
#endif
  const char* names[HOME_BUILTIN] = { "Clock", "Jump", "Snake", "Store", "Setup" };
  for (int i = 0; i < HOME_N; i++) {
    int x = 4 + (i % 2) * 62, y = 9 + (i / 2) * 24 - (int)homeScroll;
    if (y > 56 || y + 22 < 9) continue;
    bool sel = (i == homeSel);
    uint16_t fg = sel ? SSD1306_BLACK : SSD1306_WHITE;
    int tx = x, ty = y, tw = 58, th = 22;
#ifdef XONRA_TFT
    if (sel) {
      tx -= grow; ty -= grow; tw += grow * 2; th += grow * 2;
      display.setAccentRect(tx, ty, tw, th);  // selected tile is drawn in the accent colour
    }
#endif
    if (sel) display.fillRoundRect(tx, ty, tw, th, 5, SSD1306_WHITE);
    else display.drawRoundRect(tx, ty, tw, th, 5, SSD1306_WHITE);
    int ix = x + 14, iy = y + 11;
    if (i == 0) drawClockIcon(ix, iy, fg);
    else if (i == 1) drawGameIcon(ix, iy, fg);
    else if (i == 2) drawSnakeIcon(ix, iy, fg);
    else if (i == 3) drawStoreIcon(ix, iy, fg);
    else if (i == 4) drawGearIcon(ix, iy, fg);
    else {  // installed app: four little squares
      for (int q = 0; q < 4; q++) display.fillRect(ix - 7 + (q % 2) * 8, iy - 7 + (q / 2) * 8, 6, 6, fg);
    }
    display.setTextColor(fg);
    display.setTextSize(1);
    display.setCursor(x + 26, y + 7);
    if (i < HOME_BUILTIN) {
      display.print(names[i]);
    } else {
      char nb[6];
      strlcpy(nb, instShort[i - HOME_BUILTIN], sizeof(nb));
      display.print(nb);
    }
  }
  display.setTextColor(SSD1306_WHITE);
  display.fillRect(0, 0, SCREEN_WIDTH, 9, SSD1306_BLACK);  // clip tiles under the title and hint lines
  display.fillRect(0, 55, SCREEN_WIDTH, 9, SSD1306_BLACK);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("Apps");
  char cnt[10];
  snprintf(cnt, sizeof(cnt), "%d/%d", homeSel + 1, HOME_N);
  display.setCursor(SCREEN_WIDTH - strlen(cnt) * 6, 0);
  display.print(cnt);
#ifdef XONRA_TFT
  centerText("Tap open Swipe scroll", 56, 1);
#else
  centerText("Tap=next Hold=open", 56, 1);
#endif
}

#ifdef XONRA_TFT
// ---------- TFT launcher Home (full-colour, drawn straight to the screen) ----------
// Design from the launcher mockup: blue-to-black gradient header with power (tap = shut down),
// Wi-Fi, real upload/download speed readouts and chevrons; a 3-column grid of white 71x71
// rounded tiles (x = 17, 122, 227; rows 120 px apart from y = 48) with white labels under the
// tiles; a slim scroll track on the right edge. Each frame is rendered into a 320x16 RAM strip
// and pushed to the panel, so dragging the grid scrolls smoothly without the screen flashing.
static uint16_t lrgb(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static void launcherBgRgb(int y, uint8_t& r, uint8_t& g, uint8_t& b) {
  if (y <= 25) {
    float f = 1.0f - y / 25.384f;  // #0044FF -> black
    r = 0; g = (uint8_t)(68 * f + 0.5f); b = (uint8_t)(255 * f + 0.5f);
  } else {
    uint8_t v = (uint8_t)((y - 25) * 14.0f / 215.0f + 0.5f);  // black -> #0E0E0E
    r = g = b = v;
  }
}
static uint16_t launcherBg(int y) {
  uint8_t r, g, b;
  launcherBgRgb(y, r, g, b);
  return lrgb(r, g, b);
}

static const int L_STRIP = 16;  // strip height in rows (320 x 16 x 2 = 10 KB canvas)

// Strip-local pixel writes (x = 0..319, yl = 0..L_STRIP-1)
static inline void lBufFill(uint16_t* lb, int x, int yl, int w, uint16_t col) {
  if (yl < 0 || yl >= L_STRIP) return;
  if (x < 0) { w += x; x = 0; }
  if (x + w > 320) w = 320 - x;
  if (w <= 0) return;
  uint16_t* p = lb + yl * 320 + x;
  for (int k = 0; k < w; k++) p[k] = col;
}
static inline void lBufPx(uint16_t* lb, int x, int yl, uint16_t col) {
  if (x >= 0 && x < 320 && yl >= 0 && yl < L_STRIP) lb[yl * 320 + x] = col;
}

// Shape helpers: coordinates are screen pixels, yo is the strip's top row
static void launcherPlotCircle(uint16_t* lb, int yo, float cx, float cy, float r, uint16_t col) {
  int y0 = (int)floorf(cy - r), y1 = (int)ceilf(cy + r);
  int ix = (int)roundf(cx);
  for (int y = y0; y <= y1; y++) {
    if (y < yo || y >= yo + L_STRIP) continue;
    float dy = y - cy;
    float d2 = r * r - dy * dy;
    if (d2 < 0) continue;
    int dx = (int)sqrtf(d2);
    lBufFill(lb, ix - dx, y - yo, dx * 2 + 1, col);
  }
}

static void launcherPlotArc(uint16_t* lb, int yo, float cx, float cy, float r,
                            float a0, float a1, float w, uint16_t col) {
  float step = 57.2958f * 0.6f / r;
  if (step < 0.35f) step = 0.35f;
  int n = (int)(w / 0.6f) + 1;
  for (float a = a0; a <= a1 + step * 0.5f; a += step) {
    float rad = a * 0.0174533f, ux = cosf(rad), uy = sinf(rad);
    for (int j = 0; j < n; j++) {
      float d = (n > 1) ? (-w * 0.5f + w * j / (n - 1)) : 0;
      int py = (int)roundf(cy + (r + d) * uy);
      if (py < yo || py >= yo + L_STRIP) continue;
      lBufPx(lb, (int)roundf(cx + (r + d) * ux), py - yo, col);
    }
  }
}

static void launcherPlotLine(uint16_t* lb, int yo, float x0, float y0, float x1, float y1,
                             float w, uint16_t col) {
  float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
  if (len < 0.01f) return;
  float nx = -dy / len, ny = dx / len;
  int along = (int)(len / 0.5f) + 1;
  int across = (int)(w / 0.6f) + 1;
  for (int i = 0; i <= along; i++) {
    float f = (float)i / along;
    float fx = x0 + dx * f, fy = y0 + dy * f;
    for (int j = 0; j < across; j++) {
      float d = (across > 1) ? (-w * 0.5f + w * j / (across - 1)) : 0;
      int py = (int)roundf(fy + ny * d);
      if (py < yo || py >= yo + L_STRIP) continue;
      lBufPx(lb, (int)roundf(fx + nx * d), py - yo, col);
    }
  }
}

// Tiny 3x5 font for the status-bar readouts ("2.4 mbps", "-- mbps")
static int launcherTinyIndex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  switch (c) {
    case '.': return 10;
    case 'm': return 11;
    case 'b': return 12;
    case 'p': return 13;
    case 's': return 14;
    case '-': return 15;
    default: return 16;  // space
  }
}
static void launcherPlotTiny(uint16_t* lb, int yo, const char* s, int x, int y, uint16_t col) {
  static const uint8_t G[17][5] = {
    { 0b111, 0b101, 0b101, 0b101, 0b111 },  // 0
    { 0b010, 0b110, 0b010, 0b010, 0b111 },  // 1
    { 0b110, 0b001, 0b010, 0b100, 0b111 },  // 2
    { 0b111, 0b001, 0b011, 0b001, 0b111 },  // 3
    { 0b101, 0b101, 0b111, 0b001, 0b001 },  // 4
    { 0b111, 0b100, 0b110, 0b001, 0b110 },  // 5
    { 0b110, 0b100, 0b111, 0b101, 0b111 },  // 6
    { 0b111, 0b001, 0b010, 0b010, 0b010 },  // 7
    { 0b111, 0b101, 0b111, 0b101, 0b111 },  // 8
    { 0b111, 0b101, 0b111, 0b001, 0b110 },  // 9
    { 0b000, 0b000, 0b000, 0b000, 0b010 },  // .
    { 0b101, 0b111, 0b101, 0b101, 0b101 },  // m
    { 0b100, 0b100, 0b110, 0b101, 0b110 },  // b
    { 0b110, 0b101, 0b110, 0b100, 0b100 },  // p
    { 0b011, 0b100, 0b010, 0b001, 0b110 },  // s
    { 0b000, 0b000, 0b111, 0b000, 0b000 },  // -
    { 0b000, 0b000, 0b000, 0b000, 0b000 }   // space
  };
  for (; *s; s++, x += 4) {
    int gi = launcherTinyIndex(*s);
    for (int row = 0; row < 5; row++) {
      uint8_t bits = G[gi][row];
      for (int c = 0; c < 3; c++)
        if (bits & (4 >> c)) {
          int py = y + row;
          if (py >= yo && py < yo + L_STRIP) lBufPx(lb, x + c, py - yo, col);
        }
    }
  }
}

// ---------- real internet speed readout ----------
// Every 60 s while the launcher is showing, the ESP measures its own connection: a 64 KB
// download from speed.cloudflare.com then a 32 KB upload, done non-blocking in small chunks so
// the launcher stays responsive. -- mbps is shown until the first measurement / while offline.
extern bool waterAlarm;
static const uint32_t SPD_DOWN_BYTES = 65536;
static const uint32_t SPD_UP_BYTES = 32768;
static WiFiClient spdClient;
static uint8_t spdState = 0;  // 0 idle, 1 download, 2 upload send, 3 upload reply
static unsigned long spdNext = 0, spdT0 = 0, spdAt = 0, spdUpAt = 0, spdT1 = 0;
static uint32_t spdBytes = 0, spdUpLeft = 0;
static uint8_t spdBuf[512];
static bool spdBufReady = false, spdDownloading = false;
static float spdUp = -1.0f, spdDown = -1.0f;
static char spdUpTxt[12] = "-- mbps", spdDownTxt[12] = "-- mbps";  // top = upload, bottom = download

static void spdFormat(float v, char* out, size_t n) {
  if (v < 0) { strlcpy(out, "-- mbps", n); return; }
  int t = (int)(v * 10.0f + 0.5f);
  if (t < 100) snprintf(out, n, "%d.%d mbps", t / 10, t % 10);
  else {
    int w = (int)(v + 0.5f);
    if (w > 99) w = 99;
    snprintf(out, n, "%d mbps", w);
  }
}

static bool launcherPowerAsk = false;  // "Power off?" dialog open (declared early for updateSpeedTest)

static void spdStop(uint8_t state, unsigned long waitMs) {
  spdClient.stop();
  spdState = state;
  spdNext = millis() + waitMs;
}

static void updateSpeedTest() {
  unsigned long now = millis();
  if (app != APP_HOME || WiFi.status() != WL_CONNECTED || waterAlarm || launcherPowerAsk) {
    if (spdState != 0) spdStop(0, 4000);
    return;
  }
  switch (spdState) {
    case 0:  // start a download when due
      if ((long)(now - spdNext) < 0) return;
      spdNext = now + 60000;
      if (!spdClient.connect("speed.cloudflare.com", 80)) { spdStop(0, 15000); return; }
      spdClient.print(F("GET /__down?bytes=65536 HTTP/1.0\r\nHost: speed.cloudflare.com\r\nConnection: close\r\n\r\n"));
      spdState = 1; spdT0 = now; spdBytes = 0; spdAt = 0;
      break;
    case 1: {  // download body until the server closes the connection
      int av = spdClient.available();
      if (av > 0) {
        if (spdBytes == 0) spdAt = now;
        int n = spdClient.read(spdBuf, av > (int)sizeof(spdBuf) ? (int)sizeof(spdBuf) : av);
        if (n > 0) spdBytes += n;
      }
      bool closed = (spdClient.available() == 0 && !spdClient.connected());
      if (!closed && now - spdT0 < 8000) break;
      unsigned long el = spdAt ? (now - spdAt) : 0;
      if (closed && spdBytes > 4096 && el >= 5) {
        spdDown = spdBytes * 8.0f / (float)el / 1000.0f;  // bytes -> bits / ms -> Mbps
        spdFormat(spdDown, spdDownTxt, sizeof(spdDownTxt));
      }
      spdClient.stop();
      if (!spdClient.connect("speed.cloudflare.com", 80)) { spdStop(0, 15000); break; }
      if (!spdBufReady) {
        for (int i = 0; i < (int)sizeof(spdBuf); i++) spdBuf[i] = (uint8_t)(i * 37 + 11);
        spdBufReady = true;
      }
      spdClient.print(F("POST /__up HTTP/1.0\r\nHost: speed.cloudflare.com\r\nContent-Type: application/octet-stream\r\nContent-Length: 32768\r\nConnection: close\r\n\r\n"));
      spdState = 2; spdT0 = millis(); spdAt = 0; spdBytes = 0; spdUpLeft = SPD_UP_BYTES;
      break;
    }
    case 2: {  // upload body in non-blocking chunks
      int room = sendRoom(spdClient);
      if (room > 0 && spdUpLeft > 0) {
        uint32_t chunk = (uint32_t)room;
        if (chunk > sizeof(spdBuf)) chunk = sizeof(spdBuf);
        if (chunk > spdUpLeft) chunk = spdUpLeft;
        size_t n = spdClient.write(spdBuf, chunk);
        if (n > 0) {
          if (spdUpLeft == SPD_UP_BYTES) spdAt = now;
          spdUpLeft -= n; spdBytes += n;
          if (spdUpLeft == 0) {
            spdUpAt = now;
            unsigned long el = spdUpAt - spdAt;
            if (spdBytes > 4096 && el >= 5) {
              spdUp = spdBytes * 8.0f / (float)el / 1000.0f;  // bytes -> bits / ms -> Mbps
              spdFormat(spdUp, spdUpTxt, sizeof(spdUpTxt));
            }
            spdState = 3; spdT1 = now;
          }
        }
      }
      if (spdState == 2 && now - spdT0 > 8000) spdStop(0, 15000);
      break;
    }
    case 3: {  // wait for the upload reply, then idle for the next minute
      int av = spdClient.available();
      if (av > 0) spdClient.read(spdBuf, av > (int)sizeof(spdBuf) ? (int)sizeof(spdBuf) : av);
      if ((spdClient.available() == 0 && !spdClient.connected()) || now - spdT1 > 4000) spdStop(0, 60000);
      break;
    }
    default:
      spdStop(0, 60000);
      break;
  }
}

static const char* launcherAppName(int i, char* buf) {
  static const char* names[HOME_BUILTIN] = { "Clock", "Jump", "Snake", "Store", "Settings" };
  if (i < HOME_BUILTIN) return names[i];
  strlcpy(buf, instShort[i - HOME_BUILTIN], 6);
  return buf;
}

// Header icons on top of the gradient: power, Wi-Fi, chevrons, upload/download speeds
static void launcherDrawHeader(uint16_t* lb, int yo) {
  // Power icon on the left: open ring + vertical bar (centre 19,18, radius 8)
  launcherPlotArc(lb, yo, 19.0f, 18.0f, 8.05f, -64.6f, 244.6f, 2.1f, 0xFFFF);
  for (int y = 7; y <= 17; y++) lBufFill(lb, 18, y - yo, 2, 0xFFFF);
  // Wi-Fi icon on the right: dot + three arcs, outer arc dimmed to 41 %
  uint8_t br, bg, bb;
  launcherBgRgb(11, br, bg, bb);
  uint16_t dim = lrgb((uint8_t)(br + (255 - br) * 0.41f + 0.5f),
                      (uint8_t)(bg + (255 - bg) * 0.41f + 0.5f),
                      (uint8_t)(bb + (255 - bb) * 0.41f + 0.5f));
  launcherPlotCircle(lb, yo, 300.5f, 24.96f, 2.4f, 0xFFFF);
  launcherPlotArc(lb, yo, 300.5f, 27.4f, 8.45f, -135.0f, -45.0f, 2.4f, 0xFFFF);
  launcherPlotArc(lb, yo, 300.5f, 27.4f, 13.3f, -135.0f, -45.0f, 2.4f, 0xFFFF);
  launcherPlotArc(lb, yo, 300.5f, 27.4f, 18.4f, -135.0f, -45.0f, 2.4f, dim);
  // Upload / download chevrons + speed readouts
  launcherPlotLine(lb, yo, 240.0f, 13.29f, 242.57f, 11.0f, 2.0f, 0xFFFF);
  launcherPlotLine(lb, yo, 242.57f, 11.0f, 245.14f, 13.29f, 2.0f, 0xFFFF);
  launcherPlotLine(lb, yo, 240.0f, 21.0f, 242.57f, 23.29f, 2.0f, 0xFFFF);
  launcherPlotLine(lb, yo, 242.57f, 23.29f, 245.14f, 21.0f, 2.0f, 0xFFFF);
  launcherPlotTiny(lb, yo, spdUpTxt, 248, 9, 0xFFFF);
  launcherPlotTiny(lb, yo, spdDownTxt, 248, 19, 0xFFFF);
}

// Black pictograms inside the white tiles (installed apps use the mockup's picture placeholder)
static void launcherTileIcon(Adafruit_GFX& g, uint16_t* lb, int yo, int i, int tx, int ty) {
  const uint16_t INK = 0x0000, PAPER = 0xFFFF;
  int cx = tx + 35;
  int cyS = ty + 35;   // screen y
  int cy = cyS - yo;   // canvas y
  if (i == 0) {  // Clock
    g.fillCircle(cx, cy, 19, INK);
    g.fillCircle(cx, cy, 15, PAPER);
    g.fillRoundRect(cx - 2, cy - 11, 4, 14, 2, INK);
    launcherPlotLine(lb, yo, (float)cx, (float)cyS, (float)(cx + 9), (float)(cyS + 5), 4.0f, INK);
    g.fillCircle(cx, cy, 3, INK);
  } else if (i == 1) {  // Jump: gamepad
    g.fillRoundRect(cx - 20, cy - 11, 40, 23, 8, INK);
    g.fillRect(cx - 14, cy - 2, 12, 4, PAPER);
    g.fillRect(cx - 10, cy - 6, 4, 12, PAPER);
    g.fillCircle(cx + 9, cy - 4, 3, PAPER);
    g.fillCircle(cx + 15, cy + 4, 3, PAPER);
  } else if (i == 2) {  // Snake
    static const uint8_t cells[8][2] = { {0,4}, {1,4}, {2,4}, {3,4}, {3,3}, {3,2}, {4,2}, {5,2} };
    for (int k = 0; k < 8; k++) {
      int bx = cx - 21 + cells[k][0] * 7, by = cy - 21 + cells[k][1] * 7;
      g.fillRoundRect(bx, by, 7, 7, 1, INK);
    }
    g.fillCircle(cx - 21 + 7 + 3, cy - 21 + 7 + 3, 3, INK);        // food
    g.fillRect(cx - 21 + 35 + 3, cy - 21 + 14 + 2, 2, 2, PAPER);   // eye on head
  } else if (i == 3) {  // Store: shopping bag
    g.fillRoundRect(cx - 16, cy - 4, 32, 23, 5, INK);
    g.fillRoundRect(cx - 12, cy, 24, 15, 3, PAPER);
    launcherPlotArc(lb, yo, (float)cx, (float)(cyS - 4), 9.0f, 180.0f, 360.0f, 3.0f, INK);
  } else if (i == 4) {  // Settings: gear
    for (int k = 0; k < 8; k++) {
      float a = k * 0.785398f;
      float ux = cosf(a), uy = sinf(a);
      launcherPlotLine(lb, yo, cx + ux * 13, cyS + uy * 13, cx + ux * 19, cyS + uy * 19, 5.0f, INK);
    }
    g.fillCircle(cx, cy, 14, INK);
    g.fillCircle(cx, cy, 6, PAPER);
  } else {  // installed app: picture placeholder from the mockup
    g.fillRoundRect(tx + 8, ty + 13 - yo, 55, 45, 7, INK);
    g.fillCircle(tx + 25, ty + 27 - yo, 5, PAPER);
    g.fillTriangle(tx + 11, ty + 53 - yo, tx + 20, ty + 42 - yo, tx + 26, ty + 53 - yo, PAPER);
    g.fillTriangle(tx + 27, ty + 53 - yo, tx + 44, ty + 35 - yo, tx + 60, ty + 53 - yo, PAPER);
    launcherPlotLine(lb, yo, (float)(tx + 21), (float)(ty + 57), (float)(tx + 36), (float)(ty + 34), 3.0f, INK);
  }
}

static int launcherTopRow = 0;
static float launcherScroll = 0;  // px, animated (0 = row 0 at y = 48, row 1 at y = 168)
static int launcherLastSc = -9999;

static uint16_t launcherTrackColor(int y) {
  float a = (float)(y - 21) / 19.0f;
  if (a < 0) a = 0;
  if (a > 1) a = 1;
  uint8_t r, g, b;
  if (y <= 25) launcherBgRgb(y, r, g, b);
  else if (y <= 31) r = g = b = 0;
  else r = g = b = 14;
  r = (uint8_t)(r + (109 - r) * a + 0.5f);
  g = (uint8_t)(g + (109 - g) * a + 0.5f);
  b = (uint8_t)(b + (109 - b) * a + 0.5f);
  return lrgb(r, g, b);
}

static void launcherTextCentered(Adafruit_GFX& g, const char* s, int cx, int baseline, uint16_t col) {
  int16_t bx, by;
  uint16_t bw, bh;
  g.setFont(&FreeSans9pt7b);
  g.setTextWrap(false);
  g.setTextSize(1);
  g.setTextColor(col);
  g.getTextBounds(s, 0, 0, &bx, &by, &bw, &bh);
  g.setCursor(cx - (int)bw / 2 - bx, baseline);
  g.print(s);
}

// Power-off confirmation dialog over the launcher
static void launcherPowerDialog(Adafruit_GFX& g, int yo) {
  uint16_t edge = lrgb(70, 150, 255);
  g.fillRoundRect(68, 66 - yo, 184, 106, 12, lrgb(16, 22, 36));
  g.drawRoundRect(68, 66 - yo, 184, 106, 12, edge);
  g.drawRoundRect(69, 67 - yo, 182, 104, 11, edge);
  launcherTextCentered(g, "Power off?", 160, 100 - yo, 0xFFFF);
  launcherTextCentered(g, "Shut down xonraOS?", 160, 120 - yo, lrgb(180, 190, 205));
  g.fillRoundRect(82, 134 - yo, 72, 26, 6, lrgb(35, 42, 58));
  g.drawRoundRect(82, 134 - yo, 72, 26, 6, lrgb(150, 160, 175));
  launcherTextCentered(g, "Cancel", 118, 152 - yo, 0xFFFF);
  g.fillRoundRect(166, 134 - yo, 72, 26, 6, lrgb(45, 115, 255));
  launcherTextCentered(g, "Power off", 202, 152 - yo, 0xFFFF);
}

// Actual power-off: black screen, panel sleep, radio off, then deep sleep until reset / power cycle
void powerOffTFT() {
  Adafruit_ILI9341& t = display.panel();
  buzzOff();
  t.fillScreen(0);
  launcherTextCentered(t, "Powering off...", 160, 124, 0xFFFF);
  delay(400);
  t.fillScreen(0);
  display.panelOff();
  chipOff();
  while (true) delay(100);
}

void drawLauncherTFT() {
  display.markLauncher();
  static GFXcanvas16* cv = nullptr;
  if (!cv) {
    cv = new GFXcanvas16(320, L_STRIP);
    if (!cv || cv->width() == 0) return;
  }
  unsigned long nowMs = millis();
  int maxTop = HOME_N > 6 ? (HOME_N - 1) / 3 - 1 : 0;  // rows beyond the two visible ones
  int maxScroll = maxTop * 120;

  // ----- finger drag scrolling: the grid follows the finger, then snaps / flings to a row -----
  static bool touchOn = false, dragged = false;
  static int pressY = 0, lastMoveY = 0;
  static float pressScroll = 0, flingVel = 0;  // finger velocity, px/s
  static unsigned long lastMoveMs = 0;
  static int scrollSel = -1;
  int fsx, fsy;
  bool touching = !launcherPowerAsk && display.touchScreenPos(fsx, fsy);
  if (touching) {
    if (!touchOn) {
      touchOn = true; dragged = false;
      pressY = fsy; lastMoveY = fsy; pressScroll = launcherScroll;
      lastMoveMs = nowMs; flingVel = 0;
    }
    int dy = fsy - pressY;
    if (!dragged && abs(dy) >= TAP_SLOP_PX) dragged = true;
    if (dragged) {
      unsigned long dt = nowMs - lastMoveMs;
      if (dt >= 8 && dt < 120) {
        float v = (fsy - lastMoveY) * 1000.0f / (float)dt;
        if (v > 2500) v = 2500;
        if (v < -2500) v = -2500;
        flingVel = v;
        lastMoveY = fsy; lastMoveMs = nowMs;
      } else if (dt >= 120) {
        lastMoveY = fsy; lastMoveMs = nowMs; flingVel = 0;
      }
      float ns = pressScroll - dy;  // finger up -> content moves up (scroll grows)
      if (ns < 0) ns *= 0.35f;
      else if (ns > maxScroll) ns = maxScroll + (ns - maxScroll) * 0.35f;
      launcherScroll = ns;
    }
  } else if (touchOn) {
    touchOn = false;
    if (dragged) {
      dragged = false;
      if (nowMs - lastMoveMs > 120) flingVel = 0;
      float pred = launcherScroll - flingVel * 0.16f;
      if (pred < 0) pred = 0;
      if (pred > maxScroll) pred = maxScroll;
      int tr = (int)(pred / 120.0f + 0.5f);
      if (tr < 0) tr = 0;
      if (tr > maxTop) tr = maxTop;
      launcherTopRow = tr;
    }
  }
  bool dragging = touching && dragged;

  // selection changed with the hardware button: bring its row into view
  if (homeSel != scrollSel) {
    scrollSel = homeSel;
    if (!dragging) {
      int sr = homeSel / 3;
      if (sr < launcherTopRow) launcherTopRow = sr;
      if (sr > launcherTopRow + 1) launcherTopRow = sr - 1;
      if (launcherTopRow > maxTop) launcherTopRow = maxTop;
      if (launcherTopRow < 0) launcherTopRow = 0;
    }
  }
  if (!dragging) launcherScroll = smoothTo(launcherScroll, launcherTopRow * 120.0f);
  int sc = (int)(launcherScroll + 0.5f);

  static int lastSel = -1, lastSc = -9999, lastGrow = -1;
  static bool lastVis = false, lastAsk = false;
  static uint32_t lastHash = 0;
  static unsigned long popAt = 0;
  if (homeSel != lastSel) popAt = millis();
  int grow = 0;
  if (prefs.anim && homeSelVisible) {
    unsigned long dt = millis() - popAt;
    if (dt < 220) { float pp = 1.0f - dt / 220.0f; grow = (int)(pp * pp * 2.0f + 0.5f); }
  }
  uint32_t h = 2166136261u;
  for (int i = 0; i < HOME_N; i++) {
    char nb[8];
    const char* nm = launcherAppName(i, nb);
    while (*nm) { h ^= (uint8_t)*nm++; h *= 16777619u; }
    h ^= 0xFF; h *= 16777619u;
  }
  for (const char* p = spdUpTxt; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
  h ^= 0xFF; h *= 16777619u;
  for (const char* p = spdDownTxt; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
  bool need = launcherNeedFull || sc != lastSc || homeSel != lastSel || grow != lastGrow ||
              homeSelVisible != lastVis || launcherPowerAsk != lastAsk || h != lastHash;
  if (!need) return;
  launcherNeedFull = false;
  lastSel = homeSel; lastSc = sc; lastGrow = grow; lastVis = homeSelVisible;
  lastAsk = launcherPowerAsk; lastHash = h;
  launcherLastSc = sc;

  int off = 0;
  if (maxTop > 0) {
    float frac = (launcherScroll / 120.0f) / maxTop;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    off = (int)(frac * 82.0f + 0.5f);
  }

  Adafruit_ILI9341& t = display.panel();
  uint16_t* lb = cv->getBuffer();
  for (int sy = 0; sy < 240; sy += L_STRIP) {
    int rows = 240 - sy;
    if (rows > L_STRIP) rows = L_STRIP;
    // background gradient
    for (int r = 0; r < rows; r++) {
      uint16_t c = launcherBg(sy + r);
      uint16_t* row = lb + r * 320;
      for (int x = 0; x < 320; x++) row[x] = c;
    }
    // tiles, icons and labels
    for (int i = 0; i < HOME_N; i++) {
      int col = i % 3, row = i / 3;
      int tx = 17 + col * 105;
      int ty = 48 + row * 120 - sc;
      if (ty > 250 || ty + 112 < sy || ty - 8 > sy + rows) continue;
      bool sel = homeSelVisible && i == homeSel;
      int g = sel ? grow : 0;
      cv->fillRoundRect(tx - g, ty - g - sy, 71 + 2 * g, 71 + 2 * g, 5, 0xFFFF);
      launcherTileIcon(*cv, lb, sy, i, tx, ty);
      if (sel) {  // focus ring only after button selection
        uint16_t ring = lrgb(70, 150, 255);
        int rx = tx - g - 4, ry = ty - g - 4, rw = 71 + 2 * g + 8;
        cv->drawRoundRect(rx, ry - sy, rw, rw, 10, ring);
        cv->drawRoundRect(rx + 1, ry + 1 - sy, rw - 2, rw - 2, 9, ring);
      }
      char nb[8];
      const char* nm = launcherAppName(i, nb);
      int ly = ty + 92;
      if (ly >= sy - 2 && ly - 16 <= sy + rows) {
        int16_t bx, by;
        uint16_t bw, bh;
        cv->setFont(&FreeSans9pt7b);
        cv->setTextWrap(false);
        cv->setTextSize(1);
        cv->setTextColor(0xFFFF);
        cv->getTextBounds(nm, 0, 0, &bx, &by, &bw, &bh);
        cv->setCursor(tx + (71 - (int)bw) / 2 - bx, ly - sy);
        cv->print(nm);
      }
    }
    // repaint the header rows over any scrolled tiles, then draw the header icons
    if (sy < 32) {
      int hEnd = 32 - sy;
      if (hEnd > rows) hEnd = rows;
      for (int r = 0; r < hEnd; r++) {
        uint16_t c = launcherBg(sy + r);
        uint16_t* row = lb + r * 320;
        for (int x = 0; x < 320; x++) row[x] = c;
      }
      launcherDrawHeader(lb, sy);
    }
    // scroll track + thumb on the right edge
    for (int y = max(21, sy); y < min(240, sy + rows); y++) {
      uint16_t c = (y >= 43 + off && y < 43 + off + 137) ? lrgb(149, 149, 149) : launcherTrackColor(y);
      lBufFill(lb, 317, y - sy, 3, c);
    }
    // power-off dialog
    if (launcherPowerAsk && sy < 180 && sy + rows > 60) launcherPowerDialog(*cv, sy);
    t.startWrite();
    t.setAddrWindow(0, sy, 320, rows);
    t.writePixels(lb, 320 * rows, true, false);
    t.endWrite();
  }
}

// Hit test in OS gesture pixels -> app index on the launcher grid (-1 = none)
int launcherTileAtOS(int ox, int oy) {
  int sx = (ox * 5 + 2) / 2;
  int sy = (oy >= 64) ? (224 + (oy - 64)) : (oy * 7 / 2 + 1);
  static const int colX[3] = { 17, 122, 227 };
  int col = -1;
  for (int c = 0; c < 3; c++)
    if (sx >= colX[c] - 8 && sx < colX[c] + 79) { col = c; break; }
  if (col < 0) return -1;
  int gy = sy - 48 + (int)(launcherScroll + 0.5f);
  if (gy < 0) return -1;
  int row = gy / 120;
  if (gy - row * 120 > 96) return -1;
  int i = row * 3 + col;
  return i < HOME_N ? i : -1;
}

// Hit test for the launcher power button / power dialog: 0 none, 1 power, 2 confirm, 3 cancel.
// The whole top-left header area works as the power button (forgiving touch target).
int launcherPowerHitOS(int ox, int oy) {
  int sx = (ox * 5 + 2) / 2;
  int sy = (oy >= 64) ? (224 + (oy - 64)) : (oy * 7 / 2 + 1);
  if (!launcherPowerAsk) return (sx >= 0 && sx <= 112 && sy >= 0 && sy <= 46) ? 1 : 0;
  if (sx >= 156 && sx <= 248 && sy >= 126 && sy <= 170) return 2;  // "Power off" button
  return 3;  // Cancel button or anywhere else closes the dialog
}
#endif


extern bool waterAlarm;
void drawWaterAlarm();
void drawFrame() {
  display.clearDisplay();
#ifdef XONRA_TFT
  display.clearAccentRect();
  applyScreenColors();
#endif
  if (waterAlarm) { drawWaterAlarm(); return; }
  display.setTextColor(SSD1306_WHITE);
  if (app == APP_HOME) { drawHome(); return; }
  if (app == APP_GAME) { drawGame(); return; }
  if (app == APP_SNAKE) { drawSnake(); return; }
  if (app == APP_STORE) { drawStore(); return; }
  if (app == APP_SETTINGS) { drawSettings(); return; }
  if (app == APP_SCRIPT) { drawScript(); return; }
  if (!timeIsSet()) {
    drawConnecting();
    return;
  }
  time_t now = time(nullptr);
  tm t;
  localtime_r(&now, &t);
  if (t.tm_sec != lastSec) {
    lastSec = t.tm_sec;
    secStartMs = millis();
  }
  drawClock(t);
}

// ---------- Screen changes (slide transition) ----------
void startSlide() {
  if (prefs.anim && (app != APP_CLOCK || timeIsSet())) {
    drawFrame();
    memcpy(newFrame, display.getBuffer(), FRAME_BYTES);
    transStart = millis();
    transActive = true;
  }
}

// Apps are loaded when opened and unloaded when closed
void appLeave(int a) {
  if (a == APP_STORE) { stDesc = ""; stDescPending = false; }
  if (a == APP_SNAKE) snakeUnload();
  if (a == APP_SCRIPT) scriptUnload();
  if (a == APP_SETTINGS) {
    if (inNet) netCancel();
    inNet = false;
    inFw = false;
    inMemory = false;
  }
}

void appEnter(int a) {
  if (a == APP_GAME) { gState = G_IDLE; gameReset(); }
  if (a == APP_SNAKE) snakeLoad();
  if (a == APP_SCRIPT) scriptLoad();
  if (a == APP_STORE) storeOpen();
  if (a == APP_SETTINGS) { setCursor = 0; setScroll = 0; setBar = 0; inNet = false; inFw = false; inMemory = false; }
}

void gotoApp(int a) {
  if (a == app) return;
#ifdef XONRA_TFT
  int oldApp = app;
#endif
  appLeave(app);
  app = a;
  appEnter(a);
#ifdef XONRA_TFT
  if (a == APP_HOME || oldApp == APP_HOME) {
    // The TFT Home screen is a full-colour launcher drawn straight to the screen: no 1-bit slide.
    transActive = false;
    if (a == APP_HOME) { homeSelVisible = false; launcherNeedFull = true; }
    return;
  }
#endif
  startSlide();
}

void stepTransition() {
  float p = (millis() - transStart) / (float)TRANS_MS;
  if (p > 1) p = 1;
  float e = 1 - (1 - p) * (1 - p) * (1 - p);
  int s = (int)(e * SCREEN_WIDTH);
  uint8_t* buf = display.getBuffer();
  for (int pg = 0; pg < 8; pg++) {
    int base = pg * SCREEN_WIDTH;
    memcpy(buf + base, lastFrame + base + s, SCREEN_WIDTH - s);
    memcpy(buf + base + SCREEN_WIDTH - s, newFrame + base, s);
  }
  display.display();
  if (p >= 1) {
    transActive = false;
    memcpy(lastFrame, newFrame, FRAME_BYTES);
  }
}

// ---------- Button handling ----------
void goHome() {
  if (app == APP_HOME) return;
  homeSel = (app == APP_SCRIPT) ? HOME_BUILTIN + scriptIdx : app - 1;
  gotoApp(APP_HOME);
}

void openHomeSel() {
  if (homeSel < HOME_BUILTIN) {
    gotoApp(homeSel + 1);
  } else {
    scriptIdx = homeSel - HOME_BUILTIN;
    gotoApp(APP_SCRIPT);
  }
}

void onShortPress() {
  switch (app) {
    case APP_HOME:
      homeSel = (homeSel + 1) % HOME_N;
#ifdef XONRA_TFT
      homeSelVisible = true;
#endif
      break;
    case APP_SCRIPT: scriptEvent("tap();"); break;
    case APP_STORE:
      storeNext();
      break;
    case APP_SETTINGS:
      if (inMemory) {
        inMemory = false;
      } else if (inFw) {
        if (fwState != FW_BUSY) inFw = false;  // tap = back
      } else if (inNet) {
        if (netState == N_MENU) netCursor = (netCursor + 1) % 4;
        else netCancel();
      } else {
        setCursor = (setCursor + 1) % SET_N;
      }
      break;
    default: break;  // games act the moment you press, see readButton
  }
}

void onLongPress() {
  switch (app) {
    case APP_HOME: openHomeSel(); break;
    case APP_SCRIPT: scriptEvent("hold();"); break;
    case APP_STORE:
      storeSelect();
      break;
    case APP_SETTINGS:
      if (inMemory) {
        memoryOpen();
      } else if (inFw) {
        if (fwState == FW_AVAIL) { fwState = FW_BUSY; fwReq = millis(); }  // hold = install
        else if (fwState != FW_BUSY) fwOpen();  // hold = check again
      } else if (inNet) {
        if (netState == N_MENU) netSelect();
        else netCancel();
      } else {
        settingsActivate();
      }
      break;
    default: break;
  }
}

void onHomePress() {
  if (app == APP_STORE && storeBack()) return;
  if (app == APP_HOME) { onLongPress(); return; }
  goHome();
}

// Second button (D6). Off / Home (always goes Home) / Back (previous, left, jump)
void prevAction() {
  switch (app) {
    case APP_HOME:
      homeSel = (homeSel + HOME_N - 1) % HOME_N;
#ifdef XONRA_TFT
      homeSelVisible = true;
#endif
      break;
    case APP_GAME: gameTap(); break;
    case APP_SNAKE: snakeTurn(3); break;
    case APP_SCRIPT: scriptEvent("prev();"); break;
    case APP_STORE:
      storePrevious();
      break;
    case APP_SETTINGS:
      if (inMemory) {
        inMemory = false;
      } else if (inFw) {
        if (fwState != FW_BUSY) inFw = false;
      } else if (inNet) {
        if (netState == N_MENU) netCursor = (netCursor + 3) % 4;
        else netCancel();
      } else {
        setCursor = (setCursor + SET_N - 1) % SET_N;
      }
      break;
    default: goHome(); break;
  }
}

void extraPress() {
  if (prefs.ctrl == 0 || transActive) return;
  if (prefs.ctrl == 1) { goHome(); return; }
  prevAction();
}

#ifdef XONRA_TFT
// ---------- Touch gestures (colour touchscreen build) ----------
// Home / Settings / Store: tap an item to open it, swipe up = next, swipe down = previous (a
// vertical drag keeps scrolling), swipe right = back, hold 0.6 s = select the current item,
// hold 1.5 s or tap the bottom band = Home.
// Jump / Snake / Store apps: any touch acts as the main button (tap, hold, long hold = Home) and a
// swipe left is the second button.
bool usesMainButton() { return app == APP_GAME || app == APP_SNAKE || app == APP_SCRIPT; }
bool touchSwiped = false;  // this touch ended as a swipe, so a script app must not also get tap()

void touchBack() {  // go up one level
  if (app == APP_STORE && storeBack()) return;
  if (app == APP_SETTINGS) {
    if (inMemory) { inMemory = false; return; }
    if (inFw) { if (fwState != FW_BUSY) inFw = false; return; }
    if (inNet) { netCancel(); return; }
  }
  goHome();
}

// Which item is under a tap? Returns -1 when none. Uses the same layout as the draw code.
int homeTileAt(int ox, int oy) {
  if (oy < 9 || oy > 55) return -1;
  int row = (oy - 9 + (int)homeScroll) / 24;
  int cx = ox - 4, col = cx / 62;
  if (cx < 0 || col > 1 || cx % 62 >= 58) return -1;
  if (oy - 9 + (int)homeScroll - row * 24 >= 22) return -1;  // gap between the 22 px tiles
  int i = row * 2 + col;
  return i < HOME_N ? i : -1;
}
int settingRowAt(int oy) {
  if (oy < 10 || oy > 63) return -1;
  int i = (oy - 10 + (int)setScroll) / 10;
  return i < SET_N ? i : -1;
}
int netRowAt(int oy) {  // the four Wi-Fi setup menu rows drawn at y = 29 + i * 9
  if (oy < 29) return -1;
  int i = (oy - 29) / 9;
  return i < 4 ? i : -1;
}

// Store: tap a category/app tile to open it. On the app page tap get/update/remove (or the bottom
// hint) to act, tap anywhere else to go back one level.
void storeTap(int gx, int gy) {
  if (stState == ST_ERR) { storeOpen(); return; }
  if (stState != ST_LIST || !stN) return;
  if (stLevel == SL_DETAIL) {
    int idx = findInstalled(stId[stCur]);
    const char* action = idx < 0 ? "get" : (strcmp(instVer[idx], stVer[stCur]) == 0 ? "remove" : "update");
    int w = strlen(action) * 6 + 6;
    bool onButton = (gy >= 12 && gy <= 25 && gx >= 128 - w);
    bool onHint = (gy >= 53 && gx >= 128 - (strlen(action) + 4) * 6);
    if (onButton || onHint) storeSelect();
    else storeBack();
    return;
  }
  if (gy < 14 || gy > 50) return;
  int r = (gy - 14) / 19;
  if (r > 1 || gy - 14 - r * 19 >= 17) return;  // gap between the 17 px tile rows
  int c;
  if (gx < 63) c = 0;
  else if (gx >= 65) c = 1;
  else return;  // 2 px gap between the tile columns
  int first = (stSel / 4) * 4;
  int i = first + r * 2 + c;
  if (i < storeChoices()) { stSel = i; storeSelect(); }
}

void handleGesture(int g, int gx, int gy) {
  if (transActive) return;
  if (app == APP_HOME) {
    // Home is a touch launcher: tap a tile / the power icon, drag to scroll. Gesture swipes and
    // holds do nothing here (the drag itself moves the grid, it must not change the selection).
    if (g != TG_TAP) return;
    if (launcherPowerAsk) {
      int h = launcherPowerHitOS(gx, gy);
      launcherPowerAsk = false;
      if (h == 2) powerOffTFT();
      return;
    }
    if (launcherPowerHitOS(gx, gy) == 1) { launcherPowerAsk = true; return; }
    if (display.tapWasMoved()) return;  // the end of a drag, not a tap
    int i = launcherTileAtOS(gx, gy);
    if (i >= 0) { homeSel = i; openHomeSel(); }
    return;
  }
  if (g == TG_TAP && gy >= 64) { goHome(); return; }  // the band under the picture is a Home button
  if (g == TG_SWIPE_UP && gy >= 64) { goHome(); return; }
  if (usesMainButton()) {  // taps and holds already arrive through the main-button path
    if (g == TG_SWIPE_LEFT) {
      touchSwiped = true;  // do not also send tap() when the finger lifts
      prevAction();
    } else if (g != TG_TAP && g != TG_HOLD && g != TG_HOMEHOLD) {
      touchSwiped = true;  // drags are not taps
    }
    return;
  }
  switch (g) {
    case TG_TAP:
      if (app == APP_STORE) {
        storeTap(gx, gy);
      } else if (app == APP_SETTINGS) {
        if (inMemory) {
          inMemory = false;  // tap = back
        } else if (inFw) {
          if (fwState != FW_BUSY) inFw = false;  // tap = back (hold installs / checks again)
        } else if (inNet) {
          if (netState == N_MENU) {
            int i = netRowAt(gy);
            if (i >= 0) { netCursor = i; netSelect(); }
          } else netCancel();
        } else {
          int i = settingRowAt(gy);
          if (i >= 0) { setCursor = i; settingsActivate(); }
        }
      }
      break;
    case TG_HOLD: onLongPress(); break;
    case TG_HOMEHOLD: onHomePress(); break;
    case TG_SWIPE_UP:
      if (app == APP_HOME || app == APP_STORE || app == APP_SETTINGS) onShortPress();
      break;
    case TG_SWIPE_DOWN:
      if (app == APP_HOME || app == APP_STORE || app == APP_SETTINGS) prevAction();
      break;
    case TG_SWIPE_RIGHT: touchBack(); break;
    default: break;
  }
}
#endif

// ---------- Water alert ----------
// Watches the water level sensor on A0 in the background (when Settings > Water alert is On)
// and shows a warning with beeps above WATER_ALERT_PCT. Skipped while the Water Level app is
// open, because that app reads the sensor itself. Any button press silences it for a minute.
const int WATER_ALERT_PCT = 70;
const unsigned long WATER_SNOOZE_MS = 60000;
bool waterAlarm = false, waterHold = false;
int waterAvg = -1, waterOver = 0, waterPct = 0, waterFullVal = 600;
unsigned long waterNext = 0, waterSnooze = 0, waterBeepAt = 0, waterFullAt = 0;

int waterFull() {  // "full" reading calibrated in the Water Level app (held there), else 600
  if (waterFullAt == 0 || millis() - waterFullAt > 5000) {
    waterFullAt = millis();
    waterFullVal = 600;
    File f = LittleFS.open("/d_waterlevel.txt", "r");
    if (f) {
      char b[12];
      size_t n = f.readBytes(b, 11);
      b[n] = 0;
      f.close();
      int v = atoi(b);
      if (v >= 50) waterFullVal = v;
    }
  }
  return waterFullVal;
}

void updateWater() {
  if (!prefs.water) { waterAlarm = false; waterAvg = -1; waterOver = 0; return; }
  unsigned long now = millis();
  if (waterAlarm) {
    if (now >= waterBeepAt) {  // beeps even when Sound is off: this is a hardware safety warning
      waterBeepAt = now + 450;
      buzz(2000, 180);
    }
    return;
  }
  if (now < waterNext) return;
  waterNext = now + 500;
  bool inWaterApp = (app == APP_SCRIPT && strcmp(instId[scriptIdx], "waterlevel") == 0);
  if (inWaterApp || fwState == FW_BUSY) { waterAvg = -1; waterOver = 0; return; }
  int v = analogRead(PIN_ANALOG);
  waterAvg = (waterAvg < 0) ? v : (waterAvg * 3 + v) / 4;
  waterPct = waterAvg * 100 / waterFull();
  if (waterPct > 100) waterPct = 100;
  if (waterPct >= WATER_ALERT_PCT) waterOver++;
  else waterOver = 0;
  if (waterOver >= 3 && now >= waterSnooze) {  // three readings in a row (1.5 s)
    waterAlarm = true;
    waterHold = true;  // ignore a button that is already down
    waterBeepAt = 0;
  }
}

void drawWaterAlarm() {
  bool on = (millis() / 400) % 2;
  if (on) display.fillRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, SSD1306_WHITE);
  display.setTextColor(on ? SSD1306_BLACK : SSD1306_WHITE);
  centerText("WARNING!", 2, 2);
  centerText("Water detected", 22, 1);
  centerText("Can damage hardware", 32, 1);
  char b[16];
  snprintf(b, sizeof(b), "Level %d%%", waterPct);
  centerText(b, 43, 1);
  centerText("Press a button", 55, 1);
  display.setTextColor(SSD1306_WHITE);
}

void readExtraButton() {
  static bool prev = false;
  static unsigned long t0 = 0;
  bool h = (HOME_BTN >= 0 && digitalRead(HOME_BTN) == LOW);
  if (h && !prev && millis() - t0 > 60) { t0 = millis(); extraPress(); }
  prev = h;
}

void readButton() {
#ifdef XONRA_TFT
  display.pollTouch();
#endif
  if (waterAlarm || waterHold) {  // the warning takes the buttons until they are released
    bool down = (digitalRead(BUTTON_PIN) == LOW || (HOME_BTN >= 0 && digitalRead(HOME_BTN) == LOW));
#ifdef XONRA_TFT
    if (display.touchAny()) down = true;
    display.clearGestures();
#endif
    if (waterAlarm && down) {
      waterAlarm = false;
      waterHold = true;
      waterSnooze = millis() + WATER_SNOOZE_MS;
      waterOver = 0;
      waterAvg = -1;
      buzzOff();
    } else if (!down) {
      waterHold = false;
    }
    lastReading = false;
    pressed = false;
    return;
  }
  readExtraButton();
  bool reading = (digitalRead(BUTTON_PIN) == LOW);
#ifdef XONRA_TFT
  int gx, gy, g;
  while ((g = display.takeGesture(gx, gy)) != TG_NONE) handleGesture(g, gx, gy);
  if (display.touchDown() && usesMainButton()) reading = true;  // a touch is the main button in games and apps
#endif
  if (reading != lastReading) {
    lastChange = millis();
    lastReading = reading;
  }
  if (millis() - lastChange <= DEBOUNCE_MS) return;

  if (reading && !pressed) {
    pressed = true;
    pressStart = millis();
    longDone = false;
#ifdef XONRA_TFT
    touchSwiped = false;
#endif
    if (!transActive) {
      if (app == APP_GAME) gameTap();
      else if (app == APP_SNAKE) snakeTap();
    }
  } else if (!reading && pressed) {
    pressed = false;
    if (!longDone) {
#ifdef XONRA_TFT
      if (touchSwiped) touchSwiped = false;  // a swipe already acted as the second button
      else
#endif
      if (millis() - pressStart >= LONG_PRESS_MS) onLongPress();  // acts on release, so a Home hold never fires it
      else onShortPress();
    }
  }
  if (pressed && !longDone && millis() - pressStart >= HOME_PRESS_MS) {
    longDone = true;
    onHomePress();
  }
}

// ---------- Startup ----------
void startupChime() {
  if (!prefs.sound) return;
  sfx(1047, 100);
  delay(130);
  sfx(1319, 100);
  delay(130);
  sfx(1568, 180);
  delay(200);
  buzzOff();
}

void splash() {
#ifdef XONRA_TFT
  startupChime();
  display.bootAnim(FW_VERSION_LABEL);  // glowing halo + logo + accent line on the colour screen
  display.invalidate();
  return;
#endif
  display.clearDisplay();
  centerText("welcome", 24, 2);
  display.display();
  startupChime();
  delay(prefs.sound ? 440 : 900);

  display.clearDisplay();
  centerText("xonraOS", 24, 2);
  centerText(FW_VERSION_LABEL, 52, 1);
  display.display();
  delay(1100);
}

void setup() {
  Serial.begin(115200);
  platformBegin();
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  if (HOME_BTN >= 0) pinMode(HOME_BTN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  loadPrefs();
  loadCreds();
  fsBegin();  // formats the flash file system on the first run
  LittleFS.mkdir("/apps");
  refreshInstalled();

#ifndef XONRA_TFT  // on the TFT build D1 and D2 are display pins, not I2C
  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
  Wire.setClock(400000);
#endif
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("OLED not found - check wiring or try address 0x3D");
    while (true) delay(1000);
  }
  display.setTextColor(SSD1306_WHITE);
  applyBrightness();
#ifdef XONRA_TFT
  applyScreenColors();  // themed splash screen
#endif

  WiFi.mode(WIFI_STA);
  wifiNoSleep();
  wifiJoin(curSsid, curPass);
  startClock(TIME_ZONE);

  if (prefs.anim) splash();
  else startupChime();
  memset(lastFrame, 0, FRAME_BYTES);
}

void loop() {
  readButton();
#ifdef XONRA_TFT
  updateSpeedTest();
#endif
  updateSnake();
  updateNet();
  updateStore();
  updateFw();
  updateWater();
  if (scriptExitReq) { scriptExitReq = false; goHome(); }

  if (millis() - lastDraw < FRAME_MS) return;
  lastDraw = millis();

  if (transActive) {
    stepTransition();
    return;
  }
#ifdef XONRA_TFT
  if (app == APP_HOME) {  // full-colour launcher draws directly to the TFT, not via the 1-bit frame
    if (!waterAlarm) { drawLauncherTFT(); return; }
    launcherNeedFull = true;  // the alarm takes over the picture; repaint the launcher when it clears
  }
#endif
  if (app == APP_GAME) stepGame();
  drawFrame();
  // Line along the top fills while you hold, showing the Home gesture is coming
  if (pressed && !longDone && app != APP_HOME) {
    unsigned long held = millis() - pressStart;
    if (held >= LONG_PRESS_MS) {
      unsigned long w = (held - LONG_PRESS_MS) * SCREEN_WIDTH / (HOME_PRESS_MS - LONG_PRESS_MS);
      display.fillRect(0, 0, w > SCREEN_WIDTH ? SCREEN_WIDTH : (int)w, 2, SSD1306_WHITE);
    }
  }
  display.display();
  memcpy(lastFrame, display.getBuffer(), FRAME_BYTES);
}
