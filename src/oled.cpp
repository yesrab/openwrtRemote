#include "oled.h"
#include <Wire.h>
#include <sys/time.h>
#include <time.h>
#ifdef ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include "compat.h"
#include "console.h"
#include "fonts.h"
#include "hw.h"
#include "logos.h"
#include "settings.h"
#include "upgrade.h"
#include "wifi_mgr.h"

// 5x7 font, ASCII 32..126, one byte per column, bit 0 on top
static const uint8_t FONT[] PROGMEM = {
    0x00,0x00,0x00,0x00,0x00, 0x00,0x00,0x5F,0x00,0x00, 0x00,0x07,0x00,0x07,0x00, 0x14,0x7F,0x14,0x7F,0x14,  //  !"#
    0x24,0x2A,0x7F,0x2A,0x12, 0x23,0x13,0x08,0x64,0x62, 0x36,0x49,0x56,0x20,0x50, 0x00,0x08,0x07,0x03,0x00,  // $%&'
    0x00,0x1C,0x22,0x41,0x00, 0x00,0x41,0x22,0x1C,0x00, 0x2A,0x1C,0x7F,0x1C,0x2A, 0x08,0x08,0x3E,0x08,0x08,  // ()*+
    0x00,0x80,0x70,0x30,0x00, 0x08,0x08,0x08,0x08,0x08, 0x00,0x00,0x60,0x60,0x00, 0x20,0x10,0x08,0x04,0x02,  // ,-./
    0x3E,0x51,0x49,0x45,0x3E, 0x00,0x42,0x7F,0x40,0x00, 0x72,0x49,0x49,0x49,0x46, 0x21,0x41,0x49,0x4D,0x33,  // 0123
    0x18,0x14,0x12,0x7F,0x10, 0x27,0x45,0x45,0x45,0x39, 0x3C,0x4A,0x49,0x49,0x31, 0x41,0x21,0x11,0x09,0x07,  // 4567
    0x36,0x49,0x49,0x49,0x36, 0x46,0x49,0x49,0x29,0x1E, 0x00,0x00,0x14,0x00,0x00, 0x00,0x40,0x34,0x00,0x00,  // 89:;
    0x00,0x08,0x14,0x22,0x41, 0x14,0x14,0x14,0x14,0x14, 0x00,0x41,0x22,0x14,0x08, 0x02,0x01,0x59,0x09,0x06,  // <=>?
    0x3E,0x41,0x5D,0x59,0x4E, 0x7C,0x12,0x11,0x12,0x7C, 0x7F,0x49,0x49,0x49,0x36, 0x3E,0x41,0x41,0x41,0x22,  // @ABC
    0x7F,0x41,0x41,0x41,0x3E, 0x7F,0x49,0x49,0x49,0x41, 0x7F,0x09,0x09,0x09,0x01, 0x3E,0x41,0x41,0x51,0x73,  // DEFG
    0x7F,0x08,0x08,0x08,0x7F, 0x00,0x41,0x7F,0x41,0x00, 0x20,0x40,0x41,0x3F,0x01, 0x7F,0x08,0x14,0x22,0x41,  // HIJK
    0x7F,0x40,0x40,0x40,0x40, 0x7F,0x02,0x1C,0x02,0x7F, 0x7F,0x04,0x08,0x10,0x7F, 0x3E,0x41,0x41,0x41,0x3E,  // LMNO
    0x7F,0x09,0x09,0x09,0x06, 0x3E,0x41,0x51,0x21,0x5E, 0x7F,0x09,0x19,0x29,0x46, 0x26,0x49,0x49,0x49,0x32,  // PQRS
    0x03,0x01,0x7F,0x01,0x03, 0x3F,0x40,0x40,0x40,0x3F, 0x1F,0x20,0x40,0x20,0x1F, 0x3F,0x40,0x38,0x40,0x3F,  // TUVW
    0x63,0x14,0x08,0x14,0x63, 0x03,0x04,0x78,0x04,0x03, 0x61,0x59,0x49,0x4D,0x43, 0x00,0x7F,0x41,0x41,0x41,  // XYZ[
    0x02,0x04,0x08,0x10,0x20, 0x00,0x41,0x41,0x41,0x7F, 0x04,0x02,0x01,0x02,0x04, 0x40,0x40,0x40,0x40,0x40,  // \]^_
    0x00,0x03,0x07,0x08,0x00, 0x20,0x54,0x54,0x78,0x40, 0x7F,0x28,0x44,0x44,0x38, 0x38,0x44,0x44,0x44,0x28,  // `abc
    0x38,0x44,0x44,0x28,0x7F, 0x38,0x54,0x54,0x54,0x18, 0x00,0x08,0x7E,0x09,0x02, 0x18,0xA4,0xA4,0x9C,0x78,  // defg
    0x7F,0x08,0x04,0x04,0x78, 0x00,0x44,0x7D,0x40,0x00, 0x20,0x40,0x40,0x3D,0x00, 0x7F,0x10,0x28,0x44,0x00,  // hijk
    0x00,0x41,0x7F,0x40,0x00, 0x7C,0x04,0x78,0x04,0x78, 0x7C,0x08,0x04,0x04,0x78, 0x38,0x44,0x44,0x44,0x38,  // lmno
    0xFC,0x18,0x24,0x24,0x18, 0x18,0x24,0x24,0x18,0xFC, 0x7C,0x08,0x04,0x04,0x08, 0x48,0x54,0x54,0x54,0x24,  // pqrs
    0x04,0x04,0x3F,0x44,0x24, 0x3C,0x40,0x40,0x20,0x7C, 0x1C,0x20,0x40,0x20,0x1C, 0x3C,0x40,0x30,0x40,0x3C,  // tuvw
    0x44,0x28,0x10,0x28,0x44, 0x4C,0x90,0x90,0x90,0x7C, 0x44,0x64,0x54,0x4C,0x44, 0x00,0x08,0x36,0x41,0x00,  // xyz{
    0x00,0x00,0x77,0x00,0x00, 0x00,0x41,0x36,0x08,0x00, 0x02,0x01,0x02,0x04,0x02,                           // |}~
};

static const uint32_t PROBE_MS = 15000, POLL_MS = 30000, EVENT_MS = 5000, STALE_MS = 100000;

static uint8_t addr = 0;       // 0 = no display
static int chip = 0;           // Oled::SH1106 / SSD1306
static const char* note = "off";
static uint32_t hashes[8];     // what each page shows now, only changes are sent
static int aOled = -1, aSda = -1, aScl = -1, aFlip = -1;  // settings in use
static bool wireOn = false;

