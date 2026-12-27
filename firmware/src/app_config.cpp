#include "app_config.h"
#include "config.h"
#include <Preferences.h>

AppConfig config;
static Preferences prefs;

void configLoad() {
  prefs.begin("woodpecker");
  config.wifiSsid = prefs.getString("ssid", "");
  config.wifiPass = prefs.getString("pass", "");
  config.haUrl = prefs.getString("haurl", config.haUrl);
  config.haToken = prefs.getString("hatoken", "");
  config.haEntity = prefs.getString("haentity", config.haEntity);
  config.onTimeS = constrain(prefs.getInt("ontime", SCARE_ON_DEFAULT_S),
                             SCARE_ON_MIN_S, SCARE_ON_MAX_S);
  config.daylightOnly = prefs.getBool("dayonly", true);
  config.minEnergy = constrain(prefs.getInt("minen", ONSET_MIN_ENERGY), 40, 8000);
  config.screenOffMin = constrain(prefs.getInt("scroff", 5), 0, 720);
  config.faintCorr = constrain(prefs.getInt("faint", 55), 0, 95);
  config.tapDetect = prefs.getBool("tap", true);
}

void configSave() {
  prefs.putString("ssid", config.wifiSsid);
  prefs.putString("pass", config.wifiPass);
  prefs.putString("haurl", config.haUrl);
  prefs.putString("hatoken", config.haToken);
  prefs.putString("haentity", config.haEntity);
  prefs.putInt("ontime", config.onTimeS);
  prefs.putBool("dayonly", config.daylightOnly);
  prefs.putInt("minen", config.minEnergy);
  prefs.putInt("scroff", config.screenOffMin);
  prefs.putInt("faint", config.faintCorr);
  prefs.putBool("tap", config.tapDetect);
}
