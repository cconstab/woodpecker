#pragma once
#include <Arduino.h>

// WiFi management, adapted from cyds3_stereo: STA when credentials exist,
// captive-portal provisioning AP otherwise (or on demand).

enum class NetMode { PORTAL, CONNECTING, ONLINE, OFFLINE };

void netBegin();        // STA if credentials exist, else captive-portal AP
void netLoop();         // reconnect handling + DNS server in portal mode
void netStartPortal();  // force provisioning AP
NetMode netMode();
String netIp();
const char *netApName();
