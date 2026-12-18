// Weather face: big temperature and mini cards.
// Registered in faces_list.h; uses the drawing kit in ui_kit.h.
#include "ui_kit.h"
#include "assets.h"

// ---------- theme 3: WEATHER ----------
// weatherbox: numbers in Outfit and labels in pixel font, like Weather Half. Negative numbers get a dash.
static void outfitNum(int cx, int y, int h, const char *v, uint16_t c, uint16_t bg, char unit) {
  const bool neg = v[0] == '-';
  const char *d = neg ? v + 1 : v;
  const int dw = vecWidth(VF_OUTFIT, d, h), mw = neg ? h / 3 + 2 : 0;
  const int uw = unit == 'o' ? h / 5 + 4 : unit == '%' ? 12 : 0;
  int x = cx - (mw + dw + uw) / 2;
  if (neg) {
    G->fillRect(x, y + h / 2 - h / 16, h / 3, h / 8 + 1, c);
    x += mw;
  }
  vecText(VF_OUTFIT, x, y, h, d, c, bg);
  x += dw + 2;
  if (unit == 'o') {
    const int r = h / 10 + 1;
    G->drawCircle(x + r, y + r + 1, r, c);
    if (h > 30) G->drawCircle(x + r, y + r + 1, r - 1, c);
  } else if (unit == '%') text(x, y + h - 16, 2, c, "%");
}

static void miniCard(int x, const char *label, const char *value, bool deg) {
  const int y = 160, w = 70, h = 72, cx = x + w / 2;
  G->fillRoundRect(x, y, w, h, 12, CARD);
  textC(cx, y + 12, 1, MUTED, label);
  outfitNum(cx, y + 32, 28, value, TEXT, CARD, deg ? 'o' : '%');
}

// Weather block (below the top bar), drawn off-screen and sent finished: no flicker.
static void paintWeather(void *c) {
  const UiState &s = *(const UiState *)c;
  G->fillRect(0, 24, 240, 216, BG);
  if (!(s.weatherOn && s.wx.ok)) {
    textC(120, 96, 2, MUTED, s.weatherOn ? tr("Buscando clima", "Fetching weather", "Buscando clima") : tr("Clima desligado", "Weather off", "Clima apagado"));
    textC(120, 124, 1, MUTED, tr("defina a cidade no painel", "set the city in the panel", "elige la ciudad en el panel"));
    return;
  }
  weatherIcon(64, 82, 1.6f, s.wx.code, s.wx.day, BG, s.ms | 1);
  char tv[8];
  snprintf(tv, sizeof tv, "%d", (int)lroundf(s.wx.t));
  outfitNum(166, 46, 58, tv, TEXT, BG, 'o');
  const int16_t in = uiIndoorT(s);
  if (in != INT16_MIN) {  // weatherbox: indoor temperature from the Air Sensor, under the outdoor one
    char iv[8];
    snprintf(iv, sizeof iv, "%d", in);
    const int lw = textW("INSIDE", 1) + 5, nw = vecWidth(VF_OUTFIT, iv[0] == '-' ? iv + 1 : iv, 14) + (iv[0] == '-' ? 7 : 0) + 9;
    const int x = 166 - (lw + nw) / 2;
    text(x, 109, 1, MUTED, "INSIDE");
    outfitNum(x + lw + nw / 2, 106, 14, iv, s.accent, BG, 'o');
  }
  char desc[24];
  snprintf(desc, sizeof desc, "%s", s.wx.rainIn ? rainSoonText(s.wx.rainIn) : weatherText(s.wx.code));
  textC(120, 124, 2, TEXT, desc);
  if (s.city && s.city[0]) {
    char c[24];
    snprintf(c, sizeof c, "%.20s", s.city);
    textC(120, 144, 1, MUTED, c);
  }
  char a[8], b[8], h[8];
  snprintf(a, sizeof a, "%d", (int)lroundf(s.wx.tmin));
  snprintf(b, sizeof b, "%d", (int)lroundf(s.wx.tmax));
  snprintf(h, sizeof h, "%d", s.wx.hum);
  miniCard(8, "MIN", a, true);
  miniCard(85, "MAX", b, true);
  miniCard(162, tr("UMIDADE", "HUMIDITY", "HUMEDAD"), h, false);
}

// weatherbox: only the big icon is redrawn (off-screen) to animate
static const int IC_X = 12, IC_Y = 36, IC_W = 106, IC_H = 86;
static void paintIcon(void *c) {
  const UiState &s = *(const UiState *)c;
  G->fillRect(IC_X, IC_Y, IC_W, IC_H, BG);
  weatherIcon(64, 82, 1.6f, s.wx.code, s.wx.day, BG, s.ms | 1);
}

void themeWeather(const UiState &s, bool full) {
  char hm[8] = "--:--";
  if (s.timeOk) snprintf(hm, sizeof hm, "%02d:%02d", displayHour(s), s.now.tm_min);
  char l[24];
  dateLabel(s, l, sizeof l);
  if (changed(cStatL, l)) {
    uiTextBox(0, 4, 140, 10, BG, 10, 7, 1, MUTED, l, 'l');
  }
  if (changed(cC, hm)) {
    struct T { const char *hm; uint16_t c; } t = {hm, s.accent};
    uiPaint(full, 150, 0, 90, 22, [](void *p) {  // off-screen: the time changes without flicker
      const T &t = *(const T *)p;
      G->fillRect(150, 0, 90, 22, BG);
      vecText(VF_OUTFIT, 230 - vecWidth(VF_OUTFIT, t.hm, 18), 3, 18, t.hm, t.c, BG);
    }, &t);
  }
  static uint32_t lastAnim = 0;
  static int16_t lastIn = INT16_MIN;
  const int16_t in = uiIndoorT(s);
  if (!(full || lastWx != s.wx.version || lastWxOn != (int)s.weatherOn || lastIn != in)) {
    if (s.weatherOn && s.wx.ok && s.ms - lastAnim >= 150) {
      lastAnim = s.ms;
      uiPaint(false, IC_X, IC_Y, IC_W, IC_H, paintIcon, (void *)&s);
    }
    return;
  }
  lastWx = s.wx.version;
  lastWxOn = s.weatherOn;
  lastIn = in;
  uiPaint(full, 0, 24, 240, 216, paintWeather, (void *)&s);
}