// ---------- ONU values, polled over the console
static struct {
  uint32_t at = 0;  // 0 = never
  int state = -1;
  long rxNw = -1, tempMc = -1000000, uptime = -1;
  int load = 0, mem = 0;  // percent
  int ports = 0;
  struct {
    char name[8];
    char speed[8];
    bool up;
  } port[2];
} onu;
static bool polling = false;
static bool ponChanged = false, lanChanged = false;  // differs from the previous poll: show it
static uint32_t nextPoll = 0, nextFull = 0;
static const int HIST = 48;
static const int16_t HIST_DARK = -32768;
static int16_t hist[HIST];       // receive power in 1/100 dBm, one per poll
static int histLen = 0;

// ---------- drawing: one 128x8 page at a time, so no frame buffer is needed. Everything is drawn
// eight times per frame and clipped to the current page; `ox` slides a whole scene sideways.
static uint8_t buf[128];
static int page, ox;
static uint32_t T;  // time of the current frame, the same for all its pages
static int8_t sine[65];  // a quarter turn

static int isin(int a) {  // 256 steps per turn, +-127
  a &= 255;
  int q = a & 127, v = sine[q <= 64 ? q : 128 - q];
  return a < 128 ? v : -v;
}

static void box(int x, int y, int w, int h, bool invert = false) {
  int top = page * 8, a = y > top ? y - top : 0, b = y + h < top + 8 ? y + h - top : 8;
  if (a >= b) return;
  uint8_t m = (uint8_t)((0xFF << a) & (0xFF >> (8 - b)));
  for (int i = x + ox < 0 ? 0 : x + ox; i < x + ox + w && i < 128; i++) {
    if (invert) buf[i] ^= m;
    else buf[i] |= m;
  }
}
static void px(int x, int y) { box(x, y, 1, 1); }
static void line(int x0, int y0, int x1, int y1) {
  int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
  for (;;) {
    px(x0, y0);
    if (x0 == x1 && y0 == y1) return;
    int e2 = 2 * e;
    if (e2 >= dy) e += dy, x0 += sx;
    if (e2 <= dx) e += dx, y0 += sy;
  }
}

// small type: the 5x7 font set proportionally (digits keep their width so values don't jitter)
static int glyph(uint8_t c, int* start) {  // width, and first used column
  int a = 0, b = 4;
  if (c == ' ') b = 2;
  else if (c < '0' || c > '9') {
    while (a < 4 && !pgm_read_byte(&FONT[(c - 32) * 5 + a])) a++;
    while (b > a && !pgm_read_byte(&FONT[(c - 32) * 5 + b])) b--;
  }
  *start = a;
  return b - a + 1;
}
static uint8_t ascii(char c) { return (uint8_t)c < 32 || (uint8_t)c > 126 ? '?' : (uint8_t)c; }
static int width(const char* s) {
  int w = 0, a;
  for (; *s; s++) w += glyph(ascii(*s), &a) + 1;
  return w ? w - 1 : 0;
}
static int text(int x, int y, const char* s) {  // returns the x behind the text
  for (; *s; s++) {
    uint8_t c = ascii(*s);
    int a, w = glyph(c, &a), top = page * 8;
    if (y < top + 8 && y + 8 > top)
      for (int i = 0; i < w; i++) {
        int at = x + ox + i;
        if (at < 0 || at > 127) continue;
        uint8_t g = pgm_read_byte(&FONT[(c - 32) * 5 + a + i]);
        buf[at] |= y >= top ? g << (y - top) : g >> (top - y);
      }
    x += w + 1;
  }
  return x;
}
static void textRight(int x, int y, const char* s) { text(x - width(s) + 1, y, s); }
static void textMid(int x, int y, const char* s) { text(x - width(s) / 2, y, s); }

// the larger type, y = top of the capitals
static int widthF(const Font& f, const char* s) {
  int w = 0, gap = f.h > 20 ? 2 : 1;
  for (; *s; s++) {
    uint8_t c = *s;
    if (c < f.first || c > f.last) continue;
    w += pgm_read_word(&f.off[c - f.first + 1]) - pgm_read_word(&f.off[c - f.first]) + gap;
  }
  return w ? w - gap : 0;
}
static int textF(const Font& f, int x, int y, const char* s) {
  int gap = f.h > 20 ? 2 : 1, top = page * 8;
  y -= f.h > 20 ? 1 : 4;
  for (; *s; s++) {
    uint8_t c = *s;
    if (c < f.first || c > f.last) continue;
    int a = pgm_read_word(&f.off[c - f.first]), b = pgm_read_word(&f.off[c - f.first + 1]);
    if (y < top + 8 && y + f.h > top)
      for (int i = a; i < b; i++) {
        int at = x + ox + i - a;
        if (at < 0 || at > 127) continue;
        uint32_t v = 0;
        for (int k = 0; k < f.bytes; k++) v |= (uint32_t)pgm_read_byte(&f.bits[i * f.bytes + k]) << (8 * k);
        buf[at] |= y >= top ? v << (y - top) : v >> (top - y);
      }
    x += b - a + gap;
  }
  return x;
}
static int medium(int x, int y, const char* s) { return textF(FONT_M, x, y, s); }
static int large(int x, int y, const char* s) { return textF(FONT_L, x, y, s); }

// part of a ring, clockwise from the top; 256 = a full turn
static void arc(int cx, int cy, int r, int thick, int start, int len) {
  if (len <= 0) return;
  int sx = isin(start), sy = -isin(start + 64), ex = isin(start + len), ey = -isin(start + len + 64);
  int out = r * r + r, in = (r - thick) * (r - thick) + (r - thick);
  for (int y = page * 8; y < page * 8 + 8; y++) {
    int dy = y - cy;
    if (dy < -r || dy > r) continue;
    for (int dx = -r; dx <= r; dx++) {
      int at = cx + dx + ox, d = dx * dx + dy * dy;
      if (at < 0 || at > 127 || d > out || d <= in) continue;
      bool a = sx * dy - sy * dx >= 0, b = ex * dy - ey * dx < 0;  // behind the start, before the end
      if (len >= 256 || (len <= 128 ? a && b : a || b)) buf[at] |= 1 << (y & 7);
    }
  }
}
static void pill(int x, int y, int w, int h) {  // bar with round ends
  if (w < h) w = h;
  int r = h / 2;
  for (int i = 0; i < h; i++) {
    int k = i < r ? r - 1 - i : i - (h - r), in = h > 4 ? (k == r - 1 ? 2 : k == r - 2 ? 1 : 0) : (h > 2 && k == r - 1);
    box(x + in, y + i, w - 2 * in, 1);
  }
}
static void round(int x, int y, int w, int h) {  // outline with round corners
  box(x + 2, y, w - 4, 1);
  box(x + 2, y + h - 1, w - 4, 1);
  box(x, y + 2, 1, h - 4);
  box(x + w - 1, y + 2, 1, h - 4);
  px(x + 1, y + 1), px(x + w - 2, y + 1), px(x + 1, y + h - 2), px(x + w - 2, y + h - 2);
}
static void thickLine(int x0, int y0, int x1, int y1) {
  for (int i = 0; i < 3; i++) line(x0 + i, y0, x1 + i, y1);
}

