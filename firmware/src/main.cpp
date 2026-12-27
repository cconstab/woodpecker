// Woodpecker detector — Freenove FNK0104 ESP32-S3 Display ("CYD-S3")
//
// Listens on the board's onboard MEMS microphone (ES8311 codec, I2S) for
// woodpecker drumming — a rapid, regular burst of sharp knocks — and, when
// detected, turns on a Home Assistant switch wired to a noise machine.
//
// Pipeline: ES8311 ADC -> I2S @16 kHz -> 8 ms frames -> high-pass ->
// mean|x| energy -> adaptive noise floor -> impulse onsets -> cadence check
// (strike count + inter-onset regularity) -> HA REST switch.turn_on.
//
// No compiled-in settings: WiFi and Home Assistant are provisioned via a
// captive-portal hotspot (Woodpecker-XXXX) / web page, stored in NVS.
// Touch screen: live energy graph, event log, on-time - / + and TEST/STOP.
// Hold BOOT 3 s to return to the setup hotspot.
//
// Status LED (WS2812B): green=armed, blue blink=impulse heard, red=scaring,
// cyan=setup hotspot, yellow=no WiFi, purple=codec error.

#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <Adafruit_NeoPixel.h>
#include "config.h"
#include "app_config.h"
#include "net.h"
#include "webui.h"
#include "detector.h"
#include "es8311.h"
#include "ui.h"

static const int FRAME_SAMPLES = (SAMPLE_RATE * FRAME_MS) / 1000;

static I2SClass i2s;
static Adafruit_NeoPixel led(1, PIN_RGB_LED, NEO_GRB + NEO_KHZ800);

// ---------------------------------------------------------------- state ----
enum class ScareState { IDLE, SCARING, COOLDOWN };
static ScareState scareState = ScareState::IDLE;
static uint32_t stateSince = 0;

static float noiseFloor = 100.0f;  // adaptive, raw 16-bit amplitude units
static uint32_t lastOnsetMs = 0;
static uint32_t ledFlashUntil = 0;

static const int MAX_ONSETS = 64;
static uint32_t onsetTimes[MAX_ONSETS];
static int onsetHead = 0, onsetCount = 0;

static uint32_t detections = 0;

// ------------------------------------------------------- sun (daylight) ----
// Woodpeckers only drum in daylight. HA's sun.sun entity knows sunrise and
// sunset for the home's location; poll it every 5 min and hold fire at night
// when config.daylightOnly is set. Fail-open: unknown counts as daylight.
static bool sunAbove = true;
static uint32_t lastSunPollMs = 0;

static bool nightHold() { return config.daylightOnly && !sunAbove; }

// ------------------------------------------------------ faint drumming ----
// Autocorrelate the 2 s band-energy envelope: drumming at 8-25 strikes/s
// shows a periodic peak even when single strikes stay under the trigger.
static float envBuf[FAINT_WIN_FRAMES];
static int envIdx = 0;
static int faintStreak = 0;
static int lastCorrPct = 0;   // live debug, shown on the web page
static float faintHz = 0;

static void envPush(float e) {
  envBuf[envIdx] = e;
  envIdx = (envIdx + 1) % FAINT_WIN_FRAMES;
}

int detectorFaintCorr() { return lastCorrPct; }

static uint32_t faintHoldUntil = 0;

