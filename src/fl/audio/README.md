# FastLED Audio

All audio types live in the `fl::audio` namespace: `fl::audio::Processor`,
`fl::audio::Config`, `fl::audio::IInput`, `fl::audio::Sample`,
`fl::audio::Context`, `fl::audio::Detector`, and the built-in detectors and their
result structs in `fl::audio::detector`.

## Quick Start Examples

### Easiest: `FastLED.add(fl::audio::Config)` (Recommended)

The simplest way to get audio-reactive LEDs. `FastLED.add()` creates the microphone,
wires up a scheduler task that auto-reads samples, and returns a
`fl::shared_ptr<fl::audio::Processor>` ready for callbacks. No manual `update()` loop needed — audio is pumped automatically
during `FastLED.show()`.

```cpp
#include "FastLED.h"

#define NUM_LEDS 60
#define LED_PIN 2

// I2S pins for INMP441 microphone (adjust for your board)
#define I2S_WS  7
#define I2S_SD  8
#define I2S_CLK 4

CRGB leds[NUM_LEDS];
fl::shared_ptr<fl::audio::Processor> audio;  // kept so loop() can poll it

void setup() {
    FastLED.addLeds<WS2812B, LED_PIN, GRB>(leds, NUM_LEDS);
    FastLED.setBrightness(128);

    // One line: create mic + auto-pump task
    auto config = fl::audio::Config::CreateInmp441(
        I2S_WS, I2S_SD, I2S_CLK, fl::audio::AudioChannel::Right);
    audio = FastLED.add(config);
    if (!audio) return;      // mic could not be created
    audio->setGain(2.0f);    // Optional digital gain

    // Flash white on every beat
    audio->onBeat([] {
        fill_solid(leds, NUM_LEDS, CRGB::White);
    });

    // Dim to black on silence
    audio->onSilenceStart([] {
        fill_solid(leds, NUM_LEDS, CRGB::Black);
    });

    // Use FastLED.remove(audio) if you ever need to tear it down.
}

void loop() {
    fadeToBlackBy(leds, NUM_LEDS, 20);
    if (audio) {
        // Map bass level to hue and brightness on the first quarter of the
        // strip, so it stays dark without audio. getBassLevel() is normalized
        // to 0.0 - 1.0; the onBass() callback passes raw band energy instead.
        float bass = audio->getBassLevel();
        fill_solid(leds, NUM_LEDS / 4, CHSV(bass * 160, 255, bass * 255));
    }
    FastLED.show();  // Audio is auto-pumped here
}
```

**How it works:** `FastLED.add(config)` internally calls `fl::audio::IInput::create()`, starts
the mic, stores the `Processor` (there is one slot: a second `add()` replaces the
first, with a warning), and creates a
`fl::task::every_ms(1)` that drains all buffered samples and feeds them to the
`Processor`. The task runs during `FastLED.show()` via
end-frame → `async_run()` → `Scheduler::update()`. Use `FastLED.remove(audio)` to
tear down the processor, or let it live for the lifetime of the program.

**Platform behavior:**
- **ESP32 / Teensy** (`FASTLED_HAS_AUDIO_INPUT == 1`): Real I2S mic is created and pumped.
- **Host / WASM / AVR** (`FASTLED_HAS_AUDIO_INPUT == 0`): Returns a valid but inert
  `Processor` from `FastLED.add(config)` — it receives no samples, so callbacks never
  fire. Code compiles everywhere without `#ifdef`.

**Test injection:** On any platform, pass a custom `fl::audio::IInput` directly:
```cpp
auto fakeInput = fl::make_shared<MyTestAudioSource>();
auto audio = FastLED.add(fakeInput);  // works on host/stub too
```

### High-Level: Beat-Reactive LEDs (Manual Update)

If you need more control over when samples are read (e.g., reading from a buffer
at a specific rate), you can create the `fl::audio::Processor` yourself and call
`update()` manually.

```cpp
#include "FastLED.h"
#include "fl/audio/input.h"
#include "fl/audio/audio_processor.h"

using namespace fl;

#define NUM_LEDS 60
#define DATA_PIN 5

CRGB leds[NUM_LEDS];
audio::Processor processor;
shared_ptr<audio::IInput> mic;
bool gBeat = false;

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);

    // Create microphone input (ESP32 + INMP441)
    auto config = audio::Config::CreateInmp441(
        15,  // WS pin
        32,  // SD pin
        14,  // SCK pin
        audio::AudioChannel::Left
    );
    string errorMsg;
    mic = audio::IInput::create(config, &errorMsg);
    if (!mic) {
        // Handle error - check errorMsg
        return;
    }
    mic->start();

    // Register event callbacks
    processor.onBeat([]() {
        gBeat = true;
    });
}

void loop() {
    audio::Sample sample = mic->read();
    if (sample.isValid()) {
        processor.update(sample);  // Manual update

        // These getters are normalized to 0.0 - 1.0. The onBass(), onMid() and
        // onTreble() callbacks pass raw band energy instead.
        const int third = NUM_LEDS / 3;
        fill_solid(leds, third, CHSV(0, 255, processor.getBassLevel() * 255));
        fill_solid(leds + third, third, CHSV(96, 255, processor.getMidLevel() * 255));
        fill_solid(leds + 2 * third, third, CHSV(160, 255, processor.getTrebleLevel() * 255));
    }

    if (gBeat) {
        gBeat = false;
        // Flash white on beat
        fill_solid(leds, NUM_LEDS, CRGB::White);
    }

    fadeToBlackBy(leds, NUM_LEDS, 20);
    FastLED.show();
}
```

### High-Level: Percussion-Reactive LEDs

Use `onKick()`, `onSnare()`, and `onHiHat()` callbacks to trigger different colors for each drum hit.

