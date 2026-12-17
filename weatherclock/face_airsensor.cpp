// weatherbox: Indoor air face. Readings from the BME680 "Air Sensor" (ESP32 on the same Wi-Fi, http://airsensor.local),
// which the clock reads itself every minute: the Bosch air quality index (IAQ) on a ring gauge, temperature, humidity,
// pressure with its 3-hour trend and dew point, then CO2 and VOC with bars.
// Animation: the ring sweeps up to the reading and the number counts up when the face comes on, then a spark runs
// along the ring every few seconds; the CO2 and VOC bars fill up and a glint slides along them; the "live" dot breathes.
// Numbers in Outfit, words in the pixel font.
#include "ui_kit.h"

// ---------- scales ----------
// IAQ colour along the ring (0..350): green, yellow, orange, red, purple, blended in between
static uint16_t iaqColor(int v) {
  static const int16_t AT[7] = {0, 50, 100, 150, 200, 250, 350};
  static const uint16_t COL[7] = {uiRgb(40, 200, 150), uiRgb(62, 207, 122), uiRgb(180, 220, 60), uiRgb(255, 205, 50),
                                  uiRgb(255, 140, 40), uiRgb(255, 70, 60), uiRgb(190, 90, 255)};
  if (v <= 0) return COL[0];
  for (int i = 1; i < 7; i++)
    if (v <= AT[i]) return mix16(COL[i - 1], COL[i], (v - AT[i - 1]) * 16 / (AT[i] - AT[i - 1]));
  return COL[6];
}
// Bosch's IAQ bands, in words that fit under the ring
static const char *iaqWord(int v) {
  return v <= 50 ? "Excellent" : v <= 100 ? "Good" : v <= 150 ? "Fair" : v <= 200 ? "Moderate" : v <= 250 ? "Poor" : v <= 350 ? "Very poor" : "Extreme";
}
static const uint16_t AIR_GOOD = uiRgb(62, 207, 122), AIR_OK = uiRgb(180, 220, 60), AIR_MEH = uiRgb(255, 150, 40),
                      AIR_BAD = uiRgb(255, 70, 60), AIR_CAL = uiRgb(255, 196, 40), AIR_HUM = uiRgb(90, 170, 255);
static uint16_t co2Color(int ppm) { return ppm < 800 ? AIR_GOOD : ppm < 1000 ? AIR_OK : ppm < 1500 ? AIR_MEH : AIR_BAD; }
static const char *co2Word(int ppm) { return ppm < 800 ? "Fresh" : ppm < 1000 ? "OK" : ppm < 1500 ? "Stuffy" : "Open a window"; }
static uint16_t vocColor(int v100) { return v100 < 50 ? AIR_GOOD : v100 < 100 ? AIR_OK : v100 < 300 ? AIR_MEH : AIR_BAD; }
static const char *vocWord(int v100) { return v100 < 50 ? "Low" : v100 < 100 ? "Normal" : v100 < 300 ? "Raised" : "High"; }
static int co2Fill(int ppm, int w) { return ppm <= 400 ? 0 : ppm >= 2000 ? w : (ppm - 400) * w / 1600; }
static int vocFill(int v100, int w) {  // log scale, 0 to 10 ppm
  if (v100 <= 0) return 0;
  const float f = log10f(1 + v100 / 100.0f) / log10f(11.0f);
  return f >= 1 ? w : (int)(f * w);
}

// ---------- animation clock ----------
static uint32_t airMs = 0, airIntroAt = 0;
static const uint32_t AIR_INTRO_MS = 1400, AIR_SPARK_EVERY = 3200, AIR_SPARK_MS = 1100;
static float airIntro() {  // 0 -> 1 while the face comes on (ease out); 1 in still previews
  if (!airMs || !airIntroAt || airMs - airIntroAt >= AIR_INTRO_MS) return 1;
  const float u = 1 - (airMs - airIntroAt) / (float)AIR_INTRO_MS;
  return 1 - u * u * u;
}
static bool airIntroOn() { return airMs && airIntroAt && airMs - airIntroAt < AIR_INTRO_MS + 100; }