static bool faintTick(uint32_t now) {
  static uint32_t lastRun = 0;
  if (config.faintCorr <= 0) return false;
  if (now < faintHoldUntil) return false;
  if (now - lastRun < FAINT_RUN_MS) return false;
  lastRun = now;

  // Onset function, not the raw envelope: positive frame-to-frame energy
  // increases. A smooth sustained sound (cough, speech, fan) autocorrelates
  // strongly at short lags just by being smooth; differencing removes that,
  // leaving only impulsive spikes — rhythm alone can score. (Standard
  // beat-tracking trick.)
  float w[FAINT_WIN_FRAMES];
  float prev = envBuf[envIdx % FAINT_WIN_FRAMES];
  float mean = 0, peak = 0;
  for (int i = 0; i < FAINT_WIN_FRAMES; i++) {
    float cur = envBuf[(envIdx + i) % FAINT_WIN_FRAMES];
    w[i] = max(0.0f, cur - prev);
    prev = cur;
    mean += w[i];
    peak = max(peak, cur);
  }
  mean /= FAINT_WIN_FRAMES;
  // Need *some* activity above the floor, else we correlate hiss. Kept low:
  // the rhythm requirement (and 2-window streak) does the discriminating.
  if (peak < max(noiseFloor * 2.0f, 12.0f)) {
    lastCorrPct = 0;
    faintStreak = 0;
    return false;
  }
  float norm = 0;
  for (int i = 0; i < FAINT_WIN_FRAMES; i++) {
    w[i] -= mean;
    norm += w[i] * w[i];
  }
  if (norm < 1e-3f) { lastCorrPct = 0; faintStreak = 0; return false; }

  // Normalized autocorrelation over the drumming cadence lags.
  float best = 0;
  int bestLag = 0;
  for (int lag = FAINT_LAG_MIN; lag <= FAINT_LAG_MAX; lag++) {
    float s = 0;
    for (int i = 0; i < FAINT_WIN_FRAMES - lag; i++) s += w[i] * w[i + lag];
    float r = s / norm;
    if (r > best) { best = r; bestLag = lag; }
  }
  lastCorrPct = (int)(best * 100.0f);
  faintHz = bestLag ? 1000.0f / (bestLag * FRAME_MS) : 0;
  if (lastCorrPct >= 25)
    Serial.printf("[faint] corr %d%% %.0f/s peak %.0f floor %.0f\n",
                  lastCorrPct, faintHz, peak, noiseFloor);

  if (lastCorrPct >= config.faintCorr) {
    bool strong = lastCorrPct >= config.faintCorr + FAINT_STRONG_MARGIN;
    if (strong || ++faintStreak >= FAINT_STREAK) {
      faintStreak = 0;
      faintHoldUntil = now + 10000;  // no refire bursts if the HA call fails
      return true;
    }
  } else {
    faintStreak = 0;
  }
  return false;
}

// ---------------------------------------------------------- calibration ----
// 10 s window where the user demo-drums the wall; the loudest frame sets the
// absolute trigger to peak/3, so comparable drumming clears it with margin.
static uint32_t calUntil = 0;
static float calPeak = 0;

void detectorCalibrate() {
  calUntil = millis() + 10000;
  calPeak = 0;
  uiWake();
  uiLog("CALIBRATE: drum the wall now!");
}

static bool calTick(uint32_t now, float e) {
  if (calUntil == 0) return false;
  if (now < calUntil) {
    calPeak = max(calPeak, e);
    return true;
  }
  calUntil = 0;
  if (calPeak < 120) {
    uiLog("cal: heard nothing loud, kept %d", config.minEnergy);
  } else {
    config.minEnergy = constrain((int)(calPeak / 3.0f), 40, 8000);
    configSave();
    uiLog("cal: peak %d -> trigger %d", (int)calPeak, config.minEnergy);
  }
  return false;
}

static void sunPoll(uint32_t now) {
  if (netMode() != NetMode::ONLINE || config.haToken.isEmpty()) return;
  if (lastSunPollMs != 0 && now - lastSunPollMs < 5 * 60 * 1000UL) return;
  lastSunPollMs = now;
  HTTPClient http;
  http.setTimeout(5000);
  http.begin(config.haUrl + "/api/states/sun.sun");
  http.addHeader("Authorization", "Bearer " + config.haToken);
  int code = http.GET();
  if (code == 200) {
    String body = http.getString();
    int i = body.indexOf("\"state\":\"");
    if (i >= 0) {
      bool above = body.startsWith("above", i + 9);
      if (above != sunAbove) {
        sunAbove = above;
        if (config.daylightOnly)
          uiLog(above ? "sunrise - armed" : "sunset - holding fire");
      }
    }
  }
  http.end();
}

// ------------------------------------------------------------------ LED ----
static void showStatus() {
  uint32_t c;
  if (millis() < ledFlashUntil)                 c = led.Color(0, 0, 80);   // impulse
  else if (scareState == ScareState::SCARING)   c = led.Color(120, 0, 0);  // scaring
  else if (netMode() == NetMode::PORTAL)        c = led.Color(0, 60, 60);  // setup
  else if (netMode() != NetMode::ONLINE)        c = led.Color(80, 60, 0);  // no wifi
  else if (scareState == ScareState::COOLDOWN)  c = led.Color(40, 10, 0);  // cooldown
  else if (nightHold())                         c = led.Color(10, 0, 35);  // night
  else                                          c = led.Color(0, 25, 0);   // armed
  static uint32_t last = 0xFFFFFFFF;
  if (c != last) { led.setPixelColor(0, c); led.show(); last = c; }
}