```cpp
#include "FastLED.h"
#include "fl/audio/input.h"
#include "fl/audio/audio_processor.h"

using namespace fl;

#define NUM_LEDS 60
#define DATA_PIN 5

CRGB leds[NUM_LEDS];
audio::Processor processor;
shared_ptr<audio::IInput> mic;
CRGB gFlashColor = CRGB::Black;

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);

    auto config = audio::Config::CreateInmp441(15, 32, 14, audio::AudioChannel::Left);
    string errorMsg;
    mic = audio::IInput::create(config, &errorMsg);
    if (!mic) return;
    mic->start();

    // Each drum hit triggers a different color
    processor.onKick([]() {
        gFlashColor = CRGB::Red;
    });

    processor.onSnare([]() {
        gFlashColor = CRGB::Yellow;
    });

    processor.onHiHat([]() {
        gFlashColor = CRGB::Cyan;
    });

    processor.onTom([]() {
        gFlashColor = CRGB::Purple;
    });
}

void loop() {
    audio::Sample sample = mic->read();
    if (sample.isValid()) {
        processor.update(sample);
    }

    if (gFlashColor != CRGB(CRGB::Black)) {
        fill_solid(leds, NUM_LEDS, gFlashColor);
        gFlashColor = CRGB::Black;
    }

    fadeToBlackBy(leds, NUM_LEDS, 30);
    FastLED.show();
}
```

### High-Level: Polling API (No Callbacks)

If you prefer polling over callbacks, `fl::audio::Processor` also provides getter methods. Levels are `float` values from 0.0 to 1.0; multiply by 255 for LED values.

```cpp
#include "FastLED.h"
#include "fl/audio/input.h"
#include "fl/audio/audio_processor.h"

using namespace fl;

#define NUM_LEDS 60
#define DATA_PIN 5

CRGB leds[NUM_LEDS];
audio::Processor processor;
shared_ptr<audio::IInput> mic;

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);

    auto config = audio::Config::CreateInmp441(15, 32, 14, audio::AudioChannel::Left);
    string errorMsg;
    mic = audio::IInput::create(config, &errorMsg);
    if (!mic) return;
    mic->start();
}

void loop() {
    audio::Sample sample = mic->read();
    if (sample.isValid()) {
        processor.update(sample);
    }

    // Poll values directly - levels are float 0.0-1.0
    uint8_t bass   = processor.getBassLevel() * 255;
    uint8_t energy = processor.getEnergy() * 255;

    // Map bass to hue, energy to brightness
    fill_solid(leds, NUM_LEDS, CHSV(bass, 255, energy));

    // There is no isBeat() getter: use onBeat() for beat events

    // Percussion polling
    if (processor.isKick()) {
        fill_solid(leds, NUM_LEDS / 3, CRGB::Red);
    }
    if (processor.isSnare()) {
        fill_solid(leds + NUM_LEDS / 3, NUM_LEDS / 3, CRGB::Yellow);
    }

    // Tempo-aware effects
    float bpm = processor.getBPM();
    // Use bpm to sync animation speed

    FastLED.show();
}
```

### WLED-Style Equalizer (16-Bin Spectrum)

A dead-simple WLED-compatible equalizer: 16 frequency bins normalized to 0.0-1.0, plus bass/mid/treble/volume/zcf convenience getters. All values are pre-normalized — just multiply by 255 if you want bytes.

```cpp
#include "FastLED.h"
#include "fl/audio/detector/equalizer.h"

#define NUM_LEDS 16
CRGB leds[NUM_LEDS];
fl::shared_ptr<fl::audio::Processor> audio;

void setup() {
    FastLED.addLeds<WS2812B, 2, GRB>(leds, NUM_LEDS);

    auto config = fl::audio::Config::CreateInmp441(7, 8, 4, fl::audio::AudioChannel::Right);
    audio = FastLED.add(config);

    // Callback: get everything in one struct
    audio->onEqualizer([](const fl::audio::detector::Equalizer& eq) {
        // eq.bass, eq.mid, eq.treble, eq.volume, eq.zcf — all 0.0-1.0
        // eq.bins — span<const float, 16>, each 0.0-1.0
        for (int i = 0; i < 16; ++i) {
            uint8_t brightness = static_cast<uint8_t>(eq.bins[i] * 255);
            leds[i] = CHSV(i * 16, 255, brightness);
        }
    });
}

void loop() {
    FastLED.show();
}
```

Or use polling — no callbacks needed:

```cpp
void loop() {
    // All return 0.0-1.0
    float bass   = audio->getEqBass();
    float mid    = audio->getEqMid();
    float treble = audio->getEqTreble();
    float volume = audio->getEqVolume();
    float zcf    = audio->getEqZcf();
    float bin5   = audio->getEqBin(5);  // 16 bins (0-15)

    fill_solid(leds, NUM_LEDS, CHSV(bass * 160, 255, volume * 255));
    FastLED.show();
}
```

**Bin layout (WLED-compatible):** 16 logarithmically spaced bins covering 90 Hz to 5120 Hz by default (`EqualizerConfig::minFreq` / `maxFreq`). The ranges below are approximate for those defaults.
| Bins | Range | Getter |
|------|-------|--------|
| 0-3 | ~90-200 Hz (bass) | `getEqBass()` |
| 4-10 | ~260-1330 Hz (mid) | `getEqMid()` |
| 11-15 | ~1740-5120 Hz (treble) | `getEqTreble()` |

### Vibe Detector: MilkDrop-Inspired Self-Normalizing Audio Analysis