// the round status icon left of a headline
enum Mark { M_CHECK, M_CROSS, M_BUSY, M_ALERT };
static void badge(Mark m) {
  const int cx = 20, cy = 35;
  if (m == M_BUSY) {
    arc(cx, cy, 17, 1, 0, 256);
    arc(cx, cy, 17, 4, T / 6, 70);
    return;
  }
  arc(cx, cy, 17, 4, 0, 256);
  if (m == M_CHECK) {
    thickLine(12, 35, 17, 40);
    thickLine(17, 40, 26, 30);
  } else if (m == M_CROSS) {
    thickLine(14, 30, 24, 40);
    thickLine(24, 30, 14, 40);
  } else {
    box(19, 26, 3, 11);
    box(19, 40, 3, 3);
  }
}
static void headline(Mark m, const char* title, const char* a, const char* b) {
  badge(m);
  medium(46, 19, title);
  text(46, 36, a);
  text(46, 47, b);
}

// ---------- scenes
static bool known() { return onu.at && T - onu.at < STALE_MS; }
static bool dark() { return onu.rxNw >= 0 && onu.rxNw <= 316 && onu.state != 5; }  // under -35 dBm: no light
static float dbm(long nw) { return 10.0f * log10f(nw / 1e6f); }

static time_t localNow() {
  time_t t = time(nullptr);
  return t < 1700000000 ? 0 : t + cfg.tzMin * 60;
}

static void waiting() {
  char a[32], b[32];
  snprintf(a, sizeof(a), "UART %s", Console::linkName());
  snprintf(b, sizeof(b), "ONU %s", Console::stateName());
  headline(M_BUSY, "Waiting", a, b);
}

static void sPon() {
  static const char* const names[] = {"no OMCI data", "initial", "standby", "serial number", "ranging", "operation", "popup", "emergency stop"};
  if (!known()) return waiting();
  char a[24], b[24] = "";
  const char* name = names[onu.state >= 1 && onu.state <= 7 ? onu.state : 0];
  if (dark()) return headline(M_CROSS, "No light", "check cable", "");
  snprintf(a, sizeof(a), onu.state >= 0 && onu.state <= 9 ? "O%d  %s" : "%.0d%s", onu.state >= 0 && onu.state <= 9 ? onu.state : 0, name);
  if (onu.rxNw > 316) snprintf(b, sizeof(b), "%.1f dBm", dbm(onu.rxNw));
  headline(onu.state == 5 ? M_CHECK : onu.state == 7 ? M_ALERT : M_BUSY, onu.state == 5 ? "Online" : onu.state == 7 ? "Stopped" : "Connecting", a, b);
}

static void sRx() {
  if (!known()) return waiting();
  char s[20];
  bool light = onu.rxNw > 316;
  float v = light ? dbm(onu.rxNw) : -40;
  if (light) {
    snprintf(s, sizeof(s), "%.1f", v);
    text(large(2, 17, s) + 1, 30, "dBm");
  } else {
    medium(2, 21, "No light");
  }
  if (onu.tempMc > -100000) {
    snprintf(s, sizeof(s), "%ld C", (onu.tempMc + 500) / 1000);
    textRight(125, 17, s);
  }
  // -30 to -8 dBm: what a class B+ / C+ receiver can work with
  round(2, 42, 124, 7);
  if (light) {
    int w = (int)((v + 30) * 120 / 22);
    pill(4, 44, w < 3 ? 3 : w > 120 ? 120 : w, 3);
  }
  text(2, 51, "-30");
  textMid(64, 51, !light ? "no signal" : v > -8 ? "too strong" : v >= -25 ? "good" : v >= -27 ? "weak" : "too weak");
  textRight(125, 51, "-8");
}

static void sTrend() {
  int lo = 32767, hi = -32768;
  for (int i = 0; i < histLen; i++) {
    int v = hist[i];
    if (v == HIST_DARK) continue;
    if (v < lo) lo = v;
    if (v > hi) hi = v;
  }
  char s[32];
  if (hi < lo) {
    medium(2, 24, "No light");
  } else {
    int span = hi - lo < 100 ? 100 : hi - lo, base = (hi + lo - span) / 2, last = -1;
    const int step = 2, x0 = 2 + (HIST - histLen) * step;  // newest value on the right
    for (int i = 0; i < histLen; i++) {
      if (hist[i] == HIST_DARK) {
        last = -1;
        continue;
      }
      int x = x0 + i * step, y = 41 - (hist[i] - base) * 22 / span;
      if (last >= 0) {
        line(x - step, last, x, y);
        line(x - step, last + 1, x, y + 1);
      }
      for (int k = 0; k < step; k++)  // dotted fill down to the base line
        for (int j = y + 3 + ((x + k + y + 3) & 1); j < 47; j += 2) px(x + k, j);
      last = y;
    }
    snprintf(s, sizeof(s), "%.1f", hi / 100.0);
    textRight(126, 16, s);
    snprintf(s, sizeof(s), "%.1f", lo / 100.0);
    textRight(126, 38, s);
  }
  box(2, 47, 96, 1);
  snprintf(s, sizeof(s), "dBm, last %d min", (histLen * (int)(POLL_MS / 1000) + 30) / 60);
  text(2, 51, s);
}

static void jack(int x, int y, bool up) {  // a port as on a switch's port map: solid = link
  round(x, y, 28, 24);
  if (up) box(x + 3, y + 3, 22, 18);
  box(x + 9, y + 15, 10, 6, up);  // room for the plug's latch
  for (int i = 0; i < 5; i++) box(x + 6 + i * 4, y + 4, 1, 4, up);
}

static void sLan() {
  if (!known()) return waiting();
  if (onu.ports == 1) {
    const auto& p = onu.port[0];
    jack(6, 23, p.up);
    medium(46, 19, p.up ? p.speed : "No link");
    text(46, 36, p.name);
    text(46, 47, p.up ? "connected" : "no cable");
    return;
  }
  for (int i = 0; i < onu.ports; i++) {
    const auto& p = onu.port[i];
    int x = 2 + i * 64;
    jack(x, 23, p.up);
    text(x + 33, 25, p.name);
    text(x + 33, 37, p.up ? p.speed : "down");
  }
}

static void gauge(int cx, const char* name, int pct) {
  pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
  arc(cx, 32, 16, 1, 0, 256);
  arc(cx, 32, 16, 4, 0, pct * 256 / 100);
  char s[8];
  snprintf(s, sizeof(s), "%d", pct);
  textMid(cx + 1, 29, s);
  textMid(cx, 51, name);
}

