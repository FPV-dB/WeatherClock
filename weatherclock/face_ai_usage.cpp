// weatherbox: AI Usage face. Claude and OpenAI Codex plan limits (5-hour and 7-day windows): how much is left,
// a bar, and how long until each window resets. Sent by the computer program (POST /api/aiusage).
// Numbers in Outfit, words in the pixel font.
#include "ui_kit.h"

static const uint16_t AI_CLAUDE = uiRgb(217, 119, 87);
static const uint16_t AI_CODEX = uiRgb(16, 163, 127);
static const uint16_t AI_LOW = uiRgb(255, 90, 71);

// "2h 5m", "1d 22h", "45m", "now"
static void untilText(char *out, size_t n, uint32_t reset, uint32_t utc) {
  if (!reset || !utc) { snprintf(out, n, "?"); return; }
  if (reset <= utc) { snprintf(out, n, "now"); return; }
  const uint32_t m = (reset - utc + 59) / 60;
  if (m >= 24 * 60) snprintf(out, n, "%ud %uh", (unsigned)(m / 1440), (unsigned)(m % 1440 / 60));
  else if (m >= 60) snprintf(out, n, "%uh %um", (unsigned)(m / 60), (unsigned)(m % 60));
  else snprintf(out, n, "%um", (unsigned)m);
}

// One window: "5 HOURS  88% left", the bar, "Resets in 2h 5m"
// weatherbox: the bar fills up when the face comes on, then a soft glint slides along it every few seconds;
// over 85% used (under 15% left) the row's text and bar flash red.
static uint32_t aiIntroAt = 0, aiMs = 0;
static const uint32_t AI_INTRO_MS = 1200;
static bool aiHot(uint8_t left) { return left < 15; }
static bool aiFlashOn() { return aiMs && aiMs / 500 % 2 == 0; }  // red half a second, normal half a second
static void aiBar(int x, int y, uint8_t left, uint16_t c, int k) {
  G->fillRoundRect(x, y, 212, 6, 3, CARD2);
  int w = left >= 100 ? 212 : left * 212 / 100;
  if (aiIntroAt && aiMs - aiIntroAt < AI_INTRO_MS) {
    const float u = 1 - (aiMs - aiIntroAt) / (float)AI_INTRO_MS;
    w = (int)(w * (1 - u * u * u));
  }
  const uint16_t bc = aiHot(left) && (aiFlashOn() || !aiMs) ? AI_LOW : c;
  if (w >= 6) G->fillRoundRect(x, y, w, 6, 3, bc);
  else if (w > 0) G->fillRect(x, y, w, 6, bc);
  if (!aiMs || w < 12) return;
  const int t = (int)((aiMs + k * 700) % 3200);  // the glint runs for 0.9 s out of every 3.2 s
  if (t >= 900) return;
  const int gx = x - 10 + (w + 20) * t / 900;
  for (int i = -8; i <= 8; i++) {
    const int px = gx + i;
    if (px < x + 2 || px >= x + w - 2) continue;
    G->drawFastVLine(px, y + 1, 4, mix16(bc, TEXT, 12 - abs(i) * 3 / 2 > 0 ? 12 - abs(i) * 3 / 2 : 0));
  }
}
// the top of a row: label, "88% left" and the bar (redrawn by the animation)
static void aiRowTop(int y, const char *label, uint8_t left, uint16_t c, int k) {
  const bool red = aiHot(left) && (aiFlashOn() || !aiMs);
  text(14, y + 2, 1, red ? AI_LOW : TEXT, label);
  char n[8];
  snprintf(n, sizeof n, "%u%%", (unsigned)left);
  const uint16_t nc = red || left <= 10 ? AI_LOW : TEXT;
  const int lw = textW(" left", 1);
  const int nw = vecWidth(VF_OUTFIT_TXT, n, 13);
  vecText(VF_OUTFIT_TXT, 226 - lw - nw, y - 1, 13, n, nc, CARD);
  text(226 - lw, y + 2, 1, red ? AI_LOW : MUTED, " left");
  aiBar(14, y + 14, left, c, k);
}
static void aiRow(int y, const char *label, uint8_t left, uint32_t reset, uint32_t utc, uint16_t c, int k) {
  aiRowTop(y, label, left, c, k);
  char u[20], l[32];
  untilText(u, sizeof u, reset, utc);
  snprintf(l, sizeof l, "Resets in %s", u);
  text(14, y + 24, 1, MUTED, l);
}

static void aiCard(int y, const char *title, uint16_t c, const UiAiUsage::Svc &v, uint32_t utc, int k) {
  G->fillRoundRect(6, y, 228, 89, 8, CARD);
  text(14, y + 6, 1, c, title);
  if (!v.ok) {
    textC(120, y + 36, 1, MUTED, "No data yet");
    textC(120, y + 50, 1, MUTED, "needs the Mac program");
    return;
  }
  aiRow(y + 19, "5 HOURS", v.left5, v.reset5, utc, c, k);
  aiRow(y + 54, "7 DAYS", v.left7, v.reset7, utc, c, k + 1);
}

