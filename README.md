# Woodpecker Detector — CYD-S3 + Home Assistant

Detects woodpeckers drumming on the wall by sound, using the **onboard MEMS
microphone** of a Freenove FNK0104 ESP32-S3 Display ("CYD-S3") — no extra
hardware. On detection it turns on a Home Assistant switch connected to a
noise machine to scare the bird off, then turns it off again.

```
onboard mic -> ES8311 codec -> I2S @16 kHz -> 8 ms frames -> high-pass
  -> adaptive noise floor -> impulse onsets -> drumming cadence check
  -> HA REST API: switch.turn_on (noise machine) ... switch.turn_off
```

## How detection works

Woodpecker drumming is a burst of sharp, broadband knocks at a very regular
8–25 strikes/second for 0.5–1.5 s. The firmware:

1. Measures per-8 ms frame energy after a ~500 Hz high-pass (rejects wind,
   HVAC, traffic rumble).
2. Tracks an adaptive noise floor and flags frames >6x above it as impulses
   (30 ms debounce).
3. Declares *woodpecker* only when ≥5 impulses land within 1.5 s with
   inter-strike gaps of 30–150 ms **and** regular spacing (coefficient of
   variation ≤0.45). A door slam is one impulse; footsteps and speech are
   too slow or too irregular — only drumming-like cadences pass.
4. **Faint drumming** (strikes too weak to cross the trigger) is caught by a
   second path: the 2 s band-energy envelope is turned into an onset
   function (positive energy jumps only — immune to smooth sounds like
   coughs and fans) and autocorrelated over the 8–25 strikes/s cadence
   band. Rhythm sums ~15 strikes of signal the way the ear does; two
   consecutive confirmations fire the switch, logged as `FAINT #n corr 62%
   16/s`. Sensitivity (minimum correlation %, default 55, 0 = off) is on
   the web page, which also shows the live rhythm %. Detection energy is
   band-limited to ~1–4 kHz where a distant knock's click lives; mic gain
   runs at 36 dB.
5. **Slow work-tapping** (Acorn Woodpeckers drilling acorn-storage holes):
   8+ shape-gated taps within 5 s at 150–700 ms spacing, loose regularity.
   Web-togglable, since the pattern also matches human hammering — turn it
   off during DIY.

Validated on the bench against **real recordings** (Wikimedia Commons)
played through speakers: Great Spotted, Black and Downy Woodpecker drumming
all detected at correct cadence (the short ~0.6 s rolls of real birds drove
the 1.5 s correlation window and strong-single rule); synthesized drilling
taps detected; real speech, synthesized coughs and Acorn-Woodpecker-style
calls all ignored.

On detection: `switch.turn_on` → noise machine runs for the configured
on-time (extended if drumming continues) → `switch.turn_off` → 30 s cooldown
→ re-armed. Detection tunables are in
[firmware/src/config.h](firmware/src/config.h).

**Daylight only (default on):** the device polls Home Assistant's `sun.sun`
entity every 5 minutes — HA computes sunrise/sunset from the home's
configured location, so nothing to set up and it tracks the seasons. Between
sunset and sunrise the screen shows **NIGHT** (grey) and drumming is logged
but never triggers the switch; woodpeckers don't drum in the dark anyway.
The manual TEST buttons still work at night (deliberate override). Toggle
the behaviour on the web settings page. Fail-open: if HA is unreachable the
detector behaves as if it were daytime.

## Touch screen

The display shows live what the detector hears and does:

- **Status bar** — ARMED / SCARING / COOLDOWN, detection count, WiFi dot.
- **Rolling energy graph** (~2.5 s) — green bars are sound level, bars turn
  **red** when a frame counts as an impulse, the grey line is the current
  trigger threshold. You can literally watch knocks cross the line.
- **Live numbers** — strikes in the current cadence window and the adaptive
  noise floor.
- **Event log** — the last 3 actions with uptime stamps: detections, switch
  ON/OFF (with HTTP errors if HA calls fail), re-arming, manual tests.
