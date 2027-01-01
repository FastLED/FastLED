# FastLED Audio Signal Conditioning - Phase 1

> Status: shipped, including the items listed as Phase 2 and Phase 3 below. Types are in `fl::audio`. `AutoGain` is a standalone class: `audio::Reactive` does not run it.

## Overview

Phase 1 of the FastLED audio middleware adds professional-grade signal conditioning to the audio processing pipeline. This addresses critical gaps identified in the core FastLED audio library by providing:

1. **SignalConditioner** - DC offset removal, spike filtering, and noise gating
2. **AutoGain** - Adaptive gain control using PI controller with peak envelope tracking
3. **NoiseFloorTracker** - Adaptive noise floor tracking with hysteresis

These components work together to clean and normalize raw audio from I2S microphones before FFT analysis and beat detection.

## Quick Start

### Enable in audio::Reactive

```cpp
#include "FastLED.h"
#include "fl/audio/audio_reactive.h"

fl::audio::Reactive reactive;

void setup() {
    fl::audio::ReactiveConfig config;
    // Both default to true
    config.enableSignalConditioning = true;  // DC removal, spike filter, noise gate
    config.enableNoiseFloorTracking = true;
    reactive.begin(config);
}

// Call with each sample read from your audio input
void handle(const fl::audio::Sample& sample) {
    reactive.processSample(sample);
}
```

### Standalone Usage

Each component can also be used independently:

```cpp
#include "fl/audio/signal_conditioner.h"
#include "fl/audio/auto_gain.h"
#include "fl/audio/noise_floor_tracker.h"

// Signal conditioning
fl::audio::SignalConditioner conditioner;
fl::audio::Sample cleanSample = conditioner.processSample(rawSample);

// Auto gain
fl::audio::AutoGain agc;
fl::audio::Sample amplifiedSample = agc.process(cleanSample);

// Noise floor tracking
fl::audio::NoiseFloorTracker tracker;
tracker.update(cleanSample.rms());
float normalized = tracker.normalize(cleanSample.rms());
```

## Components

### 1. SignalConditioner

Cleans raw PCM audio by removing common artifacts from I2S microphones.

**Features:**
- **DC offset removal**: Subtracts running average to center signal at zero
- **Spike filtering**: Rejects I2S glitches (samples beyond ±threshold)
- **Noise gate**: Applies hysteresis gating to suppress background noise

**Configuration:**
```cpp
fl::audio::SignalConditionerConfig config;
config.enableDCRemoval = true;
config.enableSpikeFilter = true;
config.enableNoiseGate = true;
config.spikeThreshold = 10000;           // Reject samples > ±10000
config.noiseGateOpenThreshold = 500;     // Gate opens when signal > 500
config.noiseGateCloseThreshold = 300;    // Gate closes when signal < 300
```

**Example:**
```cpp
fl::audio::SignalConditioner conditioner;
conditioner.configure(config);

fl::audio::Sample rawSample = ...; // From I2S
fl::audio::Sample cleanSample = conditioner.processSample(rawSample);

// Check statistics
const auto& stats = conditioner.getStats();
Serial.printf("DC offset: %d, Spikes rejected: %u\n",
              stats.dcOffset, stats.spikesRejected);
```

### 2. AutoGain

Adaptive gain control using a PI (proportional-integral) controller with slow peak envelope tracking, inspired by WLED Sound Reactive.

**Features:**
- **Peak envelope tracking**: Fast attack (10ms), slow decay (3-7s depending on preset)
- **PI controller**: Smoothly drives gain toward target with anti-windup
- **WLED-style presets**: Normal, Vivid, Lazy for common use cases
- **Source-level adaptation**: Adapts to mic sensitivity differences, not musical dynamics
- **Configurable limits**: Min/max gain clamping prevents over-amplification

**Configuration:**
```cpp
fl::audio::AutoGainConfig config;
config.enabled = true;
config.preset = fl::audio::AGCPreset::AGCPreset_Normal;  // Normal, Vivid, Lazy, or Custom
config.targetRMSLevel = 8000.0f;      // Target RMS after gain
config.minGain = 1.0f / 64.0f;        // Minimum gain multiplier
config.maxGain = 32.0f;               // Maximum gain multiplier

// Custom preset (only used when preset == AGCPreset_Custom):
// config.peakDecayTau = 3.3f;
// config.kp = 0.6f;
// config.ki = 1.7f;
// config.gainFollowSlowTau = 12.3f;
// config.gainFollowFastTau = 0.38f;
```

**Example:**
```cpp
fl::audio::AutoGain agc;
agc.configure(config);

// Process samples - AGC adapts over time
for (int i = 0; i < 100; ++i) {
    fl::audio::Sample sample = ...;
    fl::audio::Sample amplified = agc.process(sample);

    // Monitor gain
    if (i % 10 == 0) {
        const auto& stats = agc.getStats();
        Serial.printf("Gain: %.2f, Peak: %.1f, Input RMS: %.1f, Output RMS: %.1f\n",
                      stats.currentGain, stats.peakEnvelope, stats.inputRMS, stats.outputRMS);
    }
}
```