// "23.4" in Outfit (the font has no dot: drawn by hand). Returns the width.
static int decWidth(int v10, int h) {
  char a[8], b[4];
  snprintf(a, sizeof a, "%s%d", v10 < 0 ? "-" : "", abs(v10) / 10);
  snprintf(b, sizeof b, "%d", abs(v10) % 10);
  return vecWidth(VF_OUTFIT_TXT, a, h) + h / 5 + 2 + vecWidth(VF_OUTFIT_TXT, b, h);
}
static int decText(int x, int y, int h, int v10, uint16_t c, uint16_t bg) {
  char a[8], b[4];
  snprintf(a, sizeof a, "%s%d", v10 < 0 ? "-" : "", abs(v10) / 10);
  snprintf(b, sizeof b, "%d", abs(v10) % 10);
  vecText(VF_OUTFIT_TXT, x, y, h, a, c, bg);
  x += vecWidth(VF_OUTFIT_TXT, a, h);
  const int d = h / 8 > 1 ? h / 8 : 2;
  G->fillRect(x + 1, y + h * 3 / 4 - d, d, d, c);
  x += h / 5 + 2;
  vecText(VF_OUTFIT_TXT, x, y, h, b, c, bg);
  return x + vecWidth(VF_OUTFIT_TXT, b, h);
}

// ---------- the ring: 91 dots, 3 degrees apart, from 135 to 405 degrees (open at the bottom) ----------
static const int RX = 62, RY = 99, RR = 37, RN = 91;
static int8_t ringXY[RN][2];
static bool ringReady = false;
static void ringInit() {
  if (ringReady) return;
  for (int i = 0; i < RN; i++) {
    const float a = (135 + 3 * i) * 3.14159265f / 180;
    ringXY[i][0] = (int8_t)lroundf(RR * cosf(a));
    ringXY[i][1] = (int8_t)lroundf(RR * sinf(a));
  }
  ringReady = true;
}
static int ringIndex(int iaq) { return (iaq >= 350 ? 350 : iaq < 0 ? 0 : iaq) * (RN - 1) / 350; }

static void paintRing(void *c) {
  const UiState &s = *(const UiState *)c;
  ringInit();
  G->fillRect(14, 54, 96, 96, CARD);
  const UiAirSensor *a = s.air;
  const bool cal = a && a->acc == 0;
  const float in = airIntro();
  const int shown = a ? (int)lroundf(a->iaq * in) : 0;
  const int end = a ? ringIndex(shown) : -1;
  // the track, then the coloured part up to the reading
  for (int i = 0; i < RN; i++) {
    const uint16_t col = i <= end ? (cal ? mix16(CARD2, iaqColor(i * 350 / (RN - 1)), 7) : iaqColor(i * 350 / (RN - 1))) : CARD2;
    G->fillCircle(RX + ringXY[i][0], RY + ringXY[i][1], 4, col);
  }
  if (a) {
    // the spark: a bright head with a fading tail, from the start of the ring up to the reading
    const uint32_t t = airMs ? (airMs + 600) % AIR_SPARK_EVERY : AIR_SPARK_EVERY;
    if (!cal && !airIntroOn() && t < AIR_SPARK_MS && end > 2) {
      const int head = (int)(t * (end + 10) / AIR_SPARK_MS);
      for (int k = 10; k >= 0; k--) {
        const int i = head - k;
        if (i < 0 || i > end) continue;
        const uint16_t base = iaqColor(i * 350 / (RN - 1));
        G->fillCircle(RX + ringXY[i][0], RY + ringXY[i][1], k ? 4 : 5, mix16(base, TEXT, 15 - k * 3 / 2));
      }
    }
    // the knob at the reading (it swells while the spark arrives)
    const int kx = RX + ringXY[end < 0 ? 0 : end][0], ky = RY + ringXY[end < 0 ? 0 : end][1];
    const int sw = !cal && !airIntroOn() && t >= AIR_SPARK_MS && t < AIR_SPARK_MS + 400 ? 1 : 0;
    G->fillCircle(kx, ky, 6 + sw, TEXT);
    G->fillCircle(kx, ky, 3 + sw, cal ? MUTED : iaqColor(shown));
  }
  // inside: "IAQ", the number, and the band (or "Calibrating", pulsing) below the ring
  textC(RX, RY - 23, 1, MUTED, "IAQ");
  char n[8];
  if (a) snprintf(n, sizeof n, "%d", shown);
  else strcpy(n, "--");
  const int nh = strlen(n) >= 3 ? 22 : 28;  // three digits: smaller, to stay inside the ring
  const int nw = vecWidth(VF_OUTFIT, n, nh);
  vecText(VF_OUTFIT, RX - nw / 2, RY + 15 - nh, nh, n, a && !cal ? TEXT : MUTED, CARD);
  if (!a) {
    textC(RX, RY + 33, 1, MUTED, "No data");
  } else if (cal) {
    const int p = airMs ? (int)(airMs / 60 % 32) : 16;
    textC(RX, RY + 33, 1, mix16(CARD, AIR_CAL, 6 + (p < 16 ? p : 31 - p) * 10 / 16), "Calibrating");
  } else {
    textC(RX, RY + 33, 1, iaqColor(a->iaq), iaqWord(a->iaq));
  }
}

