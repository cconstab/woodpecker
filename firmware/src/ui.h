#pragma once
#include <Arduino.h>

// Touch-screen UI: live audio graph, event log, status bar, and controls.

enum class UiAction { NONE, DEC_TIME, INC_TIME, TEST };

// RGB565 colours for UiStatus::stateColor (usable without TFT_eSPI.h)
#define UI_RED    0xF800
#define UI_GREEN  0x07E0
#define UI_ORANGE 0xFD20
#define UI_CYAN   0x07FF
#define UI_NIGHT  0x7BEF  // mid grey for the NIGHT (holding fire) state
#define UI_YELLOW 0xFFE0

struct UiStatus {
  const char *state;     // "ARMED" / "SCARING" / "COOLDOWN"
  uint16_t stateColor;   // TFT colour for the state text
  bool wifiUp;
  uint32_t detections;
  int onTimeS;           // current configured switch on-time
  bool scaring;          // changes TEST button label to STOP
  int strikesInWindow;   // live strike count feeding the cadence check
  float noiseFloor;
  int trigger;           // absolute impulse trigger level
  String ip;             // shown in the live-numbers line
};

void uiInit();

// Push one 8 ms audio frame into the rolling graph.
// threshold = energy level that counts as an impulse right now.
void uiFrame(float energy, float threshold, bool onset);

// Append a line to the on-screen event log (also echoed to Serial).
void uiLog(const char *fmt, ...);

// Redraw status/buttons if changed and poll touch. Call often; cheap when idle.
// Also turns the backlight off after config.screenOffMin idle minutes;
// a touch wakes it (that tap is swallowed).
UiAction uiTick(const UiStatus &st);

// Wake the screen programmatically (e.g. on a detection).
void uiWake();
