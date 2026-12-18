/*
  Air Sensor - BME680 on an ESP32 Dev board
  ------------------------------------------
  Reads every value the BME680 gives (through Bosch BSEC2), works out the
  extra values (dew point, absolute humidity, feels like, sea-level pressure,
  altitude, 3-hour pressure trend), keeps 24 hours of history, and serves a
  web panel at http://airsensor.local

  Libraries (Arduino IDE > Tools > Manage Libraries):
    - "BSEC2 Software Library" by Bosch Sensortec
    - "BME68x Sensor library" by Bosch Sensortec (installs with BSEC2)
  Board: "ESP32 Dev Module" (esp32 by Espressif Systems)

  Wiring: the sketch finds the sensor by itself. It tries GPIO 21 (SDA) and
  GPIO 22 (SCL) first, then every other usable pin pair, at I2C address
  0x76 and 0x77. The pins it found are shown on the panel and in Serial Monitor.

  Wi-Fi: type your network below, or leave it empty. With no network saved,
  the board opens a hotspot called "AirSensor-Setup": join it on your phone
  and pick your Wi-Fi on the page that opens.
*/

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <Wire.h>
#include <bsec2.h>
#include "panel.h"

// ---------- your settings ----------
const char *WIFI_SSID = "";      // optional: your Wi-Fi name
const char *WIFI_PASS = "";      // optional: your Wi-Fi password
const char *HOSTNAME  = "airsensor";   // panel address: http://airsensor.local
// -----------------------------------

// Bosch configuration for the BME680: 3.3 V, reading every 3 s, 4-day calibration window
const uint8_t BSEC_CONFIG_680[] = {
#include "config/bme680/bme680_iaq_33v_3s_4d/bsec_iaq.txt"
};

#define SAMPLE_RATE   BSEC_SAMPLE_RATE_LP     // one reading every 3 seconds
#define HIST_N        1440                    // 24 h of one-minute points
#define STATE_EVERY   (6UL * 3600UL * 1000UL) // save calibration every 6 h

Bsec2 bsec;
WebServer server(80);
DNSServer dns;
Preferences prefs;

// ---------- live values ----------
struct Reading {
  bool ready = false;
  float iaq = 0, siaq = 0, co2 = 0, voc = 0;
  int iaqAcc = 0;
  float t = 0, tRaw = 0, h = 0, hRaw = 0, p = 0;   // p in hPa
  float gas = 0, gasComp = 0, gasPct = NAN;
  bool stab = false, runin = false;
  uint32_t at = 0;
} R;

// ---------- settings ----------
String devName = "Air Sensor";
float tempOffset = TEMP_OFFSET_LP;   // degrees C subtracted (heat from the board)
float elevation = 0;                 // metres above sea level
int sdaPin = -1, sclPin = -1;
uint8_t i2cAddr = 0;
const char *chipName = "BME680";
bool apMode = false;

// ---------- history (one point a minute, ring buffer) ----------
struct Point { int16_t t, h, iaq, co2, voc; uint16_t p; uint32_t gas; };
Point hist[HIST_N];
int histHead = 0, histCount = 0;
uint32_t lastHist = 0, lastState = 0;
// one-minute averages
double accT, accH, accP, accIaq, accCo2, accVoc, accGas; int accN = 0;

// ================= maths =================
float dewPoint(float t, float rh) {
  const float a = 17.62, b = 243.12;
  float g = log(max(rh, 1.0f) / 100.0f) + a * t / (b + t);
  return b * g / (a - g);
}
float absHumidity(float t, float rh) {  // g/m3
  return 6.112f * exp(17.67f * t / (t + 243.5f)) * rh * 2.1674f / (273.15f + t);
}
float feelsLike(float t, float rh) {    // Australian apparent temperature, still indoor air
  float e = rh / 100.0f * 6.105f * exp(17.27f * t / (237.7f + t));
  return t + 0.33f * e - 4.0f;
}
float seaLevel(float p) { return p / pow(1.0f - elevation / 44330.0f, 5.255f); }
float altitudeStd(float p) { return 44330.0f * (1.0f - pow(p / 1013.25f, 0.1903f)); }

