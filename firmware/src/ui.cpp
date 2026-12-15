// Touch-screen UI for the woodpecker detector (FNK0104B, 320x240 landscape).
//
//  +------------------------------------------------+ 0
//  | ARMED                          D:3          (o) |   status bar
//  +------------------------------------------------+ 28
//  | rolling energy graph (2.5 s), impulses in red,  |
//  | threshold line in grey                          |
//  +------------------------------------------------+ 128
//  | strikes 2    floor 43                           |   live numbers
//  +------------------------------------------------+ 150
//  | 012:44 DETECT #3 -> switch ON                   |
//  | 013:44 switch OFF (60s)                         |   event log
//  | 014:14 re-armed                                 |
//  +------------------------------------------------+ 206
//  | [ - ]   ON TIME 60s   [ + ]        [ TEST ]     |   controls
//  +------------------------------------------------+ 240

#include "ui.h"
#include <TFT_eSPI.h>
#include <FT6336U.h>
#include <stdarg.h>
#include "config.h"
#include "app_config.h"

static TFT_eSPI tft;
static FT6336U ctp(PIN_I2C_SDA, PIN_I2C_SCL, PIN_TOUCH_RST, PIN_TOUCH_INT);

// Layout
static const int W = 320, H = 240;
static const int GRAPH_Y = 28, GRAPH_H = 100;
static const int INFO_Y = 132;
static const int LOG_Y = 152, LOG_LINES = 3, LOG_LINE_H = 17;
static const int BTN_Y = 208, BTN_H = 31;
// Button zones (x0, x1)
static const int BTN_DEC_X0 = 0, BTN_DEC_X1 = 54;
static const int LBL_X0 = 58, LBL_X1 = 168;
static const int BTN_INC_X0 = 172, BTN_INC_X1 = 226;
static const int BTN_TEST_X0 = 232, BTN_TEST_X1 = 319;

static const uint16_t COL_BG = TFT_BLACK;
static const uint16_t COL_GRID = 0x2104;   // very dark grey
static const uint16_t COL_THRESH = 0x7BEF; // mid grey
static const uint16_t COL_BAR = 0x0580;    // green
static const uint16_t COL_ONSET = TFT_RED;

static int cursorX = 0;

// Cached state for change-only redraws
static String lastState = "";
static bool lastWifi = false;
static uint32_t lastDet = 0xFFFFFFFF;
static int lastOnTime = -1;
static bool lastScaring = false;
static int lastStrikes = -1;
static int lastFloor = -1;

static char logLines[LOG_LINES][44];
static int logCount = 0;

// Screen sleep (backlight off after idle; touch or uiWake() turns it back on)
static bool screenOff = false;
static uint32_t lastActivityMs = 0;
static uint32_t wakeGraceUntil = 0;

void uiWake() {
  lastActivityMs = millis();
  if (!screenOff) return;
  screenOff = false;
  digitalWrite(PIN_LCD_BL, HIGH);
}