- **Controls** — `-` / `+` set the switch **on-time** (15 s steps, 15 s–10 min,
  hold to repeat; saved to flash, survives reboots). **TEST** fires the noise
  machine manually; while scaring it becomes **STOP** and turns it off
  immediately.

## Status LED (WS2812B on the back)

| Colour | Meaning |
|---|---|
| Green | Armed, listening |
| Blue flash | Impulse heard (useful when tuning) |
| Red | Woodpecker detected — noise machine on |
| Dim orange | Cooldown |
| Cyan | Setup hotspot active (provisioning) |
| Yellow | WiFi not connected |
| Purple | ES8311 codec init failed (retrying) |

## Setup

Nothing is compiled in — all settings are provisioned on the device and
stored in NVS flash (pattern borrowed from `cyds3_stereo`).

1. Flash (device on USB-C):
   ```bash
   cd firmware
   pio run --target upload
   pio device monitor        # optional: watch detection logs
   ```
2. On first boot the screen shows **SETUP** and the device opens a WiFi
   hotspot **`Woodpecker-XXXX`**. Join it from a phone or laptop — the
   settings page pops up (captive portal; otherwise open `http://192.168.4.1`).
3. Enter your WiFi (the *scan* button lists nearby networks) and your Home
   Assistant details: base URL, a long-lived access token
   (HA → Profile → Security → Long-lived access tokens), and the
   noise-machine switch entity id. Save — the device reboots onto your WiFi.

After that the same page lives at **http://woodpecker.local/** (or the IP
shown in the on-screen log): live status, all settings including the on-time,
and *Test switch ON / OFF* buttons for checking the HA path. To reconfigure
WiFi later, hold the **BOOT** button for 3 s — the device returns to the
setup hotspot (also shown on screen).

## Troubleshooting the HA leg

HA's API returns **200 OK even for an entity id that doesn't exist or is
unavailable** — a silent no-op. The device has read-only diagnostic endpoints
(they use its stored token) for exactly this:

- `GET /api/hastate` — HA's live state of the configured entity. If it says
  `unavailable`, the plug is offline or the entity is a stale registration.
- `GET /api/haswitches` — every `switch.*` entity id HA knows.
- `GET /api/hafind?q=text` — entity ids containing *text*, with live states.
  Handy after a Tuya re-pair, which leaves the old device behind as an
  unavailable ghost while the real plug comes back under a new id.

Remember the entity id is the machine id (`switch.smart_plug_socket`), not
the friendly name shown in the HA UI. Refresh the settings page before
saving — a stale browser form re-submits old values.

## Tuning tips

- Watch the serial log: every impulse prints its energy vs. the noise floor.
  Knock on the wall in a drumming rhythm (~6 fast knocks) to test end-to-end.
- Too sensitive → raise `ONSET_FACTOR` or `MIN_STRIKES`.
- Missing real drumming → lower `ONSET_FACTOR` (e.g. 4.0) or raise
  `IOI_REGULARITY` (e.g. 0.6); real birds are fast — check impulses are being
  heard at all (blue flashes) before touching the cadence gates.
- Mic gain: `ES8311_MIC_GAIN_30DB` in `main.cpp` (`audioInit()`), range 0–42 dB.

## Backup / restore of the original firmware

The device previously ran the NoPorts CYD firmware. A full 16 MB flash dump
(including its settings/NVS) is kept **locally only** in `backup/` — the
folder is gitignored because the dump contains WiFi credentials and keys.
Restore with:

```bash
esptool --port /dev/cu.usbmodem2101 --baud 921600 write-flash 0 backup/cyd-s3-full-flash-20261213.bin
```

## Hardware notes

Freenove FNK0104B (ESP32-S3R8, 16 MB flash, 8 MB PSRAM, 2.8" 240x320 ILI9341,
FT6336U capacitive touch). The onboard mic feeds the ES8311 codec; I2S:
MCLK=4, BCK=5, WS=7, DIN=6 (codec→ESP), DOUT=8. Codec I2C on SDA=16/SCL=15
(shared with touch). The speaker amp (GPIO 1, active-high shutdown) is held
off — the board only listens. Pin map, display config, ES8311 driver and
FT6336U driver are reused from the proven `cyds3_stereo` project.
