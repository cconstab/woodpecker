// Adapted from cyds3_stereo/firmware/src/net.cpp.
#include "net.h"
#include "app_config.h"
#include <WiFi.h>
#include <DNSServer.h>

static NetMode mode = NetMode::OFFLINE;
static DNSServer dns;
static char apName[32];
static uint32_t lastReconnectMs = 0;
static bool everOnline = false;
static uint32_t staSinceMs = 0;

// If we have never connected since boot (bad password, wrong network...),
// give STA this long before falling back to the provisioning hotspot.
static const uint32_t FIRST_CONNECT_TIMEOUT_MS = 45000;

void netBegin() {
  snprintf(apName, sizeof(apName), "Woodpecker-%04X",
           (uint16_t)(ESP.getEfuseMac() & 0xFFFF));
  WiFi.setHostname("woodpecker");

  if (config.wifiSsid.isEmpty()) {
    netStartPortal();
    return;
  }
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(config.wifiSsid.c_str(), config.wifiPass.c_str());
  mode = NetMode::CONNECTING;
  staSinceMs = millis();
  Serial.printf("[net] connecting to %s\n", config.wifiSsid.c_str());
}

void netStartPortal() {
  WiFi.disconnect(true);
  // AP+STA so the web page's network scan works while the portal is up.
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(apName);
  dns.start(53, "*", WiFi.softAPIP());  // answer every DNS query with our IP
  mode = NetMode::PORTAL;
  Serial.printf("[net] provisioning AP '%s' at %s\n", apName,
                WiFi.softAPIP().toString().c_str());
}

void netLoop() {
  if (mode == NetMode::PORTAL) {
    dns.processNextRequest();
    return;
  }
  wl_status_t st = WiFi.status();
  if (st == WL_CONNECTED) {
    if (mode != NetMode::ONLINE) {
      mode = NetMode::ONLINE;
      everOnline = true;
      Serial.printf("[net] online, IP %s\n", WiFi.localIP().toString().c_str());
    }
    return;
  }
  // Never connected since boot and credentials keep failing: reopen the
  // setup hotspot so a bad password can't strand the device.
  if (!everOnline && millis() - staSinceMs > FIRST_CONNECT_TIMEOUT_MS) {
    Serial.println("[net] could not join (bad password?) - reopening setup hotspot");
    netStartPortal();
    return;
  }
  if (mode == NetMode::ONLINE) {
    mode = NetMode::OFFLINE;
    Serial.println("[net] connection lost");
  }
  // WiFi.setAutoReconnect covers most cases; kick it if it stays down
  if (millis() - lastReconnectMs > 15000) {
    lastReconnectMs = millis();
    if (mode != NetMode::CONNECTING) {
      WiFi.disconnect();
      WiFi.begin(config.wifiSsid.c_str(), config.wifiPass.c_str());
      mode = NetMode::CONNECTING;
    } else {
      mode = NetMode::OFFLINE;  // give the next kick a fresh begin()
    }
  }
}

NetMode netMode() { return mode; }

String netIp() {
  return (mode == NetMode::PORTAL) ? WiFi.softAPIP().toString()
                                   : WiFi.localIP().toString();
}

const char *netApName() { return apName; }