static void sOnu() {
  if (!known()) return waiting();
  gauge(18, "Load %", onu.load);
  gauge(58, "Mem %", onu.mem);
  char s[20];
  long m = onu.uptime < 0 ? 0 : onu.uptime / 60;
  if (m >= 1440) snprintf(s, sizeof(s), "%ld d", m / 1440);
  else if (m >= 60) snprintf(s, sizeof(s), "%ld h", m / 60);
  else snprintf(s, sizeof(s), "%ld m", m);
  text(84, 18, "Uptime");
  medium(84, 30, s);
  if (m >= 1440) snprintf(s, sizeof(s), "%ld h %ld m", m / 60 % 24, m % 60);
  else if (m >= 60) snprintf(s, sizeof(s), "%ld min", m % 60);
  else s[0] = 0;
  text(84, 47, s);
}

static void sNet() {
  bool on = WifiMgr::staConnected();
  if (!on) return headline(M_BUSY, "Offline", "looking for", cfg.ssid.c_str());
  int rssi = WiFi.RSSI(), n = rssi >= -60 ? 3 : rssi >= -72 ? 2 : 1;
  pill(18, 44, 5, 5);  // the fan of a wi-fi symbol, weak parts thin
  for (int i = 0; i < 3; i++) arc(20, 46, 10 + i * 8, i < n ? 4 : 1, 256 - 32, 64);
  medium(46, 19, rssi >= -60 ? "Excellent" : rssi >= -72 ? "Good" : "Weak");
  text(46, 36, WiFi.localIP().toString().c_str());
  char s[24];
  snprintf(s, sizeof(s), "%.14s", cfg.ssid.c_str());
  text(46, 47, s);
}

static void sClock() {
  static const char* const days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  time_t t = localNow();
  struct tm d;
  gmtime_r(&t, &d);
  char s[28];
  if (cfg.clock12) snprintf(s, sizeof(s), "%d:%02d", (d.tm_hour + 11) % 12 + 1, d.tm_min);
  else snprintf(s, sizeof(s), "%02d:%02d", d.tm_hour, d.tm_min);
  int w = widthF(FONT_L, s) + (cfg.clock12 ? 16 : 0), x = large(64 - w / 2, 18, s);
  if (cfg.clock12) text(x + 2, 31, d.tm_hour < 12 ? "am" : "pm");
  snprintf(s, sizeof(s), "%s, %d %s", days[d.tm_wday], d.tm_mday, months[d.tm_mon]);
  textMid(64, 47, s);
}

struct Scene {
  const char* name;
  void (*draw)();
};
static const Scene scenes[] = {{"Fibre", sPon},  {"Optical", sRx},  {"Trend", sTrend}, {"Ports", sLan},
                               {"System", sOnu}, {"Network", sNet}, {"Clock", sClock}};
static const int SCENES = 7;

static bool available(int i) {
  if (!(cfg.oledPages & (1 << i))) return false;
  if (i == 2) return histLen >= 2;
  if (i == 6) return localNow() != 0;
  return true;
}
static int following(int i) {
  for (int k = 1; k <= SCENES; k++)
    if (available((i + k) % SCENES)) return (i + k) % SCENES;
  return 5;
}

// ---------- slideshow
static const uint32_t SLIDE_MS = 480, BOOT_MS = 2800;
static int cur = 0, from = -1;      // from = scene sliding out, -1 = none
static uint32_t shownAt = 0, slideAt = 0, pinUntil = 0, wakeUntil = 0;
static volatile bool wantNext = false;
static volatile int updateNow = -1;  // set by the upload at any time
static int updatePct = -1;           // the value the current frame shows, the same for all its pages
static volatile uint32_t updateAt = 0;
static uint32_t bootAt = 0;
static uint32_t onuBootAt = 0;      // the ONU is booting since, 0 = not
static uint32_t onuBootSeen = 0;    // when it last was
static bool online = false;         // setup() is through, the console may be used

static void go(int to) {
  shownAt = T;
  if (to == cur) return;
  from = cur;
  cur = to;
  slideAt = T;
}

// ---------- notices: something just happened. 'real' = at the device itself, that beats the web UI
struct Notice {
  char title[16] = "", a[24] = "", b[24] = "";
  char mark = 'v';
  int8_t pct = -1;
  bool real = false;
  uint32_t until = 0, seq = 0;  // seq 0 = none
};
static const uint32_t NOTICE_MS = 5000, REAL_FIRST_MS = 12000;
static Notice posted, shown;    // shown = the one of the current frame
static Mutex noticeMx;          // posted comes from the web server's and the console's tasks too
static volatile uint32_t realUntil = 0;  // until then the web UI has no say
static volatile int wantScene = -1;

static bool realFirst() { return realUntil && (int32_t)(millis() - realUntil) < 0; }

static void post(bool real, char mark, const char* title, const char* a, const char* b, int pct = -1, uint32_t ms = NOTICE_MS) {
  Lock l(noticeMx);
  if (!real && realFirst()) return;
  strlcpy(posted.title, title, sizeof(posted.title));
  strlcpy(posted.a, a, sizeof(posted.a));
  strlcpy(posted.b, b, sizeof(posted.b));
  posted.mark = mark;
  posted.pct = pct > 100 ? 100 : pct;
  posted.real = real;
  posted.until = millis() + ms;
  if (!++posted.seq) posted.seq = 1;
  if (real) realUntil = (millis() + REAL_FIRST_MS) | 1;
}

static void dismiss() {
  Lock l(noticeMx);
  posted.until = millis();
}

// takes the notice for the next frame, true if the picture changes
static bool latchNotice() {
  Lock l(noticeMx);
  uint32_t was = shown.seq;
  if (posted.seq && (int32_t)(T - posted.until) < 0) shown = posted;
  else shown.seq = 0;
  return shown.seq != was;
}

// On the ESP8266 a serial job shares loop() with the display: a slide would stutter, so wait for it.
static bool mayStart() {
#ifdef ESP8266
  return !Console::jobRunning();
#else
  return true;
#endif
}

static uint32_t dwell() { return cfg.oledSecs * 1000UL; }

static void slideshow() {
  bool booting = online && !strcmp(Console::stateName(), "booting");
  if (booting) onuBootSeen = T;
  if (!booting) onuBootAt = 0;
  else if (!onuBootAt) onuBootAt = T;

  if (shown.seq) {  // the show waits below the notice, on the page that belongs to it
    from = -1;
    shownAt = T;
    if (wantNext) {
      wantNext = false;
      dismiss();
    }
    if (ponChanged && available(0)) cur = 0;
    else if (lanChanged && available(3)) cur = 3;
    if (ponChanged || lanChanged) pinUntil = T + 20000;
    ponChanged = lanChanged = false;
    return;
  }
  if (from >= 0) {
    if (T - slideAt < SLIDE_MS) return;
    from = -1;
  }
  // a console that never gets idle must not stop the show either
  if (!mayStart() && T - shownAt < dwell() + 10000) return;
  if (wantNext) {
    wantNext = false;
    pinUntil = T + 30000;  // picked by hand: stay a while
    go(following(cur));
  } else if (ponChanged) {
    ponChanged = false;
    if (available(0)) {
      pinUntil = T + 15000;
      go(0);
    }
  } else if (wantScene >= 0) {
    int to = wantScene;
    wantScene = -1;
    if (available(to) && !realFirst()) {
      pinUntil = T + 30000;
      go(to);
    }
  } else if (!available(cur)) {
    if (cur != following(cur)) go(following(cur));
  } else if (cfg.oledSecs && T - shownAt >= dwell() && (int32_t)(T - pinUntil) >= 0) {
    go(following(cur));
  }
}

