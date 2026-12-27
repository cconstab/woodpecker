#pragma once
#include <Arduino.h>

// Interface main.cpp exposes to the web UI.

const char *detectorStateName();  // "ARMED" / "SCARING" / "COOLDOWN"
uint32_t detectorDetections();
float detectorNoiseFloor();
bool detectorScaring();
bool detectorDaylight();  // HA sun.sun says the sun is up (true if unknown)
void detectorManual(bool on);  // manual test ON / stop OFF (same as touch TEST)
void detectorCalibrate();      // 10 s window: demo-drum the wall, trigger = peak/3
int detectorFaintCorr();       // last rhythm correlation, percent (live debug)