// ================= finding the sensor =================
bool probe(int sda, int scl, uint8_t &addrOut) {
  Wire.end();
  if (!Wire.begin(sda, scl, 100000)) return false;
  Wire.setTimeOut(20);
  for (uint8_t a : {0x77, 0x76}) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() != 0) continue;
    Wire.beginTransmission(a); Wire.write(0xD0); Wire.endTransmission(false);
    if (Wire.requestFrom((int)a, 1) == 1 && Wire.read() == 0x61) {   // BME680 / BME688 chip id
      Wire.beginTransmission(a); Wire.write(0xF0); Wire.endTransmission(false);
      uint8_t variant = (Wire.requestFrom((int)a, 1) == 1) ? Wire.read() : 0;
      chipName = variant == 1 ? "BME688" : "BME680";
      addrOut = a;
      return true;
    }
  }
  return false;
}

bool findSensor() {
  int savedSda = prefs.getInt("sda", -1), savedScl = prefs.getInt("scl", -1);
  if (savedSda >= 0 && probe(savedSda, savedScl, i2cAddr)) { sdaPin = savedSda; sclPin = savedScl; return true; }
  if (probe(21, 22, i2cAddr)) { sdaPin = 21; sclPin = 22; }
  else {
    const int pins[] = {21, 22, 19, 23, 18, 5, 17, 16, 4, 0, 2, 15, 13, 12, 14, 27, 26, 25, 33, 32};
    for (int s : pins) {
      for (int c : pins) {
        if (s == c) continue;
        if (probe(s, c, i2cAddr)) { sdaPin = s; sclPin = c; goto found; }
      }
    }
    return false;
  }
found:
  prefs.putInt("sda", sdaPin); prefs.putInt("scl", sclPin);
  return true;
}

// ================= BSEC =================
void onData(const bme68xData data, const bsecOutputs outputs, const Bsec2 b) {
  for (uint8_t i = 0; i < outputs.nOutputs; i++) {
    const bsecData &o = outputs.output[i];
    switch (o.sensor_id) {
      case BSEC_OUTPUT_IAQ:              R.iaq = o.signal; R.iaqAcc = o.accuracy; break;
      case BSEC_OUTPUT_STATIC_IAQ:       R.siaq = o.signal; break;
      case BSEC_OUTPUT_CO2_EQUIVALENT:   R.co2 = o.signal; break;
      case BSEC_OUTPUT_BREATH_VOC_EQUIVALENT: R.voc = o.signal; break;
      case BSEC_OUTPUT_RAW_TEMPERATURE:  R.tRaw = o.signal; break;
      case BSEC_OUTPUT_RAW_HUMIDITY:     R.hRaw = o.signal; break;
      case BSEC_OUTPUT_RAW_PRESSURE:     R.p = o.signal; break;           // BSEC2 gives hPa
      case BSEC_OUTPUT_RAW_GAS:          R.gas = o.signal; break;
      case BSEC_OUTPUT_COMPENSATED_GAS:  R.gasComp = o.signal; break;
      case BSEC_OUTPUT_GAS_PERCENTAGE:   R.gasPct = o.signal; break;
      case BSEC_OUTPUT_STABILIZATION_STATUS: R.stab = o.signal > 0.5f; break;
      case BSEC_OUTPUT_RUN_IN_STATUS:    R.runin = o.signal > 0.5f; break;
      case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE: R.t = o.signal; break;
      case BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY:    R.h = o.signal; break;
    }
  }
  R.ready = true; R.at = millis();
  accT += R.t; accH += R.h; accP += R.p; accIaq += R.iaq; accCo2 += R.co2; accVoc += R.voc; accGas += R.gas; accN++;

  Serial.printf("T %.2f C  RH %.1f %%  P %.1f hPa  Gas %.0f ohm  IAQ %.0f (acc %d)  CO2 %.0f ppm  VOC %.2f ppm\n",
                R.t, R.h, R.p, R.gas, R.iaq, R.iaqAcc, R.co2, R.voc);
}

