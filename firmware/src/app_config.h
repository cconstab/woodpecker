#pragma once
#include <Arduino.h>

// All settings live in NVS (Preferences) — nothing is compiled in.
// Provisioned via the captive portal / web page; on-time also via touch UI.

struct AppConfig {
  String wifiSsid;
  String wifiPass;
  String haUrl = "http://homeassistant.local:8123";
  String haToken;
  String haEntity = "switch.noise_machine";
  int onTimeS = 60;  // noise machine on-time (clamped by config.h range)
  bool daylightOnly = true;  // only scare between sunrise and sunset (HA sun.sun)
  int minEnergy = 200;       // absolute impulse trigger level (set by Calibrate)
  int screenOffMin = 5;      // backlight off after idle minutes (0 = never)
  int faintCorr = 55;        // faint detector: min rhythm correlation % (0 = off)
  bool tapDetect = true;     // slow work-tapping detector (hole drilling)
};

extern AppConfig config;

void configLoad();
void configSave();