// ---------- right column: temperature, humidity, pressure (+ 3-hour trend), dew point ----------
static void airRowLabel(int y, const char *l) { text(120, y + 5, 1, MUTED, l); }
static void degreeC(int x, int y, bool fahr, uint16_t c) {
  G->drawCircle(x + 2, y + 2, 2, c);
  text(x + 6, y + 1, 1, c, fahr ? "F" : "C");
}
static int toUnit(int c10, bool fahr) { return fahr ? (c10 * 9 + 1600 + (c10 >= 0 ? 2 : -2)) / 5 : c10; }  // tenths
static void tempValue(int y, int c10, bool fahr, uint16_t col) {
  const int v = toUnit(c10, fahr);
  const int w = decWidth(v, 16) + 14;
  const int x = 226 - w;
  decText(x, y + 1, 16, v, col, CARD);
  degreeC(226 - 12, y + 2, fahr, MUTED);
}
static void trendArrow(int x, int y, int tr10) {  // up / down / level over 3 hours (1 hPa = noticeable)
  const uint16_t c = tr10 >= 10 ? AIR_GOOD : tr10 <= -10 ? AIR_MEH : MUTED;
  if (tr10 >= 10) G->fillTriangle(x, y + 8, x + 8, y + 8, x + 4, y + 2, c);
  else if (tr10 <= -10) G->fillTriangle(x, y + 2, x + 8, y + 2, x + 4, y + 8, c);
  else G->fillTriangle(x + 1, y + 1, x + 1, y + 9, x + 8, y + 5, c);
}
static void paintSide(void *c) {
  const UiState &s = *(const UiState *)c;
  const UiAirSensor &a = *s.air;
  G->fillRect(114, 52, 116, 98, CARD);
  const int ys[4] = {54, 78, 102, 126};
  for (int i = 0; i < 3; i++) G->drawFastHLine(120, ys[i] + 23, 106, CARD2);
  airRowLabel(ys[0], "TEMP");
  tempValue(ys[0], a.t10, s.fahr, TEXT);
  airRowLabel(ys[1], "HUMIDITY");
  char h[8];
  snprintf(h, sizeof h, "%u%%", a.h);
  const uint16_t hc = a.h < 30 ? AIR_MEH : a.h > 60 ? AIR_HUM : TEXT;
  vecText(VF_OUTFIT_TXT, 226 - vecWidth(VF_OUTFIT_TXT, h, 16), ys[1] + 1, 16, h, hc, CARD);
  airRowLabel(ys[2], "PRESSURE");
  char p[8];
  snprintf(p, sizeof p, "%u", (unsigned)((a.p10 + 5) / 10));
  const int pw = vecWidth(VF_OUTFIT_TXT, p, 16);
  vecText(VF_OUTFIT_TXT, 226 - 12 - pw, ys[2] + 1, 16, p, TEXT, CARD);
  trendArrow(226 - 9, ys[2] + 4, a.trend10);
  airRowLabel(ys[3], "DEW POINT");
  tempValue(ys[3], a.dew10, s.fahr, MUTED);
}