void loadState() {
  static uint8_t st[BSEC_MAX_STATE_BLOB_SIZE];
  if (prefs.getBytesLength("bsec") == BSEC_MAX_STATE_BLOB_SIZE) {
    prefs.getBytes("bsec", st, BSEC_MAX_STATE_BLOB_SIZE);
    if (bsec.setState(st)) Serial.println("Calibration restored");
  }
}
void saveState() {
  static uint8_t st[BSEC_MAX_STATE_BLOB_SIZE];
  if (R.iaqAcc >= 3 && bsec.getState(st)) {
    prefs.putBytes("bsec", st, BSEC_MAX_STATE_BLOB_SIZE);
    Serial.println("Calibration saved");
  }
}

bool startBsec() {
  if (!bsec.begin(i2cAddr, Wire)) { Serial.printf("BSEC begin failed: %d / %d\n", bsec.status, bsec.sensor.status); return false; }
  if (strcmp(chipName, "BME680") == 0 && !bsec.setConfig(BSEC_CONFIG_680))
    Serial.printf("BSEC config warning: %d\n", bsec.status);
  loadState();
  bsec.setTemperatureOffset(tempOffset);

  bsecSensor full[] = {
    BSEC_OUTPUT_IAQ, BSEC_OUTPUT_STATIC_IAQ, BSEC_OUTPUT_CO2_EQUIVALENT, BSEC_OUTPUT_BREATH_VOC_EQUIVALENT,
    BSEC_OUTPUT_RAW_TEMPERATURE, BSEC_OUTPUT_RAW_PRESSURE, BSEC_OUTPUT_RAW_HUMIDITY, BSEC_OUTPUT_RAW_GAS,
    BSEC_OUTPUT_STABILIZATION_STATUS, BSEC_OUTPUT_RUN_IN_STATUS,
    BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_TEMPERATURE, BSEC_OUTPUT_SENSOR_HEAT_COMPENSATED_HUMIDITY,
    BSEC_OUTPUT_COMPENSATED_GAS, BSEC_OUTPUT_GAS_PERCENTAGE };
  if (!bsec.updateSubscription(full, ARRAY_LEN(full), SAMPLE_RATE) || bsec.status < BSEC_OK) {
    // some library builds don't offer compensated gas / gas percentage: drop them and retry
    Serial.println("Full output list refused, retrying without gas percentage");
    if (!bsec.updateSubscription(full, ARRAY_LEN(full) - 2, SAMPLE_RATE)) {
      Serial.printf("BSEC subscription failed: %d\n", bsec.status); return false;
    }
  }
  bsec.attachCallback(onData);
  Serial.printf("BSEC %d.%d.%d.%d running\n", bsec.version.major, bsec.version.minor,
                bsec.version.major_bugfix, bsec.version.minor_bugfix);
  return true;
}

// ================= history =================
void addHistory() {
  if (!accN) return;
  Point &q = hist[histHead];
  q.t = lround(accT / accN * 10); q.h = lround(accH / accN * 10); q.p = lround(accP / accN * 10);
  q.iaq = lround(accIaq / accN); q.co2 = lround(accCo2 / accN); q.voc = lround(accVoc / accN * 100);
  q.gas = lround(accGas / accN);
  histHead = (histHead + 1) % HIST_N; if (histCount < HIST_N) histCount++;
  accT = accH = accP = accIaq = accCo2 = accVoc = accGas = 0; accN = 0;
}
const Point *histAt(int i) { // i = 0 oldest
  return &hist[(histHead - histCount + i + HIST_N) % HIST_N];
}
float trend3h() {
  if (histCount < 180) return NAN;
  return R.p - histAt(histCount - 180)->p / 10.0f;
}