// -------------------------------------------------------- codec + I2S ------
static bool audioInit() {
  // Keep the onboard speaker amp in shutdown — we only listen.
  pinMode(PIN_AMP_SHUTDOWN, OUTPUT);
  digitalWrite(PIN_AMP_SHUTDOWN, HIGH);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);

  // Start I2S first: the ES8311 needs MCLK running before register init.
  i2s.setPins(PIN_I2S_BCK, PIN_I2S_WS, PIN_I2S_DOUT, PIN_I2S_DIN, PIN_I2S_MCK);
  if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE, I2S_DATA_BIT_WIDTH_16BIT,
                 I2S_SLOT_MODE_STEREO)) {
    Serial.println("[audio] I2S begin failed");
    return false;
  }
  delay(50);  // let MCLK settle

  es8311_handle_t codec = es8311_create(I2C_NUM_0, ES8311_ADDRESS_0);
  if (!codec) { Serial.println("[audio] ES8311 not found on I2C"); return false; }

  const es8311_clock_config_t clk = {
      .mclk_inverted = false,
      .sclk_inverted = false,
      .mclk_from_mclk_pin = true,
      .mclk_frequency = SAMPLE_RATE * 256,  // 4.096 MHz
      .sample_frequency = SAMPLE_RATE,
  };
  if (es8311_init(codec, &clk, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16) != ESP_OK) {
    Serial.println("[audio] ES8311 init failed");
    return false;
  }
  es8311_sample_frequency_config(codec, SAMPLE_RATE * 256, SAMPLE_RATE);
  es8311_microphone_config(codec, false);               // analog MEMS mic
  es8311_microphone_gain_set(codec, ES8311_MIC_GAIN_36DB);
  es8311_voice_volume_set(codec, 0, nullptr);           // DAC silent
  es8311_voice_mute(codec, true);
  return true;
}

// Read one frame; returns mean absolute amplitude (post high-pass).
static float readFrameEnergy() {
  static int16_t raw[FRAME_SAMPLES * 2];  // stereo slots
  static float hpPrevIn = 0, hpPrevOut = 0;

  size_t got = i2s.readBytes((char *)raw, sizeof(raw));
  int frames = got / (2 * sizeof(int16_t));
  if (frames == 0) return 0;

  // Band-pass ~1-4 kHz: a distant knock loses its bassy thump but keeps a
  // click in this band, while rumble/HVAC/voice energy mostly sits outside
  // it — better SNR for faint strikes than broadband energy.
  const float R = 0.72f;   // one-pole high-pass, ~1 kHz corner at 16 kHz
  const float A = 0.79f;   // one-pole low-pass, ~4 kHz corner
  static float lpOut = 0;
  float acc = 0;
  for (int i = 0; i < frames; i++) {
    float x = (float)raw[i * 2];  // left slot = codec ADC
    float y = R * (hpPrevOut + x - hpPrevIn);
    hpPrevIn = x;
    hpPrevOut = y;
    lpOut += A * (y - lpOut);
    acc += fabsf(lpOut);
  }
  return acc / frames;
}

// ------------------------------------------------------------ detection ----
static void pushOnset(uint32_t t) {
  onsetTimes[onsetHead] = t;
  onsetHead = (onsetHead + 1) % MAX_ONSETS;
  if (onsetCount < MAX_ONSETS) onsetCount++;
}

static int recentOnsets(uint32_t now) {
  int k = 0;
  for (int i = 0; i < onsetCount; i++) {
    int idx = (onsetHead - onsetCount + i + MAX_ONSETS) % MAX_ONSETS;
    if (now - onsetTimes[idx] <= DETECT_WINDOW_MS) k++;
  }
  return k;
}