// ------------------------------------------------------------- drawing ----
static void drawButtons(int onTimeS, bool scaring) {
  tft.fillRect(0, BTN_Y, W, H - BTN_Y, COL_BG);
  tft.setTextFont(4);
  tft.setTextDatum(MC_DATUM);
  // minus
  tft.fillRoundRect(BTN_DEC_X0, BTN_Y, BTN_DEC_X1 - BTN_DEC_X0, BTN_H, 6, 0x39E7);
  tft.setTextColor(TFT_WHITE, 0x39E7);
  tft.drawString("-", (BTN_DEC_X0 + BTN_DEC_X1) / 2, BTN_Y + BTN_H / 2);
  // on-time label
  tft.setTextFont(2);
  tft.setTextColor(TFT_CYAN, COL_BG);
  char buf[20];
  if (onTimeS >= 60 && onTimeS % 60 == 0) snprintf(buf, sizeof(buf), "ON TIME %dm", onTimeS / 60);
  else snprintf(buf, sizeof(buf), "ON TIME %ds", onTimeS);
  tft.drawString(buf, (LBL_X0 + LBL_X1) / 2, BTN_Y + BTN_H / 2);
  // plus
  tft.setTextFont(4);
  tft.fillRoundRect(BTN_INC_X0, BTN_Y, BTN_INC_X1 - BTN_INC_X0, BTN_H, 6, 0x39E7);
  tft.setTextColor(TFT_WHITE, 0x39E7);
  tft.drawString("+", (BTN_INC_X0 + BTN_INC_X1) / 2, BTN_Y + BTN_H / 2);
  // test / stop
  uint16_t tc = scaring ? TFT_RED : 0x0400;
  tft.fillRoundRect(BTN_TEST_X0, BTN_Y, BTN_TEST_X1 - BTN_TEST_X0, BTN_H, 6, tc);
  tft.setTextFont(2);
  tft.setTextColor(TFT_WHITE, tc);
  tft.drawString(scaring ? "STOP" : "TEST", (BTN_TEST_X0 + BTN_TEST_X1) / 2, BTN_Y + BTN_H / 2);
  tft.setTextDatum(TL_DATUM);
}

static void drawLog() {
  tft.fillRect(0, LOG_Y, W, LOG_LINES * LOG_LINE_H, COL_BG);
  tft.setTextFont(2);
  tft.setTextColor(0xBDF7, COL_BG);
  for (int i = 0; i < logCount; i++)
    tft.drawString(logLines[i], 4, LOG_Y + i * LOG_LINE_H);
}

// --------------------------------------------------------------- public ----
void uiInit() {
  pinMode(PIN_LCD_BL, OUTPUT);
  digitalWrite(PIN_LCD_BL, HIGH);
  lastActivityMs = millis();
  tft.init();
  tft.setRotation(1);  // landscape, USB on the right
  tft.fillScreen(COL_BG);
  ctp.begin();

  tft.setTextFont(4);
  tft.setTextColor(TFT_WHITE, COL_BG);
  tft.drawString("Woodpecker detector", 4, 60);
  tft.setTextFont(2);
  tft.drawString("starting...", 4, 92);
  drawButtons(SCARE_ON_DEFAULT_S, false);
}

void uiFrame(float energy, float threshold, bool onset) {
  static const float SCALE = 1.0f / log10f(1.0f + 32768.0f);
  auto toH = [](float v) {
    float n = log10f(1.0f + max(0.0f, v)) * SCALE;
    return (int)(min(1.0f, n) * (GRAPH_H - 1));
  };
  int h = toH(energy);
  int ht = toH(threshold);
  int x = cursorX;
  int yBase = GRAPH_Y + GRAPH_H - 1;

  tft.drawFastVLine(x, GRAPH_Y, GRAPH_H, COL_BG);
  if (h > 0) tft.drawFastVLine(x, yBase - h, h + 1, onset ? COL_ONSET : COL_BAR);
  if (ht > h) tft.drawPixel(x, yBase - ht, COL_THRESH);
  // moving cursor line
  int nx = (x + 1) % W;
  tft.drawFastVLine(nx, GRAPH_Y, GRAPH_H, COL_GRID);
  cursorX = nx;
}

void uiLog(const char *fmt, ...) {
  char msg[37];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  uint32_t s = millis() / 1000;
  char line[44];
  snprintf(line, sizeof(line), "%03lu:%02lu %s", (unsigned long)(s / 60),
           (unsigned long)(s % 60), msg);
  Serial.printf("[ui] %s\n", line);

  if (logCount == LOG_LINES) {
    for (int i = 0; i < LOG_LINES - 1; i++) strcpy(logLines[i], logLines[i + 1]);
    logCount--;
  }
  strcpy(logLines[logCount++], line);
  drawLog();
}