// ================= web =================
String num(float v, int d) { return isnan(v) ? String("null") : String(v, d); }

void sendData() {
  String j; j.reserve(900);
  j += "{\"ready\":"; j += R.ready ? "true" : "false";
  j += ",\"found\":"; j += sdaPin >= 0 ? "true" : "false";
  j += ",\"name\":\"" + devName + "\"";
  j += ",\"iaq\":" + num(R.iaq, 1) + ",\"siaq\":" + num(R.siaq, 1) + ",\"iaqAcc\":" + String(R.iaqAcc);
  j += ",\"co2\":" + num(R.co2, 0) + ",\"voc\":" + num(R.voc, 3);
  j += ",\"t\":" + num(R.t, 2) + ",\"tRaw\":" + num(R.tRaw, 2) + ",\"h\":" + num(R.h, 2) + ",\"hRaw\":" + num(R.hRaw, 2);
  j += ",\"p\":" + num(R.p, 2) + ",\"slp\":" + num(seaLevel(R.p), 2) + ",\"alt\":" + num(altitudeStd(R.p), 0);
  j += ",\"trend3h\":" + num(trend3h(), 2);
  j += ",\"gas\":" + num(R.gas, 0) + ",\"gasComp\":" + num(R.gasComp, 3) + ",\"gasPct\":" + num(R.gasPct, 1);
  j += ",\"dew\":" + num(dewPoint(R.t, R.h), 2) + ",\"ah\":" + num(absHumidity(R.t, R.h), 2) + ",\"feels\":" + num(feelsLike(R.t, R.h), 2);
  j += ",\"stab\":" + String(R.stab ? 1 : 0) + ",\"runin\":" + String(R.runin ? 1 : 0);
  j += ",\"offset\":" + num(tempOffset, 2) + ",\"elev\":" + num(elevation, 0);
  char a[8]; snprintf(a, sizeof a, "0x%02X", i2cAddr);
  j += ",\"chip\":\"" + String(chipName) + "\",\"addr\":\"" + a + "\",\"sda\":" + String(sdaPin) + ",\"scl\":" + String(sclPin);
  j += ",\"bsec\":\"" + String(bsec.version.major) + "." + bsec.version.minor + "." + bsec.version.major_bugfix + "." + bsec.version.minor_bugfix + "\"";
  j += ",\"ssid\":\"" + WiFi.SSID() + "\",\"rssi\":" + String(WiFi.RSSI());
  j += ",\"host\":\"" + String(HOSTNAME) + "\",\"ip\":\"" + WiFi.localIP().toString() + "\"";
  j += ",\"age\":" + String(millis() - R.at) + ",\"up\":" + String(millis() / 1000) + ",\"heap\":" + String(ESP.getFreeHeap()) + "}";
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", j);
}

void sendHistory() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "application/json", "");
  // "now" lets the page place the points in time without a real-time clock on the board
  uint32_t sinceLast = (millis() - lastHist) / 1000;
  server.sendContent("{\"step\":60,\"ago\":" + String(sinceLast) + ",\"n\":" + String(histCount));
  const char *keys[] = {"t", "h", "p", "iaq", "co2", "voc", "gas"};
  for (int k = 0; k < 7; k++) {
    String s = ",\""; s += keys[k]; s += "\":[";
    for (int i = 0; i < histCount; i++) {
      const Point *q = histAt(i);
      if (i) s += ',';
      switch (k) {
        case 0: s += String(q->t / 10.0f, 1); break;
        case 1: s += String(q->h / 10.0f, 1); break;
        case 2: s += String(q->p / 10.0f, 1); break;
        case 3: s += String(q->iaq); break;
        case 4: s += String(q->co2); break;
        case 5: s += String(q->voc / 100.0f, 2); break;
        case 6: s += String(q->gas); break;
      }
      if (s.length() > 1200) { server.sendContent(s); s = ""; }
    }
    s += "]"; server.sendContent(s);
  }
  server.sendContent("}");
  server.sendContent("");
}