// Do onsets inside the rolling window look like drumming?
static bool isDrumming(uint32_t now) {
  uint32_t t[MAX_ONSETS];
  int k = 0;
  for (int i = 0; i < onsetCount; i++) {
    int idx = (onsetHead - onsetCount + i + MAX_ONSETS) % MAX_ONSETS;
    if (now - onsetTimes[idx] <= DETECT_WINDOW_MS) t[k++] = onsetTimes[idx];
  }
  if (k < MIN_STRIKES) return false;

  // Inter-onset intervals must sit in the drumming cadence band...
  int m = k - 1;
  float ioi[MAX_ONSETS];
  float mean = 0;
  for (int i = 0; i < m; i++) {
    ioi[i] = (float)(t[i + 1] - t[i]);
    if (ioi[i] < MIN_IOI_MS || ioi[i] > MAX_IOI_MS) return false;
    mean += ioi[i];
  }
  mean /= m;

  // ...and be regular (low coefficient of variation), which separates
  // drumming from random household bangs and footsteps.
  float var = 0;
  for (int i = 0; i < m; i++) var += (ioi[i] - mean) * (ioi[i] - mean);
  float cv = sqrtf(var / m) / mean;
  if (cv > IOI_REGULARITY) return false;

  Serial.printf("[detect] %d strikes, mean IOI %.0f ms, cv %.2f\n", k, mean, cv);
  return true;
}

// Slow work-tapping (Acorn Woodpecker hole drilling): 8+ shape-gated taps
// in 5 s, spaced 150-700 ms, loosely regular. Far slower than drumming.
static bool isTapping(uint32_t now) {
  uint32_t t[MAX_ONSETS];
  int k = 0;
  for (int i = 0; i < onsetCount; i++) {
    int idx = (onsetHead - onsetCount + i + MAX_ONSETS) % MAX_ONSETS;
    if (now - onsetTimes[idx] <= TAP_WINDOW_MS) t[k++] = onsetTimes[idx];
  }
  if (k < TAP_MIN_COUNT) return false;

  int m = k - 1;
  float mean = 0;
  float ioi[MAX_ONSETS];
  for (int i = 0; i < m; i++) {
    ioi[i] = (float)(t[i + 1] - t[i]);
    if (ioi[i] < TAP_MIN_IOI_MS || ioi[i] > TAP_MAX_IOI_MS) return false;
    mean += ioi[i];
  }
  mean /= m;
  float var = 0;
  for (int i = 0; i < m; i++) var += (ioi[i] - mean) * (ioi[i] - mean);
  float cv = sqrtf(var / m) / mean;
  if (cv > TAP_MAX_CV) return false;

  Serial.printf("[detect] tapping: %d taps, mean gap %.0f ms, cv %.2f\n", k,
                mean, cv);
  return true;
}

// ------------------------------------------------------- Home Assistant ----
static bool haSwitch(bool on) {
  if (netMode() != NetMode::ONLINE) {
    uiLog("HA %s failed: no WiFi", on ? "ON" : "OFF");
    return false;
  }
  if (config.haToken.isEmpty()) {
    uiLog("HA not configured (web page)");
    return false;
  }
  HTTPClient http;
  String url = config.haUrl + "/api/services/switch/" + (on ? "turn_on" : "turn_off");
  http.begin(url);
  http.addHeader("Authorization", "Bearer " + config.haToken);
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000);
  int code = http.POST("{\"entity_id\":\"" + config.haEntity + "\"}");
  http.end();
  bool ok = code >= 200 && code < 300;
  if (!ok) uiLog("HA %s failed: HTTP %d", on ? "ON" : "OFF", code);
  return ok;
}

// ---------------------------------------------------- detector interface ----
const char *detectorStateName() {
  switch (scareState) {
    case ScareState::SCARING: return "SCARING";
    case ScareState::COOLDOWN: return "COOLDOWN";
    default:
      if (calUntil != 0) return "CALIB";
      if (netMode() == NetMode::PORTAL) return "SETUP";
      return nightHold() ? "NIGHT" : "ARMED";
  }
}
uint32_t detectorDetections() { return detections; }
float detectorNoiseFloor() { return noiseFloor; }
bool detectorScaring() { return scareState == ScareState::SCARING; }
bool detectorDaylight() { return sunAbove; }

void detectorManual(bool on) {
  uiWake();
  if (on) {
    uiLog("manual TEST -> switch ON %ds", config.onTimeS);
    if (haSwitch(true)) {
      scareState = ScareState::SCARING;
      stateSince = millis();
    }
  } else {
    haSwitch(false);
    uiLog("manual STOP");
    scareState = ScareState::IDLE;
    onsetCount = 0;
  }
}