static void header(const char* name) {
  text(2, 1, name);
  box(0, 11, 128, 1);
  int x = 126;
  if (WifiMgr::staConnected()) {
    int rssi = WiFi.RSSI(), k = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) box(112 + i * 4, i < k ? 6 - i * 2 : 7, 3, i < k ? 2 + i * 2 : 1);
    x = 107;
  }
  time_t t = localNow();
  if (t && cur != 6) {
    char s[8];
    int h = t / 3600 % 24;
    if (cfg.clock12) h = (h + 11) % 12 + 1;
    snprintf(s, sizeof(s), cfg.clock12 ? "%d:%02d" : "%02d:%02d", h, (int)(t / 60 % 60));
    textRight(x, 1, s);
    x -= width(s) + 5;
  }
  if (T - Console::activityAt() < 150) box(x - 2, 3, 3, 3);  // talking to the ONU
}

// pager: one dot per page, the current one is a pill that fills up until the next page
static void pager() {
  int n = 0;
  for (int i = 0; i < SCENES; i++) n += available(i);
  if (n < 2) return;
  const int wide = 14;
  int x = 64 - ((n - 1) * 6 + wide) / 2;
  for (int i = 0; i < SCENES; i++) {
    if (!available(i)) continue;
    if (i != cur) {
      box(x, 62, 2, 2);
      x += 6;
      continue;
    }
    bool runs = cfg.oledSecs && (int32_t)(T - pinUntil) >= 0;
    int w = runs ? wide * (T - shownAt) / dwell() : wide;
    box(x, 63, wide, 1);
    box(x, 62, w > wide ? wide : w, 2);
    x += wide + 4;
  }
}

static void drawShow() {
  header(scenes[cur].name);
  const int shift = T / 60000 % 2;  // a pixel left and right every minute against burn-in
  if (from >= 0) {
    const int way = 136;            // screen width and a small gap
    int p = (T - slideAt) * 256 / SLIDE_MS;
    if (p > 256) p = 256;
    int off = way * (p * p * (768 - 2 * p) >> 16) / 256;  // eases in and out
    ox = shift - off;
    scenes[from].draw();
    ox = shift + way - off;
    scenes[cur].draw();
  } else {
    ox = shift;
    scenes[cur].draw();
  }
  ox = 0;
  pager();
}

// t = time since the animation started
static void bootArt(int t) {
  const Logo* l = !cfg.onuBoard.length() ? nullptr : cfg.onuBoard.startsWith("tplink,") ? &LOGO_TPLINK : &LOGO_VSOL;
  if (l) {  // the ONU's logo, uncovered by a scan line; later a glint runs over it now and then
    int x0 = (128 - l->w) / 2, w = t < 900 ? l->w * t / 900 : l->w, row = page - 1;
    if (row >= 0 && row < l->pages)
      for (int i = 0; i < w; i++) buf[x0 + i] |= pgm_read_byte(&l->bits[row * l->w + i]);
    if (t < 900) box(x0 + w, 5, 2, 40);
    else if (t % 2400 > 1200 && t % 2400 < 1900 && row >= 0 && row < l->pages) {
      for (int y = 0; y < 8; y++) {
        int x = (t % 2400 - 1200) * 150 / 700 - (page * 8 + y) / 2;
        for (int i = x; i < x + 4; i++)
          if (i >= 0 && i < 128) buf[i] &= ~(1 << y);
      }
    }
    return;
  }
  if (t > 150) medium(64 - widthF(FONT_M, "OpenWrt Remote") / 2, 22, "OpenWrt Remote");
}

static void ticker(int y, int t) {  // slim progress bar without an end
  const int x = 34, w = 60;
  box(x, y + 1, w, 1);
  int a = (t / 12) % (w + 24) - 24, b = a + 24;
  if (a < 0) a = 0;
  if (b > w) b = w;
  if (b > a) box(x + a, y, b - a, 3);
}

static void drawBoot() {
  int t = T - bootAt;
  bootArt(t);
  if (t < 900) return;
  bool up = WifiMgr::staConnected();
  ticker(48, t);
  char s[28];
  if (up) snprintf(s, sizeof(s), "%s", WiFi.localIP().toString().c_str());
  else if (cfg.ssid.length()) snprintf(s, sizeof(s), "Joining %.16s", cfg.ssid.c_str());
  else strcpy(s, "Starting");
  textMid(64, 55, s);
}

static void drawOnuBoot() {
  int t = T - onuBootAt;
  bootArt(t);
  ticker(48, t);
  char s[24];
  snprintf(s, sizeof(s), "ONU booting, %d s", t / 1000);
  textMid(64, 55, s);
}

static void drawSetup() {
  static const char* const what[] = {"Join", "Password", "Open"};
  const String v[] = {WifiMgr::apName(), cfg.apPass.length() <= 18 ? cfg.apPass : String("(your AP password)"),
                      WiFi.softAPIP().toString()};
  text(2, 1, "Setup");
  box(0, 11, 128, 1);
  int now = T / 3000 % 3;  // the three steps take turns
  for (int i = 0; i < 3; i++) {
    char n[2] = {(char)('1' + i), 0};
    int y = 18 + i * 15;
    if (i == now) arc(8, y + 3, 6, 7, 0, 256);
    else arc(8, y + 3, 6, 1, 0, 256);
    if (i == now) {  // digit cut out of the solid disc
      uint8_t keep[17];
      memcpy(keep, buf, sizeof(keep));
      memset(buf, 0, sizeof(keep));
      text(6, y, n);
      for (int k = 0; k < 17; k++) buf[k] = keep[k] & ~buf[k];
    } else {
      text(6, y, n);
    }
    text(20, y, v[i].c_str());
  }
  textRight(126, 1, what[now]);
}

static void drawPowerLost() {
  char s[24];
  snprintf(s, sizeof(s), "%lu s ago", (unsigned long)((T - Console::gaspTime()) / 1000));
  text(2, 1, "ONU");
  box(0, 11, 128, 1);
  if (T / 600 % 2) badge(M_ALERT);
  medium(46, 19, "Power lost");
  text(46, 36, "ONU is off");
  text(46, 47, s);
}

static void drawOnuUpgrade() {
  text(2, 1, "ONU upgrade");
  box(0, 11, 128, 1);
  headline(M_BUSY, "Upgrading", Upgrade::phase(), "do not unplug");
}

