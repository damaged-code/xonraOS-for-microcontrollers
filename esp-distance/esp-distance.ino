#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>

const char* WIFI_SSID = "YOUR_WIFI";
const char* WIFI_PASS = "YOUR_PASSWORD";

#define TRIG D5
#define ECHO D6
#define BUZZ D7

Adafruit_SSD1306 oled(128, 64, &Wire, -1);
ESP8266WebServer server(80);

float lastCm = -1;

float readOnce() {
  digitalWrite(TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(TRIG, LOW);
  unsigned long t = pulseIn(ECHO, HIGH, 30000);
  if (t == 0) return -1;
  return t * 0.0343 / 2;
}

// Median of 5 readings rejects spikes
float readCm() {
  float v[5];
  for (int i = 0; i < 5; i++) { v[i] = readOnce(); delay(10); }
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4 - i; j++)
      if (v[j] > v[j + 1]) { float t = v[j]; v[j] = v[j + 1]; v[j + 1] = t; }
  return v[2];
}

void handleRoot() {
  String html =
    "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>Distance</title>"
    "<body style='font-family:sans-serif;text-align:center;margin-top:20vh'>"
    "<h1 id=d style='font-size:5rem'>--</h1><p>cm</p>"
    "<script>setInterval(()=>fetch('/cm').then(r=>r.text()).then(t=>"
    "d.textContent=t<0?'---':Math.round(t)),500)</script>";
  server.send(200, "text/html", html);
}

void handleCm() {
  server.send(200, "text/plain", String(lastCm, 1));
}

void setup() {
  pinMode(TRIG, OUTPUT);
  pinMode(ECHO, INPUT);
  pinMode(BUZZ, OUTPUT);
  Wire.begin(D2, D1);
  oled.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  oled.setTextColor(SSD1306_WHITE);

  oled.clearDisplay();
  oled.setCursor(0, 0);
  oled.print("Connecting WiFi...");
  oled.display();

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) delay(250);

  server.on("/", handleRoot);
  server.on("/cm", handleCm);
  server.begin();
}

void loop() {
  server.handleClient();
  lastCm = readCm();

  oled.clearDisplay();
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "No WiFi");
  oled.setTextSize(3);
  oled.setCursor(0, 24);
  if (lastCm < 0) oled.print("---");
  else { oled.print(lastCm, 0); oled.setTextSize(1); oled.print(" cm"); }
  oled.display();

  if (lastCm > 0 && lastCm < 50) {
    digitalWrite(BUZZ, HIGH); delay(40);
    digitalWrite(BUZZ, LOW);
    delay(map((long)lastCm, 2, 50, 40, 600));
  } else {
    digitalWrite(BUZZ, LOW);
    delay(100);
  }
}