### 3. NoiseFloorTracker

Tracks adaptive noise floor with hysteresis to prevent "noise chasing."

**Features:**
- **Exponential decay**: Floor gradually decreases toward minimum
- **Slow attack**: Floor increases slowly when signal is consistently low
- **Hysteresis**: Prevents rapid floor oscillations
- **Cross-domain calibration**: Combines time-domain (RMS) and frequency-domain metrics

**Configuration:**
```cpp
fl::audio::NoiseFloorTrackerConfig config;
config.enabled = true;
config.decayRate = 0.99f;            // How fast floor decreases (0-1)
config.attackRate = 0.001f;          // How fast floor increases (0-1)
config.hysteresisMargin = 100.0f;    // Prevents noise chasing
config.minFloor = 10.0f;             // Minimum floor value
config.maxFloor = 5000.0f;           // Maximum floor value
config.crossDomainWeight = 0.3f;     // Blend time/freq domains (0-1)
```

**Example:**
```cpp
fl::audio::NoiseFloorTracker tracker;
tracker.configure(config);

// Update with each sample
fl::audio::Sample sample = ...;
float rms = sample.rms();
tracker.update(rms);

// Use normalized values
float normalized = tracker.normalize(rms);
bool isSignal = tracker.isAboveFloor(rms);

// Check statistics
const auto& stats = tracker.getStats();
Serial.printf("Floor: %.1f, Min: %.1f, Max: %.1f\n",
              stats.currentFloor, stats.minObserved, stats.maxObserved);
```

## Integration with audio::Reactive and audio::Processor

The pipeline inside `audio::Reactive::processSample()`:

```
Raw audio::Sample (from I2S)
    ↓
[SignalConditioner] → spike filter, DC removal, noise gate
    ↓
[NoiseFloorTracker] → Update noise floor estimate (passive)
    ↓
FFT Analysis → Beat Detection → Output
```

`audio::Processor` (what `FastLED.add()` returns) runs the same conditioner by
default, then a digital gain (`setGain`), then the noise floor tracker if
enabled with `setNoiseFloorTrackingEnabled(true)`.

Access statistics from `audio::Reactive`:

```cpp
const auto& scStats = reactive.getSignalConditionerStats();
Serial.printf("DC offset: %d\n", scStats.dcOffset);

const auto& nfStats = reactive.getNoiseFloorStats();
Serial.printf("Noise floor: %.1f\n", nfStats.currentFloor);
```

## Performance Characteristics

### SignalConditioner
- **Memory**: ~2KB per instance (working buffers)
- **CPU**: ~50-100 µs per 1000-sample buffer (ESP32-S3 @ 240MHz)
- **Latency**: Zero-latency (per-buffer processing)

### AutoGain
- **Memory**: ~1KB per instance
- **CPU**: ~30-60 µs per 1000-sample buffer
- **Convergence**: 20-50 samples (depending on learning rate)

### NoiseFloorTracker
- **Memory**: <1KB per instance
- **CPU**: <10 µs per update
- **Convergence**: 50-100 samples for stable floor estimate

## Testing

Comprehensive unit tests are provided:

```bash
# The component tests are headers under tests/unit/fl/audio/,
# built into the single `audio` test (tests/unit/fl/audio.cpp)
bash test audio --cpp
```

## Troubleshooting

### Signal is over-amplified
- Reduce `AutoGainConfig::maxGain`
- Increase `AutoGainConfig::targetRMSLevel`
- Check if spikes are being filtered correctly

### Floor tracking is unstable
- Increase `NoiseFloorTrackerConfig::hysteresisMargin`
- Increase `NoiseFloorTrackerConfig::decayRate` (slower decay)
- Decrease `NoiseFloorTrackerConfig::attackRate` (slower rise)

### Noise gate cutting off signal
- Lower `SignalConditionerConfig::noiseGateCloseThreshold`
- Increase hysteresis gap (open - close threshold)

### DC offset not removed
- Check that `SignalConditionerConfig::enableDCRemoval` is `true` (DC is computed per buffer; there is no time constant to tune)

## Phase 2: Enhanced FFT Analysis (shipped)

- **FrequencyBinMapper**: Runtime-switchable bin configurations (16/32 bands)
- **SpectralEqualizer**: Frequency-dependent gain correction
- **Logarithmic spacing**: Better bass/mid/treble separation (20-16000 Hz)

## Phase 3: Musical Beat Detection (shipped)

- **MusicalBeatDetector**: True beat tracking with BPM estimation
- **Temporal pattern recognition**: Distinguish beats from random onsets
- **Multi-band beat validation**: Bass/mid/treble beat separation

## References

- [WLED Sound Reactive AGC](https://github.com/atuline/WLED/wiki/Sound-Reactive)
- [Noise Gate Design](https://en.wikipedia.org/wiki/Noise_gate)
- [DC Offset Removal](https://en.wikipedia.org/wiki/DC_bias)

## Contributing

Signal conditioning middleware is contributed to FastLED core. For issues or improvements, please open a GitHub issue.