void sendCsv() {
  server.sendHeader("Content-Disposition", "attachment; filename=air-sensor-24h.csv");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/csv", "");
  server.sendContent("minutes_ago,temperature_c,humidity_pct,pressure_hpa,iaq,co2_ppm,voc_ppm,gas_ohm\n");
  String s;
  for (int i = 0; i < histCount; i++) {
    const Point *q = histAt(i);
    s += String(histCount - 1 - i) + "," + String(q->t / 10.0f, 1) + "," + String(q->h / 10.0f, 1) + "," +
         String(q->p / 10.0f, 1) + "," + q->iaq + "," + q->co2 + "," + String(q->voc / 100.0f, 2) + "," + q->gas + "\n";
    if (s.length() > 1200) { server.sendContent(s); s = ""; }
  }
  server.sendContent(s);
  server.sendContent("");
}

void saveSettings() {
  bool restart = false;
  if (server.hasArg("name")) { devName = server.arg("name").substring(0, 31); devName.replace("\"", "'"); prefs.putString("name", devName); }
  if (server.hasArg("elev")) { elevation = server.arg("elev").toFloat(); prefs.putFloat("elev", elevation); }
  if (server.hasArg("offset")) {
    float o = constrain(server.arg("offset").toFloat(), 0.0f, 15.0f);
    if (fabs(o - tempOffset) > 0.01f) { tempOffset = o; prefs.putFloat("offset", o); restart = true; }
  }
  server.send(200, "application/json", restart ? "{\"ok\":1,\"restart\":1}" : "{\"ok\":1}");
  if (restart) { saveState(); delay(500); ESP.restart(); }
}

