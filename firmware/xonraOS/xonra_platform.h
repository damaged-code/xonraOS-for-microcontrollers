// Everything that differs between the boards xonraOS runs on: the ESP8266 NodeMCU and the ESP32-S3.
// The rest of the sketch uses the names below, so pins and chip-specific calls live only here.
//
// ESP32-S3 (N16R8 dev board) wiring, touchscreen build. All pins are on one side of the board and
// avoid flash/PSRAM (26-37), boot (0, 3, 45, 46), USB (19, 20), serial (43, 44) and RGB LED (38, 48):
//   Screen: VCC 3V3, GND GND, LED 3V3, CS 10, RESET 14, DC 9, SDI(MOSI) 11, SCK 12, SDO(MISO) 13
//   Touch:  T_CLK 12, T_DIN 11, T_DO 13, T_CS 8
//   Buzzer 5, optional button 4 (to GND), potentiometer / water sensor 6.
//   Pins are 3.3 V only: never connect a 5 V signal.
// OLED build on the ESP32-S3: SDA 17, SCL 18, main button 4, second button 7, buzzer 5.
#pragma once
#include <Arduino.h>

#if defined(ESP32)
// ---------- ESP32-S3 ----------
#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <esp_sleep.h>

typedef WebServer XWebServer;

const int PIN_TFT_SCK = 12, PIN_TFT_MISO = 13, PIN_TFT_MOSI = 11;
const int PIN_TFT_CS = 10, PIN_TFT_DC = 9, PIN_TFT_RST = 14, PIN_TOUCH_CS = 8;
const int PIN_OLED_SDA = 17, PIN_OLED_SCL = 18;
const int PIN_ANALOG = 6;  // ADC1, so it keeps working while Wi-Fi is on
const int BUTTON_PIN = 4;
const int BUZZER_PIN = 5;
#ifdef XONRA_TFT
const int HOME_BTN = -1;  // touch replaces the second button
#else
const int HOME_BTN = 7;
#endif

// Wi-Fi updates are off here: the server's xonraos.bin is an ESP8266 build and must never be
// installed on this chip. Update over USB until the ESP32-S3 has its own signed release files.
#define XONRA_OTA 0

struct FsUsage { size_t totalBytes, usedBytes; };

inline void platformBegin() { analogReadResolution(10); }  // 0..1023 like the ESP8266
inline bool fsBegin() { return LittleFS.begin(true); }     // true = format on the first run
inline bool fsUsage(FsUsage& u) {
  u.totalBytes = LittleFS.totalBytes();
  u.usedBytes = LittleFS.usedBytes();
  return u.totalBytes > 0;
}
inline void wifiNoSleep() { WiFi.setSleep(false); }
// The ESP32 refuses new Wi-Fi settings or a scan while it is still trying to connect: stop that first
inline void wifiJoin(const char* ssid, const char* pass) {
  WiFi.disconnect();
  WiFi.begin(ssid, pass);
}
inline void wifiBeforeScan() {
  if (WiFi.status() != WL_CONNECTED) WiFi.disconnect();
}
inline void startClock(const char* tz) { configTzTime(tz, "pool.ntp.org", "time.google.com"); }
// This core always reports 0 bytes of send room, so offer a fixed chunk (write() waits if needed)
inline int sendRoom(WiFiClient& c) { return c.connected() ? 512 : 0; }
// Tones queue up on this core; drop the old one so a new sound replaces it, as on the ESP8266
inline void buzz(int freq, int ms) {
  static bool used = false;
  if (used) noTone(BUZZER_PIN);
  used = true;
  tone(BUZZER_PIN, freq, ms);
}
inline void buzzOff() { noTone(BUZZER_PIN); }
inline void chipOff() {  // until reset or power cycle
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(50);
  esp_deep_sleep_start();
}

#else
// ---------- ESP8266 NodeMCU ----------
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266httpUpdate.h>
#include <LittleFS.h>

typedef ESP8266WebServer XWebServer;

const int PIN_TFT_CS = D8, PIN_TFT_DC = D1, PIN_TFT_RST = D2, PIN_TOUCH_CS = D0;
const int PIN_OLED_SDA = D2, PIN_OLED_SCL = D1;
const int PIN_ANALOG = A0;
#ifdef XONRA_TFT
const int BUTTON_PIN = D3;  // main button (optional: the NEXT touch button does the same)
const int HOME_BTN = -1;    // no second button: BACK / SELECT / HOME are touch buttons
const int BUZZER_PIN = D4;  // buzzer: + to D4, - to GND
#else
const int BUTTON_PIN = D3;  // main button (GPIO0: do not hold at reset or the board enters flash mode)
const int HOME_BTN = D4;    // second button (GPIO2, see Settings > D6 button; do not hold at reset)
const int BUZZER_PIN = D7;  // buzzer: + to D7, - to GND
#endif

#define XONRA_OTA 1

typedef FSInfo FsUsage;

inline void platformBegin() {}
inline bool fsBegin() {
  if (LittleFS.begin()) return true;
  LittleFS.format();  // first run
  return LittleFS.begin();
}
inline bool fsUsage(FsUsage& u) { return LittleFS.info(u); }
inline void wifiNoSleep() { WiFi.setSleepMode(WIFI_NONE_SLEEP); }
inline void wifiJoin(const char* ssid, const char* pass) { WiFi.begin(ssid, pass); }
inline void wifiBeforeScan() {}
inline void startClock(const char* tz) { configTime(tz, "pool.ntp.org", "time.google.com"); }
inline int sendRoom(WiFiClient& c) { return c.availableForWrite(); }
inline void buzz(int freq, int ms) { tone(BUZZER_PIN, freq, ms); }
inline void buzzOff() {
  noTone(BUZZER_PIN);
  digitalWrite(BUZZER_PIN, LOW);
}
inline void chipOff() {  // until reset or power cycle
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();
  delay(50);
  ESP.deepSleep(0);
}
#endif