// ---------- CO2 and VOC rows with bars ----------
static const int BAR_X = 14, BAR_W = 212;
static void airBar(int y, int fill, uint16_t col, int k) {
  G->fillRoundRect(BAR_X, y, BAR_W, 6, 3, CARD2);
  int w = (int)(fill * airIntro());
  if (w >= 6) G->fillRoundRect(BAR_X, y, w, 6, 3, col);
  else if (w > 0) G->fillRect(BAR_X, y, w, 6, col);
  if (!airMs || w < 12 || airIntroOn()) return;
  const int t = (int)((airMs + k * 900) % 3600);  // the glint runs for 0.9 s out of every 3.6 s
  if (t >= 900) return;
  const int gx = BAR_X - 10 + (w + 20) * t / 900;
  for (int i = -8; i <= 8; i++) {
    const int px = gx + i;
    if (px < BAR_X + 2 || px >= BAR_X + w - 2) continue;
    const int n = 12 - abs(i) * 3 / 2;
    G->drawFastVLine(px, y + 1, 4, mix16(col, TEXT, n > 0 ? n : 0));
  }
}
static const int ROW_Y[2] = {166, 200};
static void airRowTop(int y, const char *label, const char *word, uint16_t col, const char *num, const char *unit) {
  text(14, y + 2, 1, TEXT, label);
  text(14 + textW(label, 1) + 8, y + 2, 1, col, word);
  const int uw = textW(unit, 1), nw = vecWidth(VF_OUTFIT_TXT, num, 13);
  vecText(VF_OUTFIT_TXT, 226 - uw - nw, y - 1, 13, num, TEXT, CARD);
  text(226 - uw, y + 2, 1, MUTED, unit);
}
static void paintRows(void *c) {
  const UiState &s = *(const UiState *)c;
  const UiAirSensor &a = *s.air;
  G->fillRect(10, 162, 220, 68, CARD);
  char n[12];
  snprintf(n, sizeof n, "%u", a.co2);
  airRowTop(ROW_Y[0], "CO2", co2Word(a.co2), co2Color(a.co2), n, " ppm");
  airBar(ROW_Y[0] + 14, co2Fill(a.co2, BAR_W), co2Color(a.co2), 0);
  // VOC "0.84": whole part, a hand-drawn dot, two decimals
  const uint16_t vc = vocColor(a.voc100);
  text(14, ROW_Y[1] + 2, 1, TEXT, "VOC");
  text(14 + textW("VOC", 1) + 8, ROW_Y[1] + 2, 1, vc, vocWord(a.voc100));
  const int uw = textW(" ppm", 1);
  if (a.voc100 >= 1000) {
    snprintf(n, sizeof n, "%d", (a.voc100 + 50) / 100);
    const int nw = vecWidth(VF_OUTFIT_TXT, n, 13);
    vecText(VF_OUTFIT_TXT, 226 - uw - nw, ROW_Y[1] - 1, 13, n, TEXT, CARD);
  } else {
    char w[4], f[4];
    snprintf(w, sizeof w, "%d", a.voc100 / 100);
    snprintf(f, sizeof f, "%02d", a.voc100 % 100);
    const int ww = vecWidth(VF_OUTFIT_TXT, w, 13), fw = vecWidth(VF_OUTFIT_TXT, f, 13);
    int x = 226 - uw - fw - 4 - ww;
    vecText(VF_OUTFIT_TXT, x, ROW_Y[1] - 1, 13, w, TEXT, CARD);
    G->fillRect(x + ww + 1, ROW_Y[1] + 8, 2, 2, TEXT);
    vecText(VF_OUTFIT_TXT, x + ww + 4, ROW_Y[1] - 1, 13, f, TEXT, CARD);
  }
  text(226 - uw, ROW_Y[1] + 2, 1, MUTED, " ppm");
  airBar(ROW_Y[1] + 14, vocFill(a.voc100, BAR_W), vc, 1);
}
static int airBarRow = 0;
static void paintBar(void *c) {
  const UiState &s = *(const UiState *)c;
  const UiAirSensor &a = *s.air;
  const int y = ROW_Y[airBarRow] + 14;
  G->fillRect(BAR_X, y, BAR_W, 6, CARD);
  if (airBarRow == 0) airBar(y, co2Fill(a.co2, BAR_W), co2Color(a.co2), 0);
  else airBar(y, vocFill(a.voc100, BAR_W), vocColor(a.voc100), 1);
}