// ------------------------------------------------------------ UI bridge ----
static void setOnTime(int s) {
  s = constrain(s, SCARE_ON_MIN_S, SCARE_ON_MAX_S);
  if (s == config.onTimeS) return;
  config.onTimeS = s;
  configSave();
}

static UiStatus buildStatus(uint32_t now) {
  UiStatus st;
  st.state = detectorStateName();
  if (scareState == ScareState::SCARING) st.stateColor = UI_RED;
  else if (scareState == ScareState::COOLDOWN) st.stateColor = UI_ORANGE;
  else if (calUntil != 0) st.stateColor = UI_YELLOW;
  else if (netMode() == NetMode::PORTAL) st.stateColor = UI_CYAN;
  else if (nightHold()) st.stateColor = UI_NIGHT;
  else st.stateColor = UI_GREEN;
  st.wifiUp = netMode() == NetMode::ONLINE;
  st.detections = detections;
  st.onTimeS = config.onTimeS;
  st.scaring = scareState == ScareState::SCARING;
  st.strikesInWindow = recentOnsets(now);
  st.noiseFloor = noiseFloor;
  st.trigger = config.minEnergy;
  switch (netMode()) {
    case NetMode::ONLINE:
    case NetMode::PORTAL: st.ip = netIp(); break;
    case NetMode::CONNECTING: st.ip = "joining..."; break;
    default: st.ip = "no wifi"; break;
  }
  return st;
}

// Log network transitions to the screen; mDNS when we come online.
static void netWatch() {
  static NetMode last = NetMode::OFFLINE;
  NetMode m = netMode();
  if (m == last) return;
  if (m == NetMode::PORTAL) {
    uiLog("setup: join WiFi '%s'", netApName());
    uiLog("then open http://%s/", netIp().c_str());
  } else if (m == NetMode::ONLINE) {
    uiLog("online %s", netIp().c_str());
    MDNS.end();
    if (MDNS.begin("woodpecker")) uiLog("http://woodpecker.local/");
  }
  last = m;
}

// Hold BOOT 3 s -> provisioning hotspot.
static void bootButtonWatch(uint32_t now) {
  static uint32_t downSince = 0;
  if (digitalRead(PIN_KEY_BOOT) == LOW) {
    if (downSince == 0) downSince = now;
    else if (now - downSince > 3000 && netMode() != NetMode::PORTAL) {
      netStartPortal();
      downSince = 0;
    }
  } else {
    downSince = 0;
  }
}

// ---------------------------------------------------------------- setup ----
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== Woodpecker detector (FNK0104 CYD-S3) ===");

  led.begin();
  led.setPixelColor(0, led.Color(0, 0, 40));
  led.show();

  pinMode(PIN_KEY_BOOT, INPUT_PULLUP);

  configLoad();
  uiInit();
  netBegin();
  webuiBegin();
  netWatch();

  if (!audioInit()) {
    // Codec trouble: purple LED, keep retrying forever.
    uiLog("ES8311 init FAILED, retrying");
    while (true) {
      led.setPixelColor(0, led.Color(60, 0, 60));
      led.show();
      delay(2000);
      if (audioInit()) break;
      netLoop();
      webuiLoop();
    }
  }
  uiLog("mic ready (ES8311)");

  // Let the adaptive floor settle on ambient noise before arming.
  uint32_t t0 = millis();
  double acc = 0;
  int cnt = 0;
  while (millis() - t0 < 3000) { acc += readFrameEnergy(); cnt++; }
  noiseFloor = max(1.0, acc / max(1, cnt));
  uiLog("armed, floor %d, on-time %ds", (int)noiseFloor, config.onTimeS);
}