static void drawPercent(const char* head, int pct, const char* below) {
  char s[12];
  snprintf(s, sizeof(s), "%d", pct);
  text(2, 1, head);
  box(0, 11, 128, 1);
  int x = large(64 - widthF(FONT_L, s) / 2 - 6, 18, s);
  medium(x + 1, 27, "%");
  round(2, 46, 124, 7);
  if (pct > 2) pill(4, 48, 120 * pct / 100, 3);
  textMid(64, 55, below);
}

static void drawUpdate() { drawPercent("Updating", updatePct, updatePct < 100 ? "do not unplug" : "restarting"); }

static void drawNotice() {
  if (shown.pct >= 0) {
    drawPercent(shown.title, shown.pct, shown.a);
    return;
  }
  text(2, 1, shown.real ? "ONU" : "Web UI");
  box(0, 11, 128, 1);
  headline(shown.mark == 'v' ? M_CHECK : shown.mark == 'x' ? M_CROSS : shown.mark == '*' ? M_BUSY : M_ALERT, shown.title, shown.a,
           shown.b);
}

static bool powerLost() {
  uint32_t g = Console::gaspTime();
  return g && (int32_t)(g - onuBootSeen) > 0 && T - g < STALE_MS && (!onu.at || (int32_t)(g - onu.at) > 0);
}

static void draw() {
  memset(buf, 0, sizeof(buf));
  ox = 0;
  if (updatePct >= 0) drawUpdate();
  else if (T - bootAt < BOOT_MS || (!online && !WifiMgr::apActive())) drawBoot();
  else if (!WifiMgr::staConnected() && WifiMgr::apActive()) drawSetup();
  else if (Upgrade::active()) drawOnuUpgrade();
  else if (onuBootAt && T - onuBootAt < 120000) drawOnuBoot();
  else if (powerLost()) drawPowerLost();
  else if (shown.seq) drawNotice();
  else drawShow();
}

// ---------- display
static bool i2cSend(uint8_t control, const uint8_t* d, size_t n) {
  while (n) {  // in pieces: the I2C buffers hold 128 bytes
    size_t k = n > 96 ? 96 : n;
    Wire.beginTransmission(addr);
    Wire.write(control);
    Wire.write(d, k);
    if (Wire.endTransmission() != 0) return false;
    d += k;
    n -= k;
  }
  return true;
}

static bool sendPage() {
  uint32_t h = 2166136261u;
  for (uint8_t b : buf) h = (h ^ b) * 16777619u;
  if (h == hashes[page]) return true;
  uint8_t col = chip == Oled::SH1106 ? 2 : 0;  // 132 columns of RAM there, the glass starts at 2
  const uint8_t pos[] = {(uint8_t)(0xB0 | page), col, 0x10};
  if (!i2cSend(0x00, pos, sizeof(pos)) || !i2cSend(0x40, buf, sizeof(buf))) return false;
  hashes[page] = h;
  return true;
}

static bool drawAll() {
  T = millis();
  for (page = 0; page < 8; page++) {
    draw();
    if (!sendPage()) return false;
  }
  page = 0;
  return true;
}

// brightness: 0 = display off, 1 = night, 2 = low, 3 = normal, 4 = full
static int aLevel = -1;
static int level() {
  int day = cfg.oledBright + 1;
  if (!cfg.oledNight || !online || updatePct >= 0 || (int32_t)(T - wakeUntil) < 0) return day;
  time_t t = localNow();
  if (!t) return day;
  int m = t / 60 % 1440, a = cfg.nightFrom, b = cfg.nightTo;
  bool night = a <= b ? m >= a && m < b : m >= a || m < b;
  // a display that is off at night still lights up, dimmed, when someone plugs a cable
  return !night ? day : cfg.oledNight == 2 && !(shown.seq && shown.real) ? 0 : 1;
}
static bool applyLevel() {
  int l = level();
  if (l == aLevel) return true;
  static const uint8_t contrast[] = {0x00, 0x00, 0x10, 0x70, 0xFF};
  // contrast alone hardly dims these panels: shorten the pre-charge and lower VCOMH too
  bool dim = l <= 1;
  const uint8_t c[] = {0x81, contrast[l], 0xD9, (uint8_t)(dim ? 0x11 : chip == Oled::SH1106 ? 0x22 : 0xF1),
                       0xDB, (uint8_t)(dim ? 0x00 : chip == Oled::SH1106 ? 0x35 : 0x40), (uint8_t)(l ? 0xAF : 0xAE)};
  if (!i2cSend(0x00, c, sizeof(c))) return false;
  aLevel = l;
  return true;
}

// a page that doesn't change sends nothing: ask once a second whether the display is still there
static bool alive() {
  static uint32_t last = 0;
  if (T - last < 1000) return true;
  last = T;
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

static bool initPanel() {
  const uint8_t remap[] = {0xAE, (uint8_t)(cfg.oledFlip ? 0xA0 : 0xA1), (uint8_t)(cfg.oledFlip ? 0xC0 : 0xC8),
                           0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40, 0xDA, 0x12, 0xA4, 0xA6};
  static const uint8_t sh[] = {0xAD, 0x8B, 0xD9, 0x22, 0xDB, 0x35};              // built-in DC-DC on
  static const uint8_t ssd[] = {0x8D, 0x14, 0x20, 0x02, 0xD9, 0xF1, 0xDB, 0x40};  // charge pump on, page mode
  static const uint8_t on[] = {0xAF};
  for (int i = 0; i < 8; i++) hashes[i] = 0;
  aLevel = -1;
  return i2cSend(0x00, remap, sizeof(remap)) &&
         (chip == Oled::SH1106 ? i2cSend(0x00, sh, sizeof(sh)) : i2cSend(0x00, ssd, sizeof(ssd))) && drawAll() &&
         i2cSend(0x00, on, sizeof(on));  // applyLevel() may turn it off again
}

static bool pinOk(int p) {
#ifdef ESP8266
  if (p != 4 && p != 5 && p != 12 && p != 14) return false;
#else
  if (p < 0 || (p > 10 && p != 20 && p != 21) || p == BOOT_BUTTON) return false;
#endif
  // probing a wire that goes to the ONU's reset button would press it
  return p != cfg.btnPin && p != cfg.rxPin && p != cfg.txPin && p != LED_PIN;
}

static void lost() {
  addr = 0;
  note = "not found";
}

static void probe() {
  addr = 0;
  if (!wireOn) {
#ifdef ESP8266
    Wire.begin(aSda, aScl);
    Wire.setClock(400000);
#else
    if (!Wire.begin(aSda, aScl, 400000)) {
      note = "i2c error";
      return;
    }
    Wire.setTimeOut(20);
#endif
    wireOn = true;
  }
  for (uint8_t a = 0x3C; a <= 0x3D && !addr; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) addr = a;
  }
  if (!addr) {
    note = "not found";
    return;
  }
  chip = aOled;
  if (aOled == Oled::AUTO) {
    // the low bits of the status byte are a chip id: 3 or 6 on an SSD1306, 8 on an SH1106
    const uint8_t control = 0x00;
    Wire.beginTransmission(addr);
    Wire.write(control);
    Wire.endTransmission();
    int id = Wire.requestFrom((int)addr, 1) == 1 ? Wire.read() & 0x0F : -1;
    chip = id == 3 || id == 6 ? Oled::SSD1306 : Oled::SH1106;
  }
  if (initPanel()) note = "ok";
  else lost();
}