static void paintAiHead(void *c) {
  const UiState &s = *(const UiState *)c;
  G->fillRect(0, 0, 240, 58, BG);
  char hm[8] = "--:--";
  if (s.timeOk) snprintf(hm, sizeof hm, "%02d:%02d", displayHour(s), s.now.tm_min);
  vecText(VF_OUTFIT, 120 - vecWidth(VF_OUTFIT, hm, 30) / 2, 1, 30, hm, s.accent, BG);
  if (s.weatherOn && s.wx.ok) {
    // "23°  44% humidity" (numbers in Outfit, words in the pixel font), centred
    char t[8], h[8];
    snprintf(t, sizeof t, "%d", (int)lroundf(s.wx.t));
    snprintf(h, sizeof h, "%d%%", s.wx.hum);
    const int tw = vecWidth(VF_OUTFIT_TXT, t, 12), hw = vecWidth(VF_OUTFIT_TXT, h, 12);
    const int ww = textW(" humidity", 1);
    const int total = tw + 6 + 12 + hw + ww;
    int x = 120 - total / 2;
    vecText(VF_OUTFIT_TXT, x, 34, 12, t, MUTED, BG);
    degree(x + tw + 1, 35, 1, MUTED);
    x += tw + 6 + 12;
    vecText(VF_OUTFIT_TXT, x, 34, 12, h, MUTED, BG);
    text(x + hw, 37, 1, MUTED, " humidity");
  }
  if (s.city) {
    char city[28];
    snprintf(city, sizeof city, "%.26s", s.city);
    textC(120, 48, 1, MUTED, city);
  }
}

static void paintAiBody(void *c) {
  const UiState &s = *(const UiState *)c;
  G->fillRect(0, 58, 240, 182, BG);
  static const UiAiUsage none = {};
  const UiAiUsage &a = s.ai ? *s.ai : none;
  aiCard(58, "CLAUDE", AI_CLAUDE, a.svc[0], s.utc, 0);
  aiCard(150, "OPENAI CODEX", AI_CODEX, a.svc[1], s.utc, 2);
}
// the animation: the four bars (Claude 5 h, 7 d, then Codex 5 h, 7 d), or the whole row top when it flashes red
static const int AI_ROW_Y[4] = {58 + 19, 58 + 54, 150 + 19, 150 + 54};
static const char *const AI_ROW_LABEL[2] = {"5 HOURS", "7 DAYS"};
static int aiAnimRow = 0;
static bool aiAnimWhole = false;
static void paintAiRow(void *c) {
  const UiState &s = *(const UiState *)c;
  const int i = aiAnimRow, y = AI_ROW_Y[i];
  const UiAiUsage::Svc &v = s.ai->svc[i / 2];
  const uint8_t left = i % 2 ? v.left7 : v.left5;
  const uint16_t col = i / 2 ? AI_CODEX : AI_CLAUDE;
  if (aiAnimWhole) {
    G->fillRect(14, y - 1, 212, 21, CARD);
    aiRowTop(y, AI_ROW_LABEL[i % 2], left, col, i);
  } else {
    G->fillRect(14, y + 14, 212, 6, CARD);
    aiBar(14, y + 14, left, col, i);
  }
}

void themeAiUsage(const UiState &s, bool full) {
  static int lastMinute = -1;
  static uint16_t lastV = 0xFFFF;
  static float lastT = -999;
  static int lastHum = -1;
  const int minute = s.timeOk ? s.now.tm_hour * 60 + s.now.tm_min : -1;
  const uint16_t v = s.ai ? s.ai->version : 0;
  const float t = s.weatherOn && s.wx.ok ? s.wx.t : -999;
  const int hum = s.weatherOn && s.wx.ok ? s.wx.hum : -1;
  const bool tick = full || minute != lastMinute;
  aiMs = s.ms;
  if (full) aiIntroAt = s.ms;  // the face just came on (0 in still previews: no fill-up)
  if (tick || t != lastT || hum != lastHum) uiPaint(full, 0, 0, 240, 58, paintAiHead, (void *)&s);
  if (tick || v != lastV) uiPaint(full, 0, 58, 240, 182, paintAiBody, (void *)&s);
  static uint32_t lastAnim = 0;  // weatherbox: only the bars (and red-flashing rows) move, ~11 frames a second
  if (!tick && v == lastV && s.ai && s.ms - lastAnim >= 90) {
    lastAnim = s.ms;
    static bool lastOn = false;
    const bool flip = aiFlashOn() != lastOn;  // a flash just turned on or off
    lastOn = aiFlashOn();
    for (int i = 0; i < 4; i++) {
      const UiAiUsage::Svc &sv = s.ai->svc[i / 2];
      if (!sv.ok) continue;
      aiAnimRow = i;
      aiAnimWhole = flip && aiHot(i % 2 ? sv.left7 : sv.left5);
      if (aiAnimWhole) uiPaint(false, 14, AI_ROW_Y[i] - 1, 212, 21, paintAiRow, (void *)&s);
      else uiPaint(false, 14, AI_ROW_Y[i] + 14, 212, 6, paintAiRow, (void *)&s);
    }
  }
  lastMinute = minute;
  lastV = v;
  lastT = t;
  lastHum = hum;
}