// ----------------------------------------------------------------- loop ----
void loop() {
  netLoop();
  webuiLoop();
  netWatch();

  float e = readFrameEnergy();
  uint32_t now = millis();
  sunPoll(now);

  bootButtonWatch(now);

  // Adaptive noise floor: follow quiet frames slowly, never learn impulses.
  if (e < noiseFloor * 3.0f) {
    noiseFloor += NOISE_FLOOR_ALPHA * (e - noiseFloor);
    noiseFloor = max(noiseFloor, 1.0f);
  }

  // Impulse onset?
  bool onset = false;
  // Impulse detection by event shape, not loudness alone: a woodpecker
  // strike is a sharp transient — above threshold, then quiet again within
  // IMPULSE_MAX_MS. Sustained sounds (coughs, speech, barking) stay loud far
  // longer; they are rejected AND clear the strike window, since a bird
  // doesn't drum inside a wall of noise.
  float threshold = max(noiseFloor * ONSET_FACTOR, (float)config.minEnergy);
  bool calibrating = calTick(now, e);
  static bool inEvent = false;
  static uint32_t eventStartMs = 0;
  if (!calibrating) {
    float release = max(threshold * RELEASE_RATIO, noiseFloor * 3.0f);
    if (!inEvent) {
      if (e > threshold) { inEvent = true; eventStartMs = now; }
    } else if (e < release) {
      inEvent = false;
      uint32_t dur = now - eventStartMs;
      if (dur <= IMPULSE_MAX_MS) {
        if (eventStartMs - lastOnsetMs >= ONSET_MIN_GAP_MS) {
          lastOnsetMs = eventStartMs;
          pushOnset(eventStartMs);
          onset = true;
          ledFlashUntil = now + 60;
          Serial.printf("[mic] strike %lums e=%.0f floor=%.0f\n",
                        (unsigned long)dur, e, noiseFloor);
        }
      } else {
        if (onsetCount > 0) Serial.printf("[mic] %lums blob - window reset\n",
                                          (unsigned long)dur);
        onsetCount = 0;  // cough/speech: invalidate collected strikes
      }
    } else if (now - eventStartMs > 500) {
      inEvent = false;  // continuous noise; stop tracking, drop the window
      onsetCount = 0;
    }
  } else {
    inEvent = false;
  }

  envPush(e);
  uiFrame(e, threshold, onset);

  if (calibrating) {   // no detection/trigger while measuring the demo
    showStatus();
    uiTick(buildStatus(now));
    return;
  }

  switch (scareState) {
    case ScareState::IDLE: {
      bool drum = isDrumming(now);
      bool faint = !drum && faintTick(now);
      bool tap = !drum && !faint && config.tapDetect && isTapping(now);
      if (drum || faint || tap) {
        uiWake();
        if (nightHold()) {
          static uint32_t lastNightLog = 0;
          if (now - lastNightLog > 60000) {
            uiLog("drumming heard - night, holding");
            lastNightLog = now;
          }
          onsetCount = 0;
          break;
        }
        detections++;
        if (drum)
          uiLog("DETECT #%lu -> switch ON %ds", (unsigned long)detections,
                config.onTimeS);
        else if (faint)
          uiLog("FAINT #%lu corr %d%% %.0f/s -> ON", (unsigned long)detections,
                lastCorrPct, faintHz);
        else
          uiLog("TAPPING #%lu (drilling) -> ON %ds", (unsigned long)detections,
                config.onTimeS);
        if (haSwitch(true)) {
          scareState = ScareState::SCARING;
        } else {
          uiLog("will retry on next burst");
        }
        stateSince = now;
        onsetCount = 0;
      }
      break;
    }

    case ScareState::SCARING:
      // Re-detection while scaring extends the on-time.
      if (isDrumming(now)) {
        uiLog("still drumming, extending");
        stateSince = now;
        onsetCount = 0;
      }
      if (now - stateSince >= (uint32_t)config.onTimeS * 1000) {
        haSwitch(false);
        uiLog("switch OFF, cooldown %ds", COOLDOWN_SECONDS);
        scareState = ScareState::COOLDOWN;
        stateSince = now;
      }
      break;

    case ScareState::COOLDOWN:
      if (now - stateSince >= (uint32_t)COOLDOWN_SECONDS * 1000) {
        scareState = ScareState::IDLE;
        onsetCount = 0;
        faintStreak = 0;
        uiLog("re-armed");
      }
      break;
  }

  // Touch controls
  switch (uiTick(buildStatus(now))) {
    case UiAction::DEC_TIME: setOnTime(config.onTimeS - SCARE_ON_STEP_S); break;
    case UiAction::INC_TIME: setOnTime(config.onTimeS + SCARE_ON_STEP_S); break;
    case UiAction::TEST:
      detectorManual(scareState != ScareState::SCARING);
      break;
    default: break;
  }

  showStatus();
}