static void release() {
  addr = 0;
  if (!wireOn) return;
#ifdef ESP8266
  if (pinOk(aSda)) pinMode(aSda, INPUT);
  if (pinOk(aScl)) pinMode(aScl, INPUT);
#else
  Wire.end();
#endif
  wireOn = false;
}

static void applySettings() {
  if (addr && pinOk(aSda) && pinOk(aScl)) {  // the old display, unless its pins just got another job
    const uint8_t off = 0xAE;
    i2cSend(0x00, &off, 1);
  }
  release();
  aOled = cfg.oled;
  aSda = cfg.sdaPin;
  aScl = cfg.sclPin;
  aFlip = cfg.oledFlip;
}

static bool usable() {
  if (aOled == Oled::OFF) note = "off";
  else if (!pinOk(aSda) || !pinOk(aScl) || aSda == aScl) note = "check pins";
  else return true;
  return false;
}

// ---------- ONU polling
static long num(const String& s, const char* key, long def) {
  int p = s.indexOf(key);
  if (p < 0) return def;
  p += strlen(key);
  while (p < (int)s.length() && (s[p] == ' ' || s[p] == ':')) p++;
  return s.substring(p, p + 12).toInt();
}

static void ponEvent(int was, bool wasDark) {
  static const char* const names[] = {"", "initial", "standby", "serial number", "ranging", "online", "popup", "emergency stop"};
  char rx[16] = "";
  if (onu.rxNw > 316) snprintf(rx, sizeof(rx), "%.1f dBm", dbm(onu.rxNw));
  if (was < 0 || onu.state < 0) return;  // no answer that time, not an event
  if (onu.state == 5 && was != 5) post(true, 'v', "Fibre up", "online", rx);
  else if (dark() && !wasDark) post(true, 'x', "No fibre", "light lost", "");
  else if (!dark() && wasDark) post(true, 'v', "Fibre in", "connecting", rx);
  else if (was == 5 && onu.state != 5) post(true, '!', "Fibre down", onu.state < 8 ? names[onu.state] : "", rx);
}

static void lanEvent(const char* name, bool up, const char* speed) {
  char t[16];
  snprintf(t, sizeof(t), name[3] ? "LAN %s" : "LAN", name + 3);
  if (up) post(true, 'v', t, "cable in", strcmp(speed, "up") ? speed : "");
  else post(true, 'x', t, "unplugged", "");
  lanChanged = true;
}

// full = with the values that only change slowly
static void parseOnu(const String& s, bool full) {
  bool had = known(), wasDark = dark();
  int was = onu.state;
  auto old = onu;
  onu.state = num(s, "\"state\"", -1);
  onu.rxNw = num(s, "rx_power_nw\"", num(s, "\"rx_nw\"", -1));
  onu.tempMc = num(s, "temperature_mc\"", num(s, "\"temp_mc\"", -1000000));
  int p = -1;
  if (full) {
    onu.uptime = num(s, "UP ", -1);
    p = s.indexOf("LOAD ");  // "LOAD 0.42"
    onu.load = 0;
  }
  if (p >= 0) {
    char* e;
    onu.load = strtol(s.c_str() + p + 5, &e, 10) * 100;
    if (*e == '.') onu.load += strtol(e + 1, nullptr, 10);  // always two decimals
  }
  p = s.indexOf("MEM ");       // "MEM <total> <available>" in KB
  if (full) onu.mem = 0;
  if (p >= 0) {
    char* e;
    long total = strtol(s.c_str() + p + 4, &e, 10), avail = strtol(e, nullptr, 10);
    if (total > 0) onu.mem = 100 - (int)(avail * 100 / total);
  }
  onu.ports = 0;
  for (p = s.indexOf("LAN "); p >= 0 && onu.ports < 2; p = s.indexOf("LAN ", p + 4)) {  // "LAN lan1 1 1000"
    auto& o = onu.port[onu.ports];
    int gap = s.indexOf(' ', p + 4);
    if (gap < 0) break;
    strlcpy(o.name, s.substring(p + 4, gap).c_str(), sizeof(o.name));
    char* e;
    o.up = strtol(s.c_str() + gap, &e, 10) == 1;
    long sp = strtol(e, nullptr, 10);
    if (sp <= 0) strcpy(o.speed, "up");
    else if (sp < 1000) snprintf(o.speed, sizeof(o.speed), "%d M", (int)sp);
    else if (sp % 1000) snprintf(o.speed, sizeof(o.speed), "%d.%d G", (int)(sp / 1000 % 100), (int)(sp % 1000 / 100));
    else snprintf(o.speed, sizeof(o.speed), "%d G", (int)(sp / 1000 % 1000));
    for (int i = 0; had && i < old.ports; i++)
      if (!strcmp(old.port[i].name, o.name) && old.port[i].up != o.up) lanEvent(o.name, o.up, o.speed);
    onu.ports++;
  }
  T = millis();
  onu.at = T ? T : 1;
  if (full && onu.rxNw >= 0) {
    if (histLen == HIST) memmove(hist, hist + 1, sizeof(hist[0]) * --histLen);
    hist[histLen++] = onu.rxNw > 316 ? (int16_t)lroundf(dbm(onu.rxNw) * 100) : HIST_DARK;
  }
  if (had && (was != onu.state || wasDark != dark())) {
    ponChanged = true;
    ponEvent(was, wasDark);  // after the LAN: the fibre matters more
  }
}

static void pollOnu() {
  if (!online || updateNow >= 0 || polling || (int32_t)(millis() - nextPoll) < 0) return;
  // recent console traffic may be U-Boot counting down: anything typed then would stop the boot
  // (an open dashboard keeps the console active: after a minute being logged in is enough)
  // The previous poll itself doesn't count: silence since then means that the shell is still there.
  static uint32_t ownEnd = 0;
  uint32_t act = Console::activityAt();
  bool quiet = millis() - act > 4000 || (ownEnd && (int32_t)(act - ownEnd) < 300), overdue = onu.at && millis() - onu.at > 60000 && Console::idle();
  uint32_t gasp = Console::gaspTime();
  if (gasp && millis() - gasp < 15000) return;  // it is going down, and may be back in U-Boot soon
  bool full = !known() || (int32_t)(millis() - nextFull) >= 0;
  if (!full && Console::termUsed(300000)) return;  // may be in an editor: don't type there every few seconds
  if (Console::rawMode() || Console::jobRunning() || !(quiet || overdue) || maxAllocHeap() < 6000) return;
  auto* j = new Job();
  j->background = true;
  j->usesHelper = true;
  j->maxOut = 1024;
  j->cmd = full ? "sh /tmp/owr.sh oled" : "sh /tmp/owr.sh ev";
  j->done = [full](Job* job) {
    polling = false;
    nextPoll = millis() + (job->ok ? EVENT_MS : POLL_MS);
    if (full) nextFull = millis() + POLL_MS;
    ownEnd = job->ok ? millis() : 0;
    if (job->ok) parseOnu(job->out, full);
  };
  if (Console::submit(j)) {
    polling = true;
  } else {
    delete j;
    nextPoll = millis() + 5000;
  }
}

