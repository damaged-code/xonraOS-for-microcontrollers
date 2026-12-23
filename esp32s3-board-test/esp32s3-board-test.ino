// First test for the ESP32-S3 board, before xonraOS. It needs no Wi-Fi and no secrets.
// It shows which chip, flash and PSRAM the board really has (on the screen and on serial, 115200),
// beeps once, and then draws a dot wherever you touch. Raw touch numbers go to serial.
//
// Wiring is the same as xonraOS: see firmware/xonraOS/xonra_platform.h.
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
#include <XPT2046_Touchscreen.h>

const int SCK_PIN = 12, MISO_PIN = 13, MOSI_PIN = 11;
const int CS_PIN = 10, DC_PIN = 9, RST_PIN = 14, TOUCH_CS_PIN = 8;
const int BUZZER = 5, BUTTON = 4, ANALOG_PIN = 6;

Adafruit_ILI9341 tft(CS_PIN, DC_PIN, RST_PIN);
XPT2046_Touchscreen ts(TOUCH_CS_PIN);

void line(uint16_t colour, const String& s) {
  tft.setTextColor(colour);
  tft.println(s);
  Serial.println(s);
}

void setup() {
  Serial.begin(115200);
  delay(500);
  pinMode(BUTTON, INPUT_PULLUP);
  pinMode(TOUCH_CS_PIN, OUTPUT);
  digitalWrite(TOUCH_CS_PIN, HIGH);
  analogReadResolution(10);

  SPI.begin(SCK_PIN, MISO_PIN, MOSI_PIN);
  tft.begin(40000000);
  tft.setRotation(1);
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextSize(2);
  ts.begin();
  ts.setRotation(1);

  unsigned flashMb = ESP.getFlashChipSize() / 1048576;
  unsigned psramMb = (ESP.getPsramSize() + 524288) / 1048576;
  line(ILI9341_CYAN, "ESP32-S3 board test");
  line(ILI9341_WHITE, String(ESP.getChipModel()) + " rev " + ESP.getChipRevision());
  line(ILI9341_WHITE, String(ESP.getChipCores()) + " cores " + ESP.getCpuFreqMHz() + " MHz");
  line(flashMb >= 16 ? ILI9341_GREEN : ILI9341_RED, "Flash " + String(flashMb) + " MB (want 16)");
  line(psramMb >= 8 ? ILI9341_GREEN : ILI9341_RED, "PSRAM " + String(psramMb) + " MB (want 8)");
  line(ILI9341_YELLOW, "Touch the screen");
  tone(BUZZER, 1500, 150);
}

void loop() {
  static unsigned long last = 0;
  if (ts.touched()) {
    TS_Point p = ts.getPoint();
    int x = constrain(map(p.x, 300, 3800, 0, 320), 0, 319);
    int y = constrain(map(p.y, 300, 3800, 0, 240), 0, 239);
    tft.fillCircle(x, y, 2, ILI9341_YELLOW);
    if (millis() - last > 150) {
      last = millis();
      Serial.printf("touch raw %d,%d -> %d,%d\n", p.x, p.y, x, y);
    }
  }
  static unsigned long info = 0;
  if (millis() - info > 1000) {  // button and analog pin once a second
    info = millis();
    Serial.printf("button %s  analog %d\n", digitalRead(BUTTON) == LOW ? "down" : "up", analogRead(ANALOG_PIN));
  }
  delay(5);
}