static UiAction pollTouch(uint32_t now) {
  static uint32_t nextScan = 0, nextFire = 0;
  static bool wasDown = false;
  if (now < nextScan) return UiAction::NONE;
  nextScan = now + 60;

  FT6336U_TouchPointType tp = ctp.scan();
  bool down = tp.touch_count > 0;
  if (!down) { wasDown = false; return UiAction::NONE; }

  lastActivityMs = now;
  // Screen off: the first touch only wakes the display — swallow it (and a
  // short grace window) so the wake tap can't press a button underneath.
  if (screenOff || now < wakeGraceUntil) {
    if (screenOff) {
      uiWake();
      wakeGraceUntil = now + 400;
    }
    wasDown = true;
    return UiAction::NONE;
  }

  // Panel is native portrait 240x320; map to landscape rotation 1.
  int x = tp.tp[0].y;            // 0..319
  int y = (H - 1) - tp.tp[0].x;  // 0..239

  // First press fires immediately; holding +/- repeats every 300 ms.
  bool fire = !wasDown || now >= nextFire;
  wasDown = true;
  if (!fire) return UiAction::NONE;
  nextFire = now + 300;

  if (y >= BTN_Y - 6) {  // small grace above the button row
    if (x <= BTN_DEC_X1 + 4) return UiAction::DEC_TIME;
    if (x >= BTN_INC_X0 - 4 && x <= BTN_INC_X1 + 4) return UiAction::INC_TIME;
    if (x >= BTN_TEST_X0 - 4) return UiAction::TEST;
  }
  return UiAction::NONE;
}

UiAction uiTick(const UiStatus &st) {
  uint32_t now = millis();

  if (!screenOff && config.screenOffMin > 0 &&
      now - lastActivityMs > (uint32_t)config.screenOffMin * 60000UL) {
    screenOff = true;
    digitalWrite(PIN_LCD_BL, LOW);
  }

  // Status bar
  if (lastState != st.state || lastWifi != st.wifiUp || lastDet != st.detections) {
    tft.fillRect(0, 0, W, 26, COL_BG);
    tft.setTextFont(4);
    tft.setTextColor(st.stateColor, COL_BG);
    tft.drawString(st.state, 4, 1);
    tft.setTextFont(2);
    tft.setTextColor(TFT_WHITE, COL_BG);
    char buf[16];
    snprintf(buf, sizeof(buf), "D:%lu", (unsigned long)st.detections);
    tft.drawString(buf, 240, 6);
    tft.fillCircle(306, 12, 6, st.wifiUp ? 0x0580 : TFT_YELLOW);
    lastState = st.state;
    lastWifi = st.wifiUp;
    lastDet = st.detections;
  }

  // Live numbers line (throttled by change)
  static String lastIp = "";
  static int lastTrig = -1;
  if (st.strikesInWindow != lastStrikes || (int)st.noiseFloor != lastFloor ||
      st.ip != lastIp || st.trigger != lastTrig) {
    tft.fillRect(0, INFO_Y, W, 17, COL_BG);
    tft.setTextFont(2);
    tft.setTextColor(0x7BEF, COL_BG);
    char buf[64];
    snprintf(buf, sizeof(buf), "strikes %d   floor %d   trig %d",
             st.strikesInWindow, (int)st.noiseFloor, st.trigger);
    tft.drawString(buf, 4, INFO_Y);
    tft.setTextDatum(TR_DATUM);
    tft.setTextColor(UI_CYAN, COL_BG);
    tft.drawString(st.ip, W - 4, INFO_Y);
    tft.setTextDatum(TL_DATUM);
    lastStrikes = st.strikesInWindow;
    lastFloor = (int)st.noiseFloor;
    lastIp = st.ip;
    lastTrig = st.trigger;
  }

  // Buttons
  if (st.onTimeS != lastOnTime || st.scaring != lastScaring) {
    drawButtons(st.onTimeS, st.scaring);
    lastOnTime = st.onTimeS;
    lastScaring = st.scaring;
  }

  return pollTouch(now);
}