// the ONU's reset button, pressed by hand. An ONU without power pulls the line low too.
static void watchButton() {
  static uint32_t held = 0, second = 0;
  uint32_t h = Hw::heldByHand(), g = Console::gaspTime();
  bool alive = online && !strcmp(Console::stateName(), "ready") && !(g && millis() - g < 60000) && known();
  if (h && alive && h < 20000) {
    if (h > 500 && h / 1000 + 1 != second) {
      second = h / 1000 + 1;
      char s[24];
      snprintf(s, sizeof(s), "held %d s", (int)(h / 1000));
      post(true, '!', "Reset key", s, h < 1000 ? "now: reboot" : h < 5000 ? "now: nothing" : "now: erase!", -1, 2000);
    }
  } else if (!h && held && held < 20000 && alive) {
    if (held < 1000) post(true, '!', "Reset key", "tapped", "ONU reboots");
    else if (held >= 5000) post(true, '!', "Reset key", "held 5 s", "factory reset");
    else post(true, 'v', "Reset key", "released", "nothing done");
  }
  if (!h) second = 0;
  held = alive || !h ? h : 0;
}

// ---------- time: NTP, or the clock of a browser that opens the web page
static volatile bool saveLater = false;
static void timeLoop() {
  static bool started = false;
  if (!started && online && WifiMgr::staConnected()) {
    started = true;
    configTime(0, 0, "pool.ntp.org");
  }
  const char* board = Console::boardName();
  if (*board && cfg.onuBoard != board) {  // remembered for the logo at the next boot
    cfg.onuBoard = board;
    saveLater = true;
  }
  if (saveLater && from < 0 && updateNow < 0 && Console::flashTry()) {  // no flash writes while a job receives
    saveLater = false;
    saveSettings();
    Console::flashEnd();
  }
}

namespace Oled {

void begin() {
  for (int i = 0; i <= 64; i++) sine[i] = (int8_t)lroundf(127 * sinf(i * 6.2831853f / 256));
  bootAt = millis();
  loop();
}

void ready() {
  online = true;
  nextPoll = millis() + 5000;
}

void next() {
  if (aLevel == 0) wakeUntil = millis() + 20000;  // dark at night: the first press only wakes it
  else wantNext = true;
}

void web(const char* title, const String& a, char mark, int pct) {
  char line[2][24] = {"", ""};  // about 14 characters fit beside the symbol, 21 below the bar
  size_t n = pct >= 0 ? 21 : 14;
  strlcpy(line[0], a.c_str(), n + 1);
  if (pct < 0 && a.length() > n) strlcpy(line[1], a.c_str() + n, n + 1);
  post(false, mark, title, line[0], line[1], pct, mark == '*' ? 10000 : NOTICE_MS);
}

void show(int scene) {
  if (scene >= 0 && scene < SCENES) wantScene = scene;
}

void updating(int pct) {
  updateNow = pct > 100 ? 100 : pct;
  updateAt = millis();
}

void setClock(uint32_t utc, int tzMin) {
  if (time(nullptr) < 1700000000 && utc > 1700000000) {
    struct timeval tv = {};
    tv.tv_sec = utc;
    settimeofday(&tv, nullptr);
  }
  if (tzMin >= -840 && tzMin <= 840 && tzMin != cfg.tzMin) {
    cfg.tzMin = tzMin;
    saveLater = true;
  }
}

void loop() {
  static uint32_t lastFrame = 0, lastProbe = 0;
  static bool drawing = false, noticeEdge = false;
  timeLoop();
  if (updateNow >= 0 && millis() - updateAt > 20000) updateNow = -1;  // upload was broken off
  bool changed = aOled != cfg.oled || aSda != cfg.sdaPin || aScl != cfg.sclPin || aFlip != (int)cfg.oledFlip;
  if (changed) applySettings();
  if (!usable()) {
    release();
    return;
  }
  if (!addr) {
    if (!changed && millis() - lastProbe < PROBE_MS) return;
    lastProbe = millis();
    probe();
    page = 0;
    drawing = false;
    return;
  }
  if (from < 0) pollOnu();
  watchButton();
  bool whole = false;
  if (!drawing) {
    // slides run as fast as the bus allows, 12 fps otherwise. Serial transfers on the ESP8266
    // share this loop, so the animation takes a back seat there.
    uint32_t gap = from >= 0 ? 10 : !online ? 30 : 80;
    if (updateNow >= 0) gap = 200;  // leave the time to the upload
#ifdef ESP8266
    if (Console::jobRunning() && updateNow < 0) gap = 400;
#endif
    if (millis() - lastFrame < gap) return;
    T = lastFrame = millis();
    bool fresh = latchNotice();
    if (updateNow >= 0) from = -1;
    else slideshow();
    if (updateNow != updatePct) {
      whole = true;  // also for the frame that enters or leaves the update screen
      updatePct = updateNow;
    }
    if (!alive() || !applyLevel()) {
      lost();
      lastProbe = millis();
      return;
    }
    if (aLevel == 0) return;
    page = 0;
    drawing = true;
    noticeEdge = fresh;
  }
  // normally one page per call keeps loop() responsive; a slide needs whole frames to look smooth
  if (from >= 0 || !online) whole = true;
#ifdef ESP8266
  if (Console::jobRunning() && updatePct < 0) whole = Upgrade::active();
#endif
  if (noticeEdge) whole = true;  // no mix of two pictures
  noticeEdge = false;
  do {
    draw();
    if (!sendPage()) {
      lost();
      lastProbe = millis();
      drawing = false;
      return;
    }
    if (++page == 8) {
      page = 0;
      drawing = false;
    }
  } while (whole && drawing);
}

String statusJson() {
  String s = "{\"status\":\"";
  s += note;
  s += "\",\"chip\":\"";
  s += !addr ? "" : chip == SH1106 ? "sh1106" : "ssd1306";
  s += "\",\"addr\":";
  s += addr;
  s += ",\"page\":\"";
  s += scenes[cur].name;
  s += "\",\"level\":";
  s += String(aLevel);
  time_t t = localNow();
  char b[8] = "";
  if (t) snprintf(b, sizeof(b), "%02d:%02d", (int)(t / 3600 % 24), (int)(t / 60 % 60));
  s += ",\"time\":\"";
  s += b;
  s += "\"}";
  return s;
}

}  // namespace Oled