// ---------- Wi-Fi setup page (hotspot mode) ----------
const char SETUP_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html><html><head><meta name=viewport content="width=device-width,initial-scale=1">
<title>Air Sensor setup</title><style>body{background:#0f0d0b;color:#f3ece3;font:16px system-ui;max-width:420px;margin:0 auto;padding:24px}
h1{font:italic 28px Georgia,serif}input,select,button{width:100%;font:16px system-ui;padding:11px;margin:6px 0 14px;border-radius:10px;border:1px solid #2e2924;background:#1a1714;color:#f3ece3;box-sizing:border-box}
button{background:#f0a43a;color:#1a1208;font-weight:600;border:0}p{color:#b9ad9f}</style></head><body>
<h1>Air Sensor setup</h1><p>Pick your home Wi-Fi. The ESP32 only works on 2.4 GHz networks.</p>
<form method=post action=/save><label>Network</label><select name=s>%OPTS%</select>
<label>Or type the name</label><input name=s2 placeholder="Wi-Fi name">
<label>Password</label><input name=p type=password><button>Connect</button></form></body></html>)HTML";

void setupPage() {
  String opts;
  int n = WiFi.scanComplete();
  if (n < 0) { n = WiFi.scanNetworks(); }
  for (int i = 0; i < n; i++) {
    String s = WiFi.SSID(i); if (!s.length() || opts.indexOf(">" + s + "<") >= 0) continue;
    s.replace("<", "&lt;");
    opts += "<option>" + s + "</option>";
  }
  String page = FPSTR(SETUP_PAGE); page.replace("%OPTS%", opts);
  server.send(200, "text/html", page);
}
void setupSave() {
  String s = server.arg("s2").length() ? server.arg("s2") : server.arg("s");
  prefs.putString("ssid", s); prefs.putString("pass", server.arg("p"));
  server.send(200, "text/html", "<body style='background:#0f0d0b;color:#f3ece3;font:18px system-ui;padding:24px'>"
              "Saved. The sensor is joining <b>" + s + "</b>.<br><br>Join your home Wi-Fi again and open "
              "<b>http://" + String(HOSTNAME) + ".local</b></body>");
  delay(1500); ESP.restart();
}

bool connectWifi() {
  String ssid = prefs.getString("ssid", WIFI_SSID), pass = prefs.getString("pass", WIFI_PASS);
  if (!ssid.length()) return false;
  WiFi.mode(WIFI_STA); WiFi.setHostname(HOSTNAME);
  WiFi.begin(ssid.c_str(), pass.c_str());
  Serial.printf("Joining Wi-Fi \"%s\"", ssid.c_str());
  for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED; i++) { delay(500); Serial.print('.'); }
  Serial.println();
  return WiFi.status() == WL_CONNECTED;
}

void startHotspot() {
  apMode = true;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP("AirSensor-Setup");
  dns.start(53, "*", WiFi.softAPIP());
  WiFi.scanNetworks(true);
  Serial.printf("Hotspot \"AirSensor-Setup\" open, page at http://%s\n", WiFi.softAPIP().toString().c_str());
}

// ================= setup / loop =================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\nAir Sensor starting");
  prefs.begin("airsensor", false);
  devName = prefs.getString("name", devName);
  tempOffset = prefs.getFloat("offset", tempOffset);
  elevation = prefs.getFloat("elev", elevation);

  if (findSensor()) {
    Serial.printf("Found %s at 0x%02X on SDA %d, SCL %d\n", chipName, i2cAddr, sdaPin, sclPin);
    startBsec();
  } else {
    Serial.println("No BME680 found. Check the solder joints: VCC to 3V3, GND to GND, SDA and SCL to two GPIO pins.");
  }

  if (!connectWifi()) startHotspot();
  else Serial.printf("Wi-Fi OK, panel at http://%s.local  (http://%s)\n", HOSTNAME, WiFi.localIP().toString().c_str());
  MDNS.begin(HOSTNAME);
  MDNS.addService("http", "tcp", 80);

  server.on("/", HTTP_GET, [] {
    if (apMode) return setupPage();
    server.sendHeader("Content-Encoding", "gzip");
    server.send_P(200, "text/html", (const char *)PANEL_GZ, PANEL_GZ_LEN);
  });
  server.on("/save", HTTP_POST, setupSave);
  server.on("/api/data", HTTP_GET, sendData);
  server.on("/api/history", HTTP_GET, sendHistory);
  server.on("/api/history.csv", HTTP_GET, sendCsv);
  server.on("/api/settings", HTTP_POST, saveSettings);
  server.on("/api/wifi-reset", HTTP_POST, [] {
    prefs.remove("ssid"); prefs.remove("pass");
    server.send(200, "application/json", "{\"ok\":1}");
    delay(500); ESP.restart();
  });
  server.onNotFound([] {   // captive portal: send every unknown page to setup
    if (apMode) { server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/"); server.send(302); }
    else server.send(404, "text/plain", "Not found");
  });
  server.begin();
  lastHist = lastState = millis();
}

void loop() {
  if (sdaPin >= 0 && !bsec.run()) {
    static uint32_t lastErr = 0;
    if (millis() - lastErr > 10000) { lastErr = millis(); Serial.printf("BSEC status %d, sensor %d\n", bsec.status, bsec.sensor.status); }
  }
  server.handleClient();
  if (apMode) dns.processNextRequest();
  if (millis() - lastHist >= 60000) { lastHist += 60000; addHistory(); }
  if (millis() - lastState >= STATE_EVERY) { lastState = millis(); saveState(); }
  if (!apMode && WiFi.status() != WL_CONNECTED) {
    static uint32_t lastTry = 0;
    if (millis() - lastTry > 30000) { lastTry = millis(); WiFi.reconnect(); }
  }
}
