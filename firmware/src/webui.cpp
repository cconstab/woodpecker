// Web UI: status + all settings (WiFi, Home Assistant, on-time), plus manual
// test buttons. Serves the captive portal in provisioning mode.
// Pattern adapted from cyds3_stereo/firmware/src/webui.cpp.

#include "webui.h"
#include "app_config.h"
#include "config.h"
#include "net.h"
#include "detector.h"
#include <WebServer.h>
#include <WiFi.h>
#include <HTTPClient.h>

static WebServer server(80);

static const char PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Woodpecker Detector</title><style>
body{font-family:system-ui,sans-serif;background:#111;color:#eee;max-width:560px;margin:0 auto;padding:16px}
h1{font-size:1.3em}h2{font-size:1.05em;margin-top:1.5em;border-bottom:1px solid #333;padding-bottom:4px}
input,button{width:100%;box-sizing:border-box;background:#222;color:#eee;border:1px solid #444;border-radius:6px;padding:8px;margin:4px 0;font-size:1em}
button{background:#2563eb;border:0;cursor:pointer;font-weight:600}button.alt{background:#374151}
.row{display:flex;gap:8px}.row>*{flex:1}
#st{background:#1a1a1a;border-radius:8px;padding:12px;margin:8px 0}
small{color:#888}label{display:block;margin-top:8px}
.ok{color:#22c55e}.bad{color:#ef4444}
</style></head><body>
<h1>Woodpecker Detector</h1>
<div id=st>
 <div>State: <b id=state>-</b> &nbsp; Detections: <b id=det>-</b></div>
 <div><small>noise floor <span id=floor>-</span> &middot; trigger <span id=trig>-</span> &middot; rhythm <span id=corr>-</span>% &middot; on-time <span id=ot>-</span>s &middot; sun <span id=sun>-</span> &middot; IP <span id=ip>-</span></small></div>
</div>
<div class=row>
 <button onclick="act('teston')">Test switch ON</button>
 <button class=alt onclick="act('testoff')">Switch OFF</button>
 <button class=alt onclick="act('calibrate')">Calibrate (10s)</button>
</div>
<small>Calibrate: press, then drum on the wall like the bird for 10 s —
the trigger level is set to a third of your loudest knock.</small>

<form method=POST action=/save>
<h2>WiFi</h2>
<label>Network <button type=button class=alt style="width:auto;padding:4px 10px" onclick="scan()">scan</button></label>
<input name=ssid id=ssid list=nets value="%SSID%" placeholder="SSID"><datalist id=nets></datalist>
<label>Password</label>
<input name=pass type=password placeholder="%PASSHINT%">
<h2>Home Assistant</h2>
<label>Base URL <small>e.g. http://192.168.1.10:8123</small></label>
<input name=haurl value="%HAURL%">
<label>Long-lived access token <small>%TOKHINT%</small></label>
<input name=hatoken type=password placeholder="leave blank to keep">
<label>Switch entity</label>
<input name=haentity value="%HAENTITY%">
<h2>Behaviour</h2>
<label>Noise machine on-time (seconds, %MINOT%-%MAXOT%)</label>
<input name=ontime type=number min=%MINOT% max=%MAXOT% step=1 value="%ONTIME%">
<label>Impulse trigger level <small>(lower = more sensitive; Calibrate sets this)</small></label>
<input name=minen type=number min=40 max=8000 step=10 value="%MINEN%">
<label>Screen off after <small>(minutes of no touch; 0 = always on; detections wake it)</small></label>
<input name=scroff type=number min=0 max=720 step=1 value="%SCROFF%">
<label>Faint-drumming sensitivity <small>(min rhythm correlation %, 0 = off;
lower = more sensitive, more false-positive risk; live value shows above)</small></label>
<input name=faint type=number min=0 max=95 step=5 value="%FAINT%">
<label><input type=checkbox name=tap value=1 style="width:auto" %TAP%>
Detect slow work-tapping <small>(Acorn Woodpecker hole drilling, 1.5-6 taps/s;
also resembles human hammering, so turn off during DIY)</small></label>
<label><input type=checkbox name=dayonly value=1 style="width:auto" %DAYONLY%>
Daylight only &mdash; never switch on between sunset and sunrise
<small>(sun times come from Home Assistant for your home location)</small></label>
<br><br><button type=submit>Save</button>
</form>
<p><small>Saving new WiFi settings reboots the device. Hold the BOOT button
3&nbsp;s to return to setup-hotspot mode.</small></p>
<script>
function act(a){fetch('/api/action?a='+a)}
function scan(){fetch('/api/scan').then(r=>r.json()).then(j=>{
 document.getElementById('nets').innerHTML=j.map(s=>'<option value="'+s+'">').join('')})}
function poll(){fetch('/api/status').then(r=>r.json()).then(j=>{
 state.textContent=j.state;state.className=j.state=='SCARING'?'bad':'ok';
 det.textContent=j.detections;floor.textContent=j.floor;
 ot.textContent=j.ontime;ip.textContent=j.ip;sun.textContent=j.sun;
 trig.textContent=j.trigger;corr.textContent=j.corr}).catch(()=>{})}
setInterval(poll,2000);poll();
</script></body></html>)HTML";

static String htmlEscape(const String &s) {
  String o = s;
  o.replace("&", "&amp;");
  o.replace("<", "&lt;");
  o.replace("\"", "&quot;");
  return o;
}

static void handleRoot() {
  String page = FPSTR(PAGE);
  page.replace("%SSID%", htmlEscape(config.wifiSsid));
  page.replace("%PASSHINT%", config.wifiPass.isEmpty() ? "" : "(saved — leave blank to keep)");
  page.replace("%HAURL%", htmlEscape(config.haUrl));
  page.replace("%TOKHINT%", config.haToken.isEmpty() ? "not set" : "a token is saved");
  page.replace("%HAENTITY%", htmlEscape(config.haEntity));
  page.replace("%ONTIME%", String(config.onTimeS));
  page.replace("%MINOT%", String(SCARE_ON_MIN_S));
  page.replace("%MAXOT%", String(SCARE_ON_MAX_S));
  page.replace("%DAYONLY%", config.daylightOnly ? "checked" : "");
  page.replace("%TAP%", config.tapDetect ? "checked" : "");
  page.replace("%MINEN%", String(config.minEnergy));
  page.replace("%SCROFF%", String(config.screenOffMin));
  page.replace("%FAINT%", String(config.faintCorr));
  server.send(200, "text/html", page);
}

static void handleSave() {
  String newSsid = server.arg("ssid");
  String newPass = server.arg("pass");
  bool wifiChanged = newSsid != config.wifiSsid || !newPass.isEmpty();

  config.wifiSsid = newSsid;
  if (!newPass.isEmpty()) config.wifiPass = newPass;
  if (server.hasArg("haurl")) config.haUrl = server.arg("haurl");
  if (!server.arg("hatoken").isEmpty()) config.haToken = server.arg("hatoken");
  if (server.hasArg("haentity")) config.haEntity = server.arg("haentity");
  if (server.hasArg("ontime"))
    config.onTimeS = constrain(server.arg("ontime").toInt(),
                               SCARE_ON_MIN_S, SCARE_ON_MAX_S);
  config.daylightOnly = server.hasArg("dayonly");
  config.tapDetect = server.hasArg("tap");
  if (server.hasArg("minen"))
    config.minEnergy = constrain(server.arg("minen").toInt(), 40, 8000);
  if (server.hasArg("scroff"))
    config.screenOffMin = constrain(server.arg("scroff").toInt(), 0, 720);
  if (server.hasArg("faint"))
    config.faintCorr = constrain(server.arg("faint").toInt(), 0, 95);
  configSave();

  if (wifiChanged) {
    server.send(200, "text/html",
                "<meta charset=utf-8><body style='font-family:sans-serif;background:#111;color:#eee'>"
                "<h2>Saved — rebooting</h2><p>The device is joining your WiFi. "
                "Find it at <b>http://woodpecker.local/</b> (or its IP).</p>");
    delay(500);
    ESP.restart();
    return;
  }
  server.sendHeader("Location", "/", true);
  server.send(302, "text/plain", "");
}

static void handleStatus() {
  char buf[224];
  snprintf(buf, sizeof(buf),
           "{\"state\":\"%s\",\"detections\":%lu,\"floor\":%d,\"ontime\":%d,"
           "\"ip\":\"%s\",\"sun\":\"%s\",\"trigger\":%d,\"corr\":%d}",
           detectorStateName(), (unsigned long)detectorDetections(),
           (int)detectorNoiseFloor(), config.onTimeS, netIp().c_str(),
           detectorDaylight() ? "up" : "down", config.minEnergy,
           detectorFaintCorr());
  server.send(200, "application/json", buf);
}

static void handleScan() {
  int n = WiFi.scanNetworks();
  String j = "[";
  for (int i = 0; i < n && i < 15; i++) {
    if (i) j += ",";
    String s = WiFi.SSID(i);
    s.replace("\"", "");
    j += "\"" + s + "\"";
  }
  j += "]";
  WiFi.scanDelete();
  server.send(200, "application/json", j);
}

// Read-only: stream HA's /api/states and pick out switch.* entity ids, so
// the right entity can be found without guessing (HA silently accepts
// turn_on for ids that don't exist). Streamed with a tiny state machine —
// the full states payload is far too big to buffer on-device.
static void handleHaSwitches() {
  if (config.haToken.isEmpty()) {
    server.send(503, "application/json", "{\"error\":\"no token\"}");
    return;
  }
  HTTPClient http;
  http.useHTTP10(true);  // plain body, no chunked framing
  http.setTimeout(15000);
  http.begin(config.haUrl + "/api/states");
  http.addHeader("Authorization", "Bearer " + config.haToken);
  int code = http.GET();
  if (code != 200) {
    http.end();
    server.send(502, "application/json",
                String("{\"error\":\"HA HTTP ") + code + "\"}");
    return;
  }

  auto *stream = http.getStreamPtr();
  const char *key = "\"entity_id\"";
  int ki = 0;            // match progress in key
  int phase = 0;         // 0=looking for key, 1=skip to opening quote, 2=reading value
  String val, out = "[";
  bool first = true;
  uint32_t deadline = millis() + 15000;
  int found = 0;
  while ((http.connected() || stream->available()) && millis() < deadline &&
         found < 24) {
    if (!stream->available()) { delay(1); continue; }
    char c = stream->read();
    if (phase == 0) {
      ki = (c == key[ki]) ? ki + 1 : (c == key[0] ? 1 : 0);
      if (!key[ki]) { phase = 1; ki = 0; }
    } else if (phase == 1) {
      if (c == '"') { phase = 2; val = ""; }
    } else {
      if (c == '"') {
        phase = 0;
        if (val.startsWith("switch.") && out.indexOf("\"" + val + "\"") < 0) {
          if (!first) out += ",";
          out += "\"" + val + "\"";
          first = false;
          found++;
        }
      } else if (val.length() < 80) {
        val += c;
      }
    }
  }
  http.end();
  out += "]";
  server.send(200, "application/json", out);
}

// Read-only diagnostic: list HA entities whose id contains ?q=, with their
// live states. Streamed like handleHaSwitches.
static void handleHaFind() {
  if (config.haToken.isEmpty()) {
    server.send(503, "application/json", "{\"error\":\"no token\"}");
    return;
  }
  String q = server.arg("q");
  q.toLowerCase();
  HTTPClient http;
  http.useHTTP10(true);
  http.setTimeout(15000);
  http.begin(config.haUrl + "/api/states");
  http.addHeader("Authorization", "Bearer " + config.haToken);
  int code = http.GET();
  if (code != 200) {
    http.end();
    server.send(502, "application/json",
                String("{\"error\":\"HA HTTP ") + code + "\"}");
    return;
  }
  auto *stream = http.getStreamPtr();
  const char *kId = "\"entity_id\"";
  const char *kSt = "\"state\"";
  int ki = 0, phase = 0;  // 0 find id-key, 1 id-quote, 2 id, 3 find state-key, 4 quote, 5 state
  String id, st, out = "[";
  bool first = true;
  uint32_t deadline = millis() + 15000;
  int found = 0;
  while ((http.connected() || stream->available()) && millis() < deadline &&
         found < 20) {
    if (!stream->available()) { delay(1); continue; }
    char c = stream->read();
    const char *key = (phase == 0) ? kId : kSt;
    switch (phase) {
      case 0: case 3:
        ki = (c == key[ki]) ? ki + 1 : (c == key[0] ? 1 : 0);
        if (!key[ki]) { phase++; ki = 0; }
        break;
      case 1: if (c == '"') { phase = 2; id = ""; } break;
      case 2:
        if (c == '"') phase = 3;
        else if (id.length() < 80) id += c;
        break;
      case 4: if (c == '"') { phase = 5; st = ""; } break;
      case 5:
        if (c == '"') {
          phase = 0;
          String lid = id; lid.toLowerCase();
          if (q.isEmpty() || lid.indexOf(q) >= 0) {
            if (!first) out += ",";
            out += "{\"id\":\"" + id + "\",\"state\":\"" + st + "\"}";
            first = false;
            found++;
          }
        } else if (st.length() < 40) st += c;
        break;
    }
  }
  http.end();
  out += "]";
  server.send(200, "application/json", out);
}

// Read-only: HA's current state of the configured switch entity.
static void handleHaState() {
  if (config.haToken.isEmpty()) {
    server.send(503, "application/json", "{\"error\":\"no token\"}");
    return;
  }
  HTTPClient http;
  http.setTimeout(8000);
  http.begin(config.haUrl + "/api/states/" + config.haEntity);
  http.addHeader("Authorization", "Bearer " + config.haToken);
  int code = http.GET();
  String state = "?";
  if (code == 200) {
    String body = http.getString();
    int i = body.indexOf("\"state\":\"");
    if (i >= 0) {
      int e = body.indexOf('"', i + 9);
      if (e > 0) state = body.substring(i + 9, e);
    }
  }
  http.end();
  server.send(200, "application/json",
              String("{\"entity\":\"") + config.haEntity + "\",\"http\":" +
                  code + ",\"state\":\"" + state + "\"}");
}

static void handleAction() {
  String a = server.arg("a");
  if (a == "teston") detectorManual(true);
  else if (a == "testoff") detectorManual(false);
  else if (a == "calibrate") detectorCalibrate();
  else { server.send(400, "application/json", "{\"ok\":false}"); return; }
  server.send(200, "application/json", "{\"ok\":true}");
}

void webuiBegin() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/scan", HTTP_GET, handleScan);
  server.on("/api/haswitches", HTTP_GET, handleHaSwitches);
  server.on("/api/hastate", HTTP_GET, handleHaState);
  server.on("/api/hafind", HTTP_GET, handleHaFind);
  server.on("/api/action", HTTP_GET, handleAction);
  // Captive-portal probes -> redirect to our page
  server.onNotFound([]() {
    if (netMode() == NetMode::PORTAL) {
      server.sendHeader("Location", "http://" + netIp() + "/", true);
      server.send(302, "text/plain", "");
    } else {
      server.send(404, "text/plain", "not found");
    }
  });
  server.begin();
  Serial.println("[web] server started");
}

void webuiLoop() { server.handleClient(); }
