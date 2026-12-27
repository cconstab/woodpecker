#pragma once

// ---------------------------------------------------------------------------
// Freenove FNK0104 ESP32-S3 Display — onboard audio (no external wiring).
// MEMS mic -> ES8311 codec ADC -> I2S to the ESP32-S3.
// Pin map taken from cyds3_stereo/firmware/src/pins.h (proven on this board).
// ---------------------------------------------------------------------------
#define PIN_I2C_SDA        16   // ES8311 + FT6336 touch share this bus
#define PIN_I2C_SCL        15
#define PIN_I2S_MCK        4    // MCLK to codec (must run before codec init)
#define PIN_I2S_BCK        5
#define PIN_I2S_DIN        6    // codec ADC -> ESP (mic data)
#define PIN_I2S_WS         7
#define PIN_I2S_DOUT       8    // ESP -> codec DAC (unused, kept muted)
#define PIN_AMP_SHUTDOWN   1    // SC8002B amp: HIGH = off (keep speaker silent)
#define PIN_RGB_LED        42   // WS2812B status LED
#define PIN_TOUCH_RST      18   // FT6336U capacitive touch (I2C bus above)
#define PIN_TOUCH_INT      17
#define PIN_LCD_BL         45   // display backlight (driven HIGH)
#define PIN_KEY_BOOT       0    // BOOT button: hold 3 s -> setup hotspot

#define SAMPLE_RATE        16000  // Hz; ES8311 clocked at 256x = 4.096 MHz MCLK

// ---------------------------------------------------------------------------
// Detection tuning
// Woodpecker drumming: bursts of sharp impulses, typically 8-25 strikes/sec,
// lasting 0.5-1.5 s. We look for a run of impulses with inter-onset intervals
// in [MIN_IOI, MAX_IOI] ms and reasonably regular spacing.
// ---------------------------------------------------------------------------
#define FRAME_MS               8      // analysis frame length
#define ONSET_FACTOR           6.0f   // frame energy must exceed noise floor * this
#define ONSET_MIN_ENERGY       200    // default absolute trigger level: in a quiet
                                      // room the adaptive floor drops so low that
                                      // speech would count as impulses. Runtime
                                      // value lives in NVS; set it with the web
                                      // page's Calibrate button (peak/3 of a demo).
#define ONSET_MIN_GAP_MS       30     // debounce: min gap between counted impulses
#define IMPULSE_MAX_MS         60     // a strike must fall quiet within this long;
                                      // longer events (coughs ~100-300ms, speech,
                                      // barking) are rejected and reset the window
#define RELEASE_RATIO          0.5f   // event ends when energy drops below
                                      // threshold * this (and 3x noise floor)

// ---------------------------------------------------------------------------
// Faint-drumming detector: autocorrelation of the band energy envelope.
// Individual strikes too weak for the trigger still leave a periodic ripple;
// correlation over ~2 s adds up ~15 strikes of signal, like the human ear
// locking onto the rhythm. Sensitivity (min correlation) is set in the web UI.
// ---------------------------------------------------------------------------
#define FAINT_WIN_FRAMES       192    // envelope window: 192 x 8 ms = 1.54 s —
                                      // real rolls are short (~0.6 s for Great
                                      // Spotted); a long window dilutes them
#define FAINT_LAG_MIN          5      // 40 ms  -> 25 strikes/s max
#define FAINT_LAG_MAX          16     // 128 ms ->  8 strikes/s min
#define FAINT_RUN_MS           250    // how often the correlator runs
// ---------------------------------------------------------------------------
// Slow work-tapping (Acorn Woodpecker drilling storage holes): sustained
// taps at 1.5-6/s, far slower than drumming. Same impulse-shape gate as
// strikes, so vocal calls and speech cannot qualify. Web-togglable: the
// pattern is close to human hammering.
// ---------------------------------------------------------------------------
#define TAP_MIN_IOI_MS         150    // just above the drumming band
#define TAP_MAX_IOI_MS         700
#define TAP_MIN_COUNT          8      // taps needed within the window
#define TAP_WINDOW_MS          5000
#define TAP_MAX_CV             0.8f   // drilling is irregular; allow much more
                                      // spacing variance than drumming

#define FAINT_STREAK           2      // consecutive hits required to detect...
#define FAINT_STRONG_MARGIN    10     // ...unless one window scores this far
                                      // above the threshold: a real roll is
                                      // over before a second window confirms
#define MIN_IOI_MS             30     // fastest drumming ~33 strikes/s
#define MAX_IOI_MS             150    // slowest tapping we accept
#define MIN_STRIKES            5      // impulses needed within the window
#define DETECT_WINDOW_MS       1500   // rolling window for counting strikes
#define IOI_REGULARITY         0.45f  // max coefficient of variation of intervals
#define NOISE_FLOOR_ALPHA      0.002f // EMA rate for adaptive noise floor (slow)

// ---------------------------------------------------------------------------
// Response behaviour
// Switch on-time is adjusted at runtime via the touch screen (- / + buttons)
// and persisted in NVS; these set the default and the allowed range.
// ---------------------------------------------------------------------------
#define SCARE_ON_DEFAULT_S     60     // noise machine on-time: default
#define SCARE_ON_MIN_S         15     //   minimum
#define SCARE_ON_MAX_S         600    //   maximum
#define SCARE_ON_STEP_S        15     //   per button press
#define COOLDOWN_SECONDS       30     // ignore new triggers for this long after off

// WiFi and Home Assistant settings are NOT compiled in: they are provisioned
// via the captive-portal hotspot / web page and stored in NVS (app_config.h).