// ---------- header: the time, "INDOOR AIR" and a breathing "live" dot ----------
static const int DOT_X = 120 - 30 - 10, DOT_Y = 38;  // left of "INDOOR AIR" (60 px wide, centred)
static void liveDot(const UiState &s) {
  const int p = airMs ? (int)(airMs / 50 % 40) : 20;
  const int k = p < 20 ? p : 39 - p;  // 0..19..0 over 2 s
  const uint16_t on = s.air ? AIR_GOOD : MUTED;
  const int x = DOT_X, y = DOT_Y;
  G->fillRect(x - 5, y - 5, 11, 11, BG);
  if (s.air) G->fillCircle(x, y, 4, mix16(BG, on, 3 + k / 4));
  G->fillCircle(x, y, 2, on);
}
// the line under the time: "INDOOR AIR" with the live dot, or, when the air needs attention, what to do
// in a red pill that flashes (half a second on, half a second dim)
static void paintLabel(const UiState &s) {
  G->fillRect(0, 32, 240, 14, BG);
  const char *al = s.air ? uiAirAlert(*s.air) : nullptr;
  if (!al) {
    textC(120, 35, 1, MUTED, "INDOOR AIR");
    liveDot(s);
    return;
  }
  const bool on = !airMs || airMs / 500 % 2 == 0;
  const int w = textW(al, 1) + 16;
  G->fillRoundRect(120 - w / 2, 32, w, 13, 6, on ? AIR_BAD : mix16(BG, AIR_BAD, 5));
  textC(120, 35, 1, on ? TEXT : AIR_BAD, al);
}
static void paintHead(void *c) {
  const UiState &s = *(const UiState *)c;
  G->fillRect(0, 0, 240, 46, BG);
  char hm[8] = "--:--";
  if (s.timeOk) snprintf(hm, sizeof hm, "%02d:%02d", displayHour(s), s.now.tm_min);
  vecText(VF_OUTFIT, 120 - vecWidth(VF_OUTFIT, hm, 30) / 2, 1, 30, hm, s.accent, BG);
  paintLabel(s);
}
static void paintLabelCb(void *c) { paintLabel(*(const UiState *)c); }
static void paintDot(void *c) { liveDot(*(const UiState *)c); }

static void paintBody(void *c) {
  const UiState &s = *(const UiState *)c;
  G->fillRect(0, 46, 240, 194, BG);
  if (!s.air) {
    G->fillRoundRect(6, 48, 228, 186, 8, CARD);
    paintRing(c);
    text(120, 76, 1, TEXT, "No sensor data");
    text(120, 92, 1, MUTED, "Looking for the");
    text(120, 104, 1, MUTED, "BME680 Air Sensor");
    text(120, 116, 1, MUTED, "on your Wi-Fi");
    textC(120, 170, 1, MUTED, "Set its address in the panel:");
    textC(120, 184, 1, TEXT, "Sensor tab");
    textC(120, 206, 1, MUTED, "airsensor.local");
    return;
  }
  G->fillRoundRect(6, 48, 228, 106, 8, CARD);
  G->fillRoundRect(6, 158, 228, 76, 8, CARD);
  paintRing(c);
  paintSide(c);
  paintRows(c);
}

void themeAirSensor(const UiState &s, bool full) {
  static int lastMinute = -1;
  static uint16_t lastV = 0xFFFF;
  static bool lastHad = false, lastFahr = false;
  const int minute = s.timeOk ? s.now.tm_hour * 60 + s.now.tm_min : -1;
  const uint16_t v = s.air ? s.air->version : 0;
  const bool had = s.air != nullptr;
  airMs = s.ms;
  if (full) airIntroAt = s.ms;  // the face just came on (0 in still previews: no sweep)
  const bool body = full || v != lastV || had != lastHad || s.fahr != lastFahr;
  if (full || minute != lastMinute || body) uiPaint(full, 0, 0, 240, 46, paintHead, (void *)&s);
  if (body) uiPaint(full, 0, 46, 240, 194, paintBody, (void *)&s);
  static uint32_t lastAnim = 0;
  if (!body && s.ms - lastAnim >= 90) {  // ~11 frames a second, only the parts that move
    lastAnim = s.ms;
    if (s.air && uiAirAlert(*s.air)) {  // the warning pill flashes
      static bool lastOn = false;
      const bool on = s.ms / 500 % 2 == 0;
      if (on != lastOn) uiPaint(false, 0, 32, 240, 14, paintLabelCb, (void *)&s);
      lastOn = on;
    } else {
      uiPaint(false, DOT_X - 5, DOT_Y - 5, 11, 11, paintDot, (void *)&s);
    }
    if (s.air) {
      const uint32_t t = (s.ms + 600) % AIR_SPARK_EVERY;
      static bool sparkWas = false;
      const bool spark = t < AIR_SPARK_MS + 450;
      if (airIntroOn() || spark || sparkWas || s.air->acc == 0) uiPaint(false, 14, 54, 96, 96, paintRing, (void *)&s);
      sparkWas = spark;
      for (int i = 0; i < 2; i++) {
        airBarRow = i;
        uiPaint(false, BAR_X, ROW_Y[i] + 14, BAR_W, 6, paintBar, (void *)&s);
      }
    }
  }
  lastMinute = minute;
  lastV = v;
  lastHad = had;
  lastFahr = s.fahr;
}