The Vibe detector (`fl::audio::detector::Vibe`) provides self-normalizing, FPS-independent bass/mid/treb levels with
asymmetric attack/decay smoothing. The algorithm is a direct port of Ryan Geiss's
`DoCustomSoundAnalysis()` from [MilkDrop](https://www.geisswerks.com/milkdrop/) v2.25c
— the legendary Winamp visualizer. 

Key properties:
- **Self-normalizing**: Levels hover around 1.0 regardless of volume, mic sensitivity, or genre
- **Asymmetric smoothing**: Fast attack (beats hit hard), slow decay (graceful fade)
- **Dual timescale**: Short-term average for beat tracking, long-term average for song-level adaptation
- **FPS-independent**: Identical behavior at 30fps, 60fps, or 144fps
- **Spike detection**: `bass > bass_att` means a beat is happening right now

#### Understanding the Values

Vibe levels are **not** 0.0-1.0 like the Equalizer. They are **ratios** against the
long-term average energy of the current song:

| Value | Meaning |
|-------|---------|
| `1.0` | Average level for this song/environment |
| `> 1.0` | Louder than recent average (spike/beat) |
| `< 1.0` | Quieter than recent average |
| `~0.7` | Quiet passage |
| `~1.3` | Loud passage / beat hit |

The self-normalization means the same preset code works on quiet acoustic songs and
loud electronic music without any gain or threshold calibration.

#### Two Sets of Levels: Immediate vs Smoothed

Each band has two relative levels:

- **`bass` / `mid` / `treb`** — Immediate relative level. Reacts instantly to audio changes.
- **`bassAtt` / `midAtt` / `trebAtt`** — Smoothed ("attenuated") relative level. Follows the signal with asymmetric attack/decay: fast attack (80% new signal on beats), slow decay (graceful fadeout).

The relationship between these two is the core of MilkDrop's beat detection:
- When `bass > bassAtt`, energy is rising — **a beat is happening**
- When `bass < bassAtt`, energy is falling — fading out between beats

#### Beat Detection Pattern

The canonical MilkDrop idiom for beat-reactive effects:

```cpp
// In your loop:
float bass = audio->getVibeBass();         // immediate relative
float bassAtt = audio->getVibeBassAtt();   // smoothed relative

// Beat intensity: positive when a beat is hitting, zero/negative otherwise
float beatIntensity = bass - bassAtt;

// Binary beat: true/false
bool beat = bass > bassAtt;
// Or use the convenience method:
bool spike = audio->isVibeBassSpike();

// Scale an effect proportionally to the music's dynamics:
float zoom = 1.0f + 0.1f * (bass - 1.0f);

// Decay that responds to bass hits:
uint8_t decay = static_cast<uint8_t>(fl::clamp(240.0f + bass * 10.0f, 0.0f, 255.0f));
```

#### Choosing Between Vibe and Other Band APIs

| API | Range | Use when... |
|-----|-------|-------------|
| `getVibeBass()` | ~1.0 (unbounded) | You want self-normalizing, beat-reactive effects that adapt to any song |
| `getBassLevel()` | 0.0-1.0 | You want simple normalized levels for brightness/color mapping |
| `getEqBass()` | 0.0-1.0 | You want WLED-compatible spectrum analysis |
| `getBassRaw()` | 0+ (absolute) | You need raw FFT energy for custom algorithms |

#### Example: Callback API

```cpp
#include "FastLED.h"

#define NUM_LEDS 60
#define LED_PIN 2

// I2S pins for INMP441 microphone
#define I2S_WS  7
#define I2S_SD  8
#define I2S_CLK 4

CRGB leds[NUM_LEDS];
fl::shared_ptr<fl::audio::Processor> audio;

void setup() {
    FastLED.addLeds<WS2812B, LED_PIN, GRB>(leds, NUM_LEDS);
    FastLED.setBrightness(128);

    auto config = fl::audio::Config::CreateInmp441(
        I2S_WS, I2S_SD, I2S_CLK, fl::audio::AudioChannel::Right);
    audio = FastLED.add(config);

    // Flash white on bass spike (rising edge only)
    audio->onVibeBassSpike([] {
        fill_solid(leds, NUM_LEDS, CRGB::White);
    });

    // React to all three bands every frame
    audio->onVibeLevels([](const fl::audio::detector::VibeLevels& v) {
        // v.bass/mid/treb hover around 1.0; >1 means louder than recent average
        uint8_t hue = static_cast<uint8_t>(v.mid * 80);
        uint8_t brightness = static_cast<uint8_t>(constrain(v.vol * 200, 0, 255));
        fill_solid(leds, NUM_LEDS, CHSV(hue, 255, brightness));
    });
}

void loop() {
    fadeToBlackBy(leds, NUM_LEDS, 20);
    FastLED.show();  // Audio is auto-pumped here
}
```

#### Polling API (Complete)

```cpp
// ---- Immediate relative levels (~1.0 = average, unbounded) ----
float bass = audio->getVibeBass();       // Immediate relative bass
float mid  = audio->getVibeMid();        // Immediate relative mid
float treb = audio->getVibeTreb();       // Immediate relative treble
float vol  = audio->getVibeVol();        // Average of bass/mid/treb

// ---- Smoothed relative levels (for beat comparison) ----
float bassAtt = audio->getVibeBassAtt(); // Smoothed relative bass
float midAtt  = audio->getVibeMidAtt();  // Smoothed relative mid
float trebAtt = audio->getVibeTrebAtt(); // Smoothed relative treble
float volAtt  = audio->getVibeVolAtt();  // Average of smoothed bands

// ---- Spike detection (bass > bassAtt = beat) ----
bool bassBeat = audio->isVibeBassSpike();  // true when bass is rising
bool midBeat  = audio->isVibeMidSpike();   // true when mid is rising
bool trebBeat = audio->isVibeTrebSpike();  // true when treb is rising
```

#### VibeLevels Callback Struct

The `onVibeLevels` callback provides everything in one struct per frame:

```cpp
struct VibeLevels {
    // Self-normalizing relative levels (~1.0 = average)
    float bass, mid, treb;     // Immediate relative
    float vol;                 // (bass + mid + treb) / 3

    // Spike detection
    bool bassSpike, midSpike, trebSpike;  // true when energy is rising

    // Absolute values (for advanced use)
    float bassRaw, midRaw, trebRaw;           // Immediate absolute energy
    float bassAvg, midAvg, trebAvg;           // Short-term smoothed absolute
    float bassLongAvg, midLongAvg, trebLongAvg; // Long-term average absolute
};
```

#### Spike Callbacks

Spike callbacks fire on the **rising edge** only (transition from no-spike to spike),
so you get one event per beat rather than continuous firing:

```cpp
audio->onVibeBassSpike([] { /* bass beat! */ });
audio->onVibeMidSpike([] { /* mid-range transient */ });
audio->onVibeTrebSpike([] { /* high-frequency hit (hi-hat, cymbal) */ });
```

### Mid-Level: Custom Detector

Create your own detector by subclassing `fl::audio::Detector`. This gives you direct access to `fl::audio::Context` for FFT data while integrating into the update loop.

```cpp
#include "FastLED.h"
#include "fl/audio/input.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/audio_detector.h"
#include "fl/audio/audio_processor.h"
#include "fl/audio/fft/fft.h"

using namespace fl;

// Custom detector that triggers when a specific frequency band spikes
class SparkleDetector : public audio::Detector {
public:
    bool triggered = false;
    float intensity = 0.0f;

    // Tell the system we need FFT data
    bool needsFFT() const FL_NO_EXCEPT override { return true; }
    const char* getName() const FL_NO_EXCEPT override { return "SparkleDetector"; }

    void update(shared_ptr<audio::Context> context) FL_NO_EXCEPT override {
        // Access cached FFT (computed once, shared across all detectors)
        auto bins = context->getFFT(16);
        span<const float> raw = bins->raw();  // unnormalized magnitudes
        if (raw.size() < 16) return;

        // Share of the spectrum in the high bins (12-15) triggers a sparkle
        float high = 0.0f, total = 0.0f;
        for (int i = 0; i < 16; i++) {
            total += raw[i];
            if (i >= 12) high += raw[i];
        }
        intensity = total > 0.0f ? high / total : 0.0f;
        triggered = (intensity > 0.4f);
    }

    void fireCallbacks() FL_NO_EXCEPT override {
        // Called after all detectors have updated - safe to trigger effects
        // (In this simple example we just set flags read in loop())
    }

    void reset() FL_NO_EXCEPT override {
        triggered = false;
        intensity = 0.0f;
    }
};
```

### Mid-Level: Multi-Detector with audio::Context

Create an `fl::audio::Context` manually to share FFT data across multiple detectors. This demonstrates the two-phase update/fireCallbacks loop.

```cpp
#include "FastLED.h"
#include "fl/audio/input.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/audio_detector.h"
#include "fl/audio/fft/fft.h"

using namespace fl;

#define NUM_LEDS 60
#define DATA_PIN 5

CRGB leds[NUM_LEDS];
shared_ptr<audio::IInput> mic;

// Two simple detectors that share the same audio::Context
class BassMonitor : public audio::Detector {
public:
    float level = 0.0f;
    bool needsFFT() const FL_NO_EXCEPT override { return true; }
    const char* getName() const FL_NO_EXCEPT override { return "BassMonitor"; }

    void update(shared_ptr<audio::Context> context) FL_NO_EXCEPT override {
        auto bins = context->getFFT(16);
        span<const float> raw = bins->raw();
        if (raw.size() < 16) return;
        // Share of the spectrum in the first 4 bins (low frequencies)
        float low = 0.0f, total = 0.0f;
        for (int i = 0; i < 16; i++) {
            total += raw[i];
            if (i < 4) low += raw[i];
        }
        level = total > 0.0f ? low / total : 0.0f;  // 0.0-1.0
    }
};

class TrebleMonitor : public audio::Detector {
public:
    float level = 0.0f;
    bool needsFFT() const FL_NO_EXCEPT override { return true; }
    const char* getName() const FL_NO_EXCEPT override { return "TrebleMonitor"; }

    void update(shared_ptr<audio::Context> context) FL_NO_EXCEPT override {
        auto bins = context->getFFT(16);
        span<const float> raw = bins->raw();
        if (raw.size() < 16) return;
        // Share of the spectrum in the last 4 bins (high frequencies)
        float high = 0.0f, total = 0.0f;
        for (int i = 0; i < 16; i++) {
            total += raw[i];
            if (i >= 12) high += raw[i];
        }
        level = total > 0.0f ? high / total : 0.0f;  // 0.0-1.0
    }
};

BassMonitor bassMonitor;
TrebleMonitor trebleMonitor;

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);

    auto config = audio::Config::CreateInmp441(15, 32, 14, audio::AudioChannel::Left);
    string errorMsg;
    mic = audio::IInput::create(config, &errorMsg);
    if (!mic) return;
    mic->start();
}

void loop() {
    audio::Sample sample = mic->read();
    if (!sample.isValid()) return;

    // Create a shared context - FFT is computed once, shared by both detectors
    auto context = make_shared<audio::Context>(sample);

    // Phase 1: Update all detectors (reads from context, no side effects)
    bassMonitor.update(context);
    trebleMonitor.update(context);

    // Phase 2: Fire callbacks (safe to trigger effects now)
    bassMonitor.fireCallbacks();
    trebleMonitor.fireCallbacks();

    // Use detector results
    uint8_t bassBrightness = bassMonitor.level * 255;
    uint8_t trebleBrightness = trebleMonitor.level * 255;

    for (int i = 0; i < NUM_LEDS / 2; i++) {
        leds[i] = CHSV(0, 255, bassBrightness);  // Red for bass
    }
    for (int i = NUM_LEDS / 2; i < NUM_LEDS; i++) {
        leds[i] = CHSV(160, 255, trebleBrightness);  // Blue for treble
    }

    FastLED.show();
}
```

### Low-Level: Direct FFT Access

For full control, use `fl::audio::Sample` and `fl::audio::fft::FFT` directly. This is useful when you want to build your own visualizer or analysis pipeline.

```cpp
#include "FastLED.h"
#include "fl/audio/input.h"
#include "fl/audio/audio.h"
#include "fl/audio/fft/fft.h"

using namespace fl;

#define NUM_LEDS 16
#define DATA_PIN 5

CRGB leds[NUM_LEDS];
shared_ptr<audio::IInput> mic;
audio::fft::FFT fft;

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);

    auto config = audio::Config::CreateInmp441(15, 32, 14, audio::AudioChannel::Left);
    string errorMsg;
    mic = audio::IInput::create(config, &errorMsg);
    if (!mic) return;
    mic->start();
}

void loop() {
    audio::Sample sample = mic->read();
    if (!sample.isValid()) return;

    // Run FFT - 16 bins mapped to 16 LEDs
    audio::fft::Bins bins(16);
    audio::fft::Args args(512, 16, 174.6f, 4698.3f, 44100);
    fft.run(sample.pcm(), &bins, args);

    // Scale the unnormalized magnitudes against the loudest bin
    span<const float> raw = bins.raw();
    float peak = 1.0f;
    for (fl::size i = 0; i < raw.size(); i++) peak = fl::max(peak, raw[i]);

    // Map FFT bins directly to LED brightness
    for (int i = 0; i < NUM_LEDS && i < static_cast<int>(raw.size()); i++) {
        uint8_t brightness = static_cast<uint8_t>(raw[i] / peak * 255);
        leds[i] = CHSV(i * 16, 255, brightness);
    }

    FastLED.show();
}
```

### Low-Level: Raw PCM Analysis

For the simplest audio reactivity without FFT, use `fl::audio::Sample` properties directly.

```cpp
#include "FastLED.h"
#include "fl/audio/input.h"
#include "fl/audio/audio.h"

using namespace fl;

#define NUM_LEDS 30
#define DATA_PIN 5

CRGB leds[NUM_LEDS];
shared_ptr<audio::IInput> mic;

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);

    auto config = audio::Config::CreateInmp441(15, 32, 14, audio::AudioChannel::Left);
    string errorMsg;
    mic = audio::IInput::create(config, &errorMsg);
    if (!mic) return;
    mic->start();
}

void loop() {
    audio::Sample sample = mic->read();
    if (!sample.isValid()) return;

    float rms = sample.rms();       // Volume level (RMS amplitude)
    float zcf = sample.zcf();       // Zero-crossing factor (0.0 - 1.0)

    // High ZCF (> 0.4) = hissing/noise, low ZCF + high RMS = music
    bool isMusic = (zcf < 0.35f) && (rms > 500.0f);

    // Map RMS to LED count (simple VU meter)
    int litCount = map(constrain(rms, 0, 10000), 0, 10000, 0, NUM_LEDS);

    fill_solid(leds, NUM_LEDS, CRGB::Black);
    for (int i = 0; i < litCount; i++) {
        // Green -> Yellow -> Red gradient
        leds[i] = CHSV(96 - (i * 96 / NUM_LEDS), 255, isMusic ? 255 : 64);
    }

    FastLED.show();
}
```

### Synthesizer: Generating Audio Output

The `Synth` module generates bandlimited waveforms for audio output. Useful for creating tones, alerts, or musical output from your microcontroller.

```cpp
#include "FastLED.h"
#include "fl/audio/synth.h"

using namespace fl;

void setup() {
    Serial.begin(115200);

    // Create a shared engine (holds anti-aliasing tables)
    auto engine = audio::ISynthEngine::create(32, 16);

    // Create oscillators
    auto saw = audio::ISynthOscillator::create(engine, audio::SynthShape::Sawtooth);
    auto sq  = audio::ISynthOscillator::create(engine, audio::SynthShape::Square);
    auto tri = audio::ISynthOscillator::create(engine, audio::SynthShape::Triangle);

    // Generate 256 samples of a 440 Hz tone at 44.1 kHz
    float buffer[256];
    float freq = 440.0f / 44100.0f;  // Normalized frequency
    saw->generateSamples(buffer, 256, freq);

    // Custom waveform via SynthParams(reflect, peakTime, halfHeight, zeroWait)
    audio::SynthParams custom(1, 0.3f, 0.5f, 0.1f);
    auto osc = audio::ISynthOscillator::create(engine, custom);
    osc->generateSamples(buffer, 256, freq);
}

void loop() {
    // Synth runs in setup for this demo
}
```

---

## API Layers

```
┌──────────────────────────────────────────────┐
│  Your Sketch (.ino)                          │
├──────────────────────────────────────────────┤
│  FastLED.add(audio::Config)  (integration)   │  ← Easiest
│    auto-pump via fl::task::every_ms(1)       │
│    returns shared_ptr<audio::Processor>      │
├──────────────────────────────────────────────┤
│  audio::Processor  (high-level facade)       │  ← Manual control
│    callbacks:  onBeat(), onBass(), ...       │
│    polling:    getBPM(), getBassLevel(), ... │
├──────────────────────────────────────────────┤
│  audio::Context    (shared FFT cache)        │  ← Intermediate
│  audio::Detector   (base class)              │
│  Detectors:  Beat, Vocal, Percussion, ...   │
├──────────────────────────────────────────────┤
│  audio::Sample     (PCM + RMS + ZCF)         │  ← Low-level
│  audio::fft::FFT / Bins  (spectrum analysis) │
│  SoundLevelMeter   (dBFS / SPL calibration)  │
├──────────────────────────────────────────────┤
│  audio::IInput     (hardware abstraction)    │  ← Platform
│    I2S, PDM, Teensy Audio Library            │
└──────────────────────────────────────────────┘
```

### Choosing Your Level

| Level | Use when... | Key classes |
|-------|-------------|-------------|
| **Easiest (FastLED.add)** | You want audio-reactive LEDs with zero boilerplate | `FastLED.add(fl::audio::Config)` |
| **High (Processor)** | You want manual control over when samples are processed | `audio::Processor` |
| **Mid (Context)** | You're writing a custom detector or need shared FFT caching | `audio::Context`, `audio::Detector` |
| **Low (Sample/FFT)** | You want raw spectrum data or PCM-level control | `audio::Sample`, `audio::fft::FFT`, `audio::fft::Bins` |
| **Output (Synth)** | You need to generate audio waveforms | `ISynthEngine`, `ISynthOscillator` |

---

## How It Works

### Update Loop (3-Stage Pipeline)

When you call `audio.update(sample)`, three stages run in sequence:

1. **Signal Conditioning** — Raw PCM is cleaned: DC offset removal, spike filtering, noise gate, then the optional digital gain (`setGain`). This stage modifies the sample before any analysis.

2. **Detector Update** — Each active detector's `update(context)` is called with a shared `audio::Context`. Detectors read FFT/PCM data and compute their internal state, but do **not** fire callbacks yet. The FFT is computed lazily on first access and cached — if three detectors all call `context->getFFT(16)`, the FFT runs only once.

3. **Callback Firing** — After all detectors have finished updating, each detector's `fireCallbacks()` is called. This two-phase design prevents callback code from interfering with other detectors' analysis within the same frame.

### Lazy Creation

Detectors are created only when you register a callback or call a polling getter. If you only use `onBeat()` and `getBassLevel()`, only the `Beat` and `FrequencyBands` detectors are instantiated. The rest consume zero memory.

### FFT Caching

`audio::Context` caches FFT results per frame. Multiple detectors requesting the same FFT parameters share a single computation. This is why the mid-level API passes a `shared_ptr<audio::Context>` — it's the shared cache.

---

## audio::Processor Event Reference

### Callbacks

| Category | Callbacks |
|----------|-----------|
| **Beat** | `onBeat()`, `onBeatPhase(float)`, `onOnset(float)`, `onTempoChange(float, float)` |
| **Tempo** | `onTempo(float)`, `onTempoWithConfidence(float, float)`, `onTempoStable()`, `onTempoUnstable()` |
| **Frequency** | `onBass(float)`, `onMid(float)`, `onTreble(float)`, `onFrequencyBands(float, float, float)` (raw band energy, not 0-1) |
| **Energy** | `onEnergy(float)`, `onNormalizedEnergy(float)`, `onPeak(float)`, `onAverageEnergy(float)` |
| **Transient** | `onTransient()`, `onTransientWithStrength(float)`, `onAttack(float)` |
| **Silence** | `onSilence(u8)`, `onSilenceStart()`, `onSilenceEnd()`, `onSilenceDuration(u32)` |
| **Pitch** | `onPitch(float)`, `onPitchWithConfidence(float, float)`, `onPitchChange(float)`, `onVoiced(u8)` |
| **Note** | `onNoteOn(u8, u8)`, `onNoteOff(u8)`, `onNoteChange(u8, u8)` |
| **Percussion** | `onPercussion(PercussionType)`, `onKick()`, `onSnare()`, `onHiHat()`, `onTom()` |
| **Vocal** | `onVocal(u8)`, `onVocalStart()`, `onVocalEnd()`, `onVocalConfidence(float)` |
| **Dynamics** | `onCrescendo()`, `onDiminuendo()`, `onDynamicTrend(float)`, `onCompressionRatio(float)` |
| **Downbeat** | `onDownbeat()`, `onMeasureBeat(u8)`, `onMeterChange(u8)`, `onMeasurePhase(float)` |
| **Backbeat** | `onBackbeat(u8, float, float)` |
| **Chord** | `onChord(Chord)`, `onChordChange(Chord)`, `onChordEnd()` |
| **Key** | `onKey(Key)`, `onKeyChange(Key)`, `onKeyEnd()` |
| **Mood** | `onMood(Mood)`, `onMoodChange(Mood)`, `onValenceArousal(float, float)` |
| **Buildup** | `onBuildupStart()`, `onBuildupProgress(float)`, `onBuildupPeak()`, `onBuildupEnd()`, `onBuildup(Buildup)` |
| **Drop** | `onDrop()`, `onDropEvent(Drop)`, `onDropImpact(float)` |
| **Equalizer** | `onEqualizer(const Equalizer&)` |
| **Vibe** | `onVibeLevels(const VibeLevels&)`, `onVibeBassSpike()`, `onVibeMidSpike()`, `onVibeTrebSpike()` |

Struct and enum argument types (`Equalizer`, `Chord`, `Key`, `Mood`, `Buildup`,
`Drop`, `VibeLevels`, `PercussionType`) are in `fl::audio::detector`. Include the
matching `fl/audio/detector/*.h` header to access their members.

### Polling Getters

Levels, confidences and strengths are `float` values from 0.0 to 1.0 unless noted.

```cpp
// Beat (use onBeat() for the beat event; there is no isBeat())
audio.getBeatConfidence();     // float
audio.getBPM();                // float - estimated BPM

// Frequency bands
audio.getBassLevel();          // float (also getMidLevel, getTrebleLevel)
audio.getBassRaw();            // float - unnormalized (also getMidRaw, getTrebleRaw)

// Energy
audio.getEnergy();             // float
audio.getPeakLevel();          // float

// Percussion
audio.isKick();                // bool (also isSnare, isHiHat, isTom)

// Vocal
audio.getVocalConfidence();    // float

// Silence
audio.isSilent();              // bool
audio.getSilenceDuration();    // u32 - milliseconds

// Transient
audio.getTransientStrength();  // float

// Dynamics
audio.isCrescendo();           // bool
audio.isDiminuendo();          // bool
audio.getDynamicTrend();       // float -1.0 to 1.0

// Pitch
audio.getPitch();              // float - Hz
audio.getPitchConfidence();    // float

// Tempo
audio.getTempoBPM();           // float
audio.getTempoConfidence();    // float

// Note
audio.getCurrentNote();        // u8 - MIDI note number
audio.getNoteVelocity();       // float
audio.getNoteConfidence();     // float

// Downbeat / structure
audio.getDownbeatConfidence(); // float
audio.getCurrentBeatNumber();  // u8 - beat within measure
audio.getMeasurePhase();       // float

// Backbeat
audio.getBackbeatConfidence(); // float
audio.getBackbeatStrength();   // float

// Buildup / Drop (EDM)
audio.getBuildupProgress();    // float
audio.getBuildupIntensity();   // float
audio.getDropImpact();         // float

// Chord / Key / Mood
audio.getChordConfidence();    // float
audio.getKeyConfidence();      // float
audio.getMoodValence();        // float -1.0 to 1.0
audio.getMoodArousal();        // float

// Vibe (~1.0 = average, unbounded): see the Vibe section above

// Equalizer (WLED-style)
audio.getEqBass();             // float (also getEqMid, getEqTreble)
audio.getEqVolume();           // float - AGC-normalized
audio.getEqZcf();              // float - zero-crossing factor
audio.getEqBin(0);             // float - 16 bins (0-15)
audio.getEqDominantFreqHz();   // float - Hz
audio.getEqVolumeDb();         // float - approximate dB
audio.getEqDominantMagnitude();// float - magnitude of the strongest bin
audio.getEqVolumeNormFactor(); // float - volume normalization factor
audio.getEqAutoGain();         // float - current equalizer gain
audio.getEqIsSilence();        // bool
```

---

## Writing a Custom Detector

`fl::audio::Processor` has no public method for registering a custom detector, so
you run your detector yourself against an `fl::audio::Context`.

### Step 1: Subclass `fl::audio::Detector`

```cpp
#include "fl/audio/audio_detector.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/fft/fft.h"

class MyDetector : public fl::audio::Detector {
public:
    // Declare FFT needs (return true if your detector uses frequency data)
    bool needsFFT() const FL_NO_EXCEPT override { return true; }

    // Return true if you need multiple frames of FFT history
    bool needsFFTHistory() const FL_NO_EXCEPT override { return false; }

    // Unique name for debugging
    const char* getName() const FL_NO_EXCEPT override { return "MyDetector"; }

    // Phase 1: Read from context, compute internal state
    // Do NOT fire callbacks or cause side effects here
    void update(fl::shared_ptr<fl::audio::Context> context) FL_NO_EXCEPT override {
        auto bins = context->getFFT(16);
        // ... analyze bins->raw(), update internal state ...
    }

    // Phase 2: Fire callbacks, set flags, trigger effects
    void fireCallbacks() FL_NO_EXCEPT override {
        // ... notify listeners ...
    }

    // Optional: handle sample rate changes
    void setSampleRate(int rate) FL_NO_EXCEPT override { mSampleRate = rate; }

    // Optional: reset state
    void reset() FL_NO_EXCEPT override { /* ... */ }

private:
    int mSampleRate = 44100;
};
```

### Step 2: Use with audio::Context

Wire your detector into a manual update loop (see the Multi-Detector example above), or use it standalone:

```cpp
auto context = fl::make_shared<fl::audio::Context>(sample);
myDetector.update(context);
myDetector.fireCallbacks();
```

---

## Signal Conditioning

`fl::audio::Processor` runs a signal conditioner (on by default), a digital gain
(`setGain`, default 1.0) and an optional noise floor tracker (off by default).

### Enable/Disable

```cpp
audio.setSignalConditioningEnabled(true);   // DC removal, spike filter, noise gate
audio.setGain(2.0f);                        // Digital gain multiplier
audio.setNoiseFloorTrackingEnabled(true);   // Adaptive noise floor
```

### Configuration Structs

**SignalConditionerConfig** — Cleans raw I2S/PCM data:

| Field | Default | Description |
|-------|---------|-------------|
| `enableDCRemoval` | `true` | Remove DC offset via running-average high-pass filter |
| `enableSpikeFilter` | `true` | Reject I2S glitch samples beyond threshold |
| `enableNoiseGate` | `true` | Hysteresis-based noise gate |
| `spikeThreshold` | `10000` | Absolute sample value beyond which samples are rejected |
| `noiseGateOpenThreshold` | `500` | Signal must exceed this to open the gate |
| `noiseGateCloseThreshold` | `300` | Signal must fall below this to close the gate |

**AutoGainConfig** — Adaptive gain using PI controller with peak envelope tracking (WLED-style). This configures the standalone `fl::audio::AutoGain` class (`fl/audio/auto_gain.h`); `Processor` does not run it:

| Field | Default | Description |
|-------|---------|-------------|
| `enabled` | `true` | Enable the gain stage |
| `preset` | `AGCPreset::AGCPreset_Normal` | Behavior preset: Normal, Vivid, Lazy, or Custom |
| `minGain` | `1/64` | Minimum gain multiplier |
| `maxGain` | `32.0f` | Maximum gain multiplier |
| `targetRMSLevel` | `8000.0f` | Target RMS level after gain (0-32767) |
| `peakDecayTau` | `3.3f` | Peak envelope decay (seconds, Custom only) |
| `kp` | `0.6f` | PI proportional gain (Custom only) |
| `ki` | `1.7f` | PI integral gain (Custom only) |
| `gainFollowSlowTau` | `12.3f` | Slow gain-follow tau (seconds, Custom only) |
| `gainFollowFastTau` | `0.38f` | Fast gain-follow tau (seconds, Custom only) |

**AGC Presets:**

| Parameter | Normal | Vivid | Lazy |
|-----------|--------|-------|------|
| peakDecayTau | 3.3s | 1.3s | 6.7s |
| kp | 0.6 | 1.5 | 0.65 |
| ki | 1.7 | 1.85 | 1.2 |
| gainFollowSlowTau | 12.3s | 8.2s | 16.4s |
| gainFollowFastTau | 0.38s | 0.26s | 0.51s |

**NoiseFloorTrackerConfig** — Adaptive noise floor with hysteresis:

| Field | Default | Description |
|-------|---------|-------------|
| `enabled` | `true` | Enable noise floor tracking |
| `decayRate` | `0.99f` | How slowly the floor decays (higher = more stable) |
| `attackRate` | `0.001f` | How quickly the floor rises when signal is low |
| `hysteresisMargin` | `100.0f` | Floor must drop by this before it can rise again |
| `minFloor` | `10.0f` | Prevents floor from reaching zero |
| `maxFloor` | `5000.0f` | Prevents floor from growing unbounded |
| `crossDomainWeight` | `0.3f` | Blend of time-domain (0.0) vs frequency-domain (1.0) |

### Tuning Example

```cpp
// Noisy environment: raise thresholds, slower adaptation
fl::audio::SignalConditionerConfig scConfig;
scConfig.spikeThreshold = 15000;
scConfig.noiseGateOpenThreshold = 1000;
scConfig.noiseGateCloseThreshold = 700;
audio.configureSignalConditioner(scConfig);

// Quiet venue: vivid preset for faster adaptation (standalone AutoGain)
fl::audio::AutoGainConfig agcConfig;
agcConfig.preset = fl::audio::AGCPreset::AGCPreset_Vivid;
agcConfig.targetRMSLevel = 12000.0f;
static fl::audio::AutoGain agc(agcConfig);  // keep one instance: it adapts over time
// then, for each sample in your manual update loop:
fl::audio::Sample leveled = agc.process(sample);
audio.update(leveled);

// Outdoor use: wide hysteresis to handle wind noise
fl::audio::NoiseFloorTrackerConfig nfConfig;
nfConfig.hysteresisMargin = 300.0f;
nfConfig.decayRate = 0.995f;
audio.configureNoiseFloorTracker(nfConfig);
audio.setNoiseFloorTrackingEnabled(true);
```

---

## Detector Quick Reference

Class names are in `fl::audio::detector`.

| Detector | FFT? | History? | Key Callbacks | Key Polling |
|----------|------|----------|---------------|-------------|
| **Beat** | Yes | Yes | `onBeat()`, `onOnset(float)` | `getBeatConfidence()`, `getBPM()` |
| **TempoAnalyzer** | Yes | Yes | `onTempo(float)`, `onTempoStable()` | `getTempoBPM()`, `getTempoConfidence()` |
| **EqualizerDetector** | Yes | No | `onEqualizer(const Equalizer&)` | `getEqBass()`, `getEqMid()`, `getEqTreble()`, `getEqVolume()`, `getEqZcf()`, `getEqBin(int)` |
| **FrequencyBands** | Yes | No | `onBass(float)`, `onMid(float)`, `onTreble(float)` | `getBassLevel()`, `getMidLevel()`, `getTrebleLevel()` |
| **EnergyAnalyzer** | No | No | `onEnergy(float)`, `onPeak(float)` | `getEnergy()`, `getPeakLevel()` |
| **Transient** | Yes | No | `onTransient()`, `onAttack(float)` | `getTransientStrength()` |
| **Silence** | No | No | `onSilenceStart()`, `onSilenceEnd()` | `isSilent()`, `getSilenceDuration()` |
| **DynamicsAnalyzer** | No | No | `onCrescendo()`, `onDiminuendo()` | `isCrescendo()`, `isDiminuendo()` |
| **Pitch** | No | No | `onPitch(float)`, `onVoiced(u8)` | `getPitch()`, `getPitchConfidence()` |
| **Note** | No | No | `onNoteOn(u8, u8)`, `onNoteOff(u8)` | `getCurrentNote()`, `getNoteVelocity()` |
| **Downbeat** | Yes | No | `onDownbeat()`, `onMeasureBeat(u8)` | `getDownbeatConfidence()`, `getCurrentBeatNumber()` |
| **Backbeat** | Yes | No | `onBackbeat(u8, float, float)` | `getBackbeatConfidence()` |
| **Vocal** | Yes | No | `onVocalStart()`, `onVocalEnd()` | `getVocalConfidence()` |
| **Percussion** | Yes | No | `onKick()`, `onSnare()`, `onHiHat()`, `onTom()` | `isKick()`, `isSnare()`, `isHiHat()`, `isTom()` |
| **ChordDetector** | Yes | Yes | `onChord(Chord)`, `onChordChange(Chord)` | `getChordConfidence()` |
| **KeyDetector** | Yes | No | `onKey(Key)`, `onKeyChange(Key)` | `getKeyConfidence()` |
| **MoodAnalyzer** | Yes | Yes | `onMood(Mood)`, `onValenceArousal(float, float)` | `getMoodValence()`, `getMoodArousal()` |
| **BuildupDetector** | Yes | No | `onBuildupStart()`, `onBuildupPeak()` | `getBuildupProgress()`, `getBuildupIntensity()` |
| **DropDetector** | Yes | No | `onDrop()`, `onDropImpact(float)` | `getDropImpact()` |
| **Vibe** | Yes | No | `onVibeLevels(const VibeLevels&)`, `onVibeBassSpike()`, `onVibeMidSpike()`, `onVibeTrebSpike()` | `getVibeBass()`, `getVibeMid()`, `getVibeTreb()`, `getVibeVol()`, `isVibeBassSpike()` |

---

## Platform Support

| Platform | Microphone | Configuration |
|----------|-----------|---------------|
| **ESP32** | INMP441 (I2S) | `fl::audio::Config::CreateInmp441(ws, sd, clk, channel)` |
| **ESP32** | ICS43434 / generic MEMS (I2S) | `fl::audio::Config::CreateIcs43434(...)` / `CreateGenericMEMS(...)` |
| **ESP32** | PDM mic | `fl::audio::Config::CreatePdm(din, clk)` (SPM1423: `CreateSpm1423Pdm(din, clk)`) |
| **Teensy** | I2S mic | `fl::audio::Config::CreateTeensyI2S(port, channel)` |

---

## File Structure

```
fl/audio/
├── README.md                    # This file
├── audio.h                      # Sample, SoundLevelMeter
├── input.h                      # Config, IInput (hardware abstraction)
├── audio_context.h/.cpp.hpp     # Shared FFT cache (lazy evaluation)
├── audio_detector.h             # Base class for all detectors
├── audio_processor.h/.cpp.hpp   # High-level facade (callbacks + polling + auto-pump)
├── audio_manager.h/.cpp.hpp     # Backs FastLED.add(audio::Config)
├── synth.h/.cpp.hpp             # Bandlimited waveform synthesizer
├── auto_gain.h/.cpp.hpp         # Automatic gain control
├── signal_conditioner.h/.cpp.hpp # Signal conditioning pipeline
├── noise_floor_tracker.h/.cpp.hpp # Adaptive noise floor
├── frequency_bin_mapper.h/.cpp.hpp # FFT bin frequency mapping
├── spectral_equalizer.h/.cpp.hpp # Spectral equalization
├── fft/                         # fft::FFT, fft::Bins, fft::Args
└── detector/                    # All detector implementations
    ├── beat.h         # Beat detection
    ├── vocal.h        # Vocal presence detection
    ├── percussion.h   # Kick/snare/hihat/tom detection
    ├── pitch.h        # Pitch estimation
    ├── note.h         # MIDI-style note detection
    ├── chord.h        # Chord recognition
    ├── key.h          # Musical key detection
    ├── mood_analyzer.h # Valence/arousal analysis
    ├── tempo_analyzer.h # BPM estimation
    ├── downbeat.h     # Downbeat / measure tracking
    ├── backbeat.h     # Backbeat detection
    ├── buildup.h      # Buildup detection (EDM)
    ├── drop.h         # Drop detection (EDM)
    ├── vibe.h         # MilkDrop-inspired self-normalizing audio analysis
    ├── transient.h    # Transient / attack detection
    ├── silence.h      # Silence detection
    ├── dynamics_analyzer.h # Crescendo / diminuendo
    ├── energy_analyzer.h   # RMS energy tracking
    ├── equalizer.h    # WLED-style 16-bin equalizer (0.0-1.0)
    └── frequency_bands.h   # Bass/mid/treble splitting
```
