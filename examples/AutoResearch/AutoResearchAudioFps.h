// audioFpsPerf: LED frame rate with the audio pipeline off and on (#2359).
//
// Runs the shipped path end to end: a real channel on a real pin, and an
// `fl::audio::IInput` registered through `FastLED.add()`, so the scheduler pumps
// the detectors exactly as it does in a sketch. Only the microphone is
// replaced: `PacedInput` hands out prepared 512-sample blocks at the 44.1 kHz
// rate, which keeps the load the same in every run and needs no wiring.
//
// The RPC only stores the request; `poll()` runs it from loop(). An RPC handler
// already runs inside fl::task::run(), where the audio pump is a skipped
// nested call and no block would ever be processed.

#pragma once

#include "FastLED.h"
#include "fl/audio/audio_processor.h"
#include "fl/audio/input.h"
#include "fl/channels/channel.h"
#include "fl/channels/config.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/math/math.h"
#include "fl/stl/json.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/scope_exit.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/singleton.h"
#include "fl/stl/vector.h"
#include "fl/task/executor.h"
#include "fl/wdt/watchdog.h"

namespace autoresearch {
namespace audio_fps {

constexpr int kBlockSamples = I2S_AUDIO_BUFFER_LEN;
constexpr int kBlocks = 8;
constexpr fl::u32 kBlockMicros =
    static_cast<fl::u32>(1000000ull * kBlockSamples / AUDIO_DEFAULT_SAMPLE_RATE);

class PacedInput : public fl::audio::IInput {
  public:
    PacedInput() FL_NO_EXCEPT {
        mPcm.resize(kBlockSamples * kBlocks);
        for (fl::size i = 0; i < mPcm.size(); ++i) {
            const float t = static_cast<float>(i) / AUDIO_DEFAULT_SAMPLE_RATE;
            // 80 Hz with a decaying envelope (a kick), plus mid and high tones.
            const float env = 1.0f - static_cast<float>(i) / mPcm.size();
            const float v = 9000.0f * env * fl::sinf(2.0f * 3.14159265f * 80.0f * t) +
                            4000.0f * fl::sinf(2.0f * 3.14159265f * 440.0f * t) +
                            1500.0f * fl::sinf(2.0f * 3.14159265f * 3100.0f * t);
            mPcm[i] = static_cast<fl::i16>(v);
        }
    }
    void start() FL_NO_EXCEPT override { mNextUs = fl::micros() + kBlockMicros; }
    void stop() FL_NO_EXCEPT override {}
    bool error(fl::string* msg = nullptr) FL_NO_EXCEPT override {
        (void)msg;
        return false;
    }
    fl::audio::Sample read() FL_NO_EXCEPT override {
        const fl::i32 late = static_cast<fl::i32>(fl::micros() - mNextUs);
        if (late < 0) return fl::audio::Sample();
        // A real I2S input holds AUDIO_DMA_BUFFER_COUNT blocks and loses the rest.
        const fl::u32 waiting = static_cast<fl::u32>(late) / kBlockMicros + 1;
        if (waiting > AUDIO_DMA_BUFFER_COUNT) {
            const fl::u32 lost = waiting - AUDIO_DMA_BUFFER_COUNT;
            dropped += lost;
            mNextUs += lost * kBlockMicros;
        }
        mNextUs += kBlockMicros;
        ++delivered;
        return block();
    }
    fl::audio::Sample block() FL_NO_EXCEPT {
        const fl::size at = (mIndex++ % kBlocks) * kBlockSamples;
        return fl::audio::Sample(
            fl::span<const fl::i16>(mPcm.data() + at, kBlockSamples), fl::millis());
    }

    fl::u32 delivered = 0;
    fl::u32 dropped = 0;

  private:
    fl::vector<fl::i16> mPcm;
    fl::u32 mNextUs = 0;
    fl::u32 mIndex = 0;
};

// Detectors are created on first use, so asking for a value turns one on.
// level 1: beat, vibe and energy, a typical reactive effect. level 2: all.
inline void enableDetectors(fl::audio::Processor& p, int level) FL_NO_EXCEPT {
    p.getBeatConfidence();
    p.getVibeBass();
    p.getEnergy();
    if (level < 2) return;
    p.getBassLevel();
    p.getVocalConfidence();
    p.isSilent();
    p.getTransientStrength();
    p.getDynamicTrend();
    p.getPitch();
    p.getTempoBPM();
    p.getBuildupIntensity();
    p.getDropImpact();
    p.isKick();
    p.getCurrentNote();
    p.getDownbeatConfidence();
    p.getBackbeatConfidence();
    p.getChordConfidence();
    p.getKeyConfidence();
    p.getMoodArousal();
    p.getEqBass();
}

// Mean cost of one block without LED output. The first blocks build tables, so
// they are left out.
inline fl::u32 meanUpdateMicros(PacedInput& input, fl::audio::Processor& proc) FL_NO_EXCEPT {
    constexpr int kWarmup = 8;
    constexpr int kUpdates = 32;
    fl::u32 spent = 0;
    for (int i = 0; i < kWarmup + kUpdates; ++i) {
        const fl::audio::Sample sample = input.block();
        const fl::u32 t0 = fl::micros();
        proc.update(sample);
        if (i >= kWarmup) spent += fl::micros() - t0;
        fl::Watchdog::instance().feed();
    }
    return spent / kUpdates;
}

struct DetectorCase {
    const char* name;
    void (*enable)(fl::audio::Processor& p);
};

// Each detector alone. "none" is the cost of conditioning the samples.
inline fl::json measureDetectors() FL_NO_EXCEPT {
    using P = fl::audio::Processor;
    static const DetectorCase kCases[] = {
        {"none", [](P&) {}},
        {"beat", [](P& p) { p.getBeatConfidence(); }},
        {"vibe", [](P& p) { p.getVibeBass(); }},
        {"energy", [](P& p) { p.getEnergy(); }},
        {"bands", [](P& p) { p.getBassLevel(); }},
        {"vocal", [](P& p) { p.getVocalConfidence(); }},
        {"silence", [](P& p) { p.isSilent(); }},
        {"transient", [](P& p) { p.getTransientStrength(); }},
        {"dynamics", [](P& p) { p.getDynamicTrend(); }},
        {"pitch", [](P& p) { p.getPitch(); }},
        {"tempo", [](P& p) { p.getTempoBPM(); }},
        {"buildup", [](P& p) { p.getBuildupIntensity(); }},
        {"drop", [](P& p) { p.getDropImpact(); }},
        {"percussion", [](P& p) { p.isKick(); }},
        {"note", [](P& p) { p.getCurrentNote(); }},
        {"downbeat", [](P& p) { p.getDownbeatConfidence(); }},
        {"backbeat", [](P& p) { p.getBackbeatConfidence(); }},
        {"chord", [](P& p) { p.getChordConfidence(); }},
        {"key", [](P& p) { p.getKeyConfidence(); }},
        {"mood", [](P& p) { p.getMoodArousal(); }},
        {"equalizer", [](P& p) { p.getEqBass(); }},
    };
    PacedInput input;
    fl::json out = fl::json::object();
    for (const DetectorCase& c : kCases) {
        P proc;
        c.enable(proc);
        out.set(c.name, static_cast<int64_t>(meanUpdateMicros(input, proc)));
    }
    return out;
}

struct Result {
    fl::u32 elapsed_us = 0;
    fl::u32 delivered = 0;
    fl::u32 dropped = 0;
    fl::u32 update_us = 0;
    const char* error = nullptr;
};

inline Result runLevel(fl::span<CRGB> leds, int frames, int level) FL_NO_EXCEPT {
    Result r;
    fl::shared_ptr<PacedInput> input;
    fl::shared_ptr<fl::audio::Processor> proc;
    if (level > 0) {
        input = fl::make_shared<PacedInput>();
        proc = FastLED.add(input);
        if (!proc) {
            r.error = "audio_input_failed";
            return r;
        }
        enableDetectors(*proc, level);
        r.update_us = meanUpdateMicros(*input, *proc);
        input->start(); // restart the clock; the loop above must not count as lag
    }
    FastLED.show(); // warm-up, also waits for the previous level's last frame
    fl::Watchdog::instance().feed();
    if (input) input->delivered = input->dropped = 0;
    const fl::u32 start = fl::micros();
    for (int f = 0; f < frames; ++f) {
        fl::fill_rainbow(leds.data(), static_cast<int>(leds.size()),
                         static_cast<fl::u8>(f), 3);
        FastLED.show();
        fl::task::run(0); // pumps the audio; a sketch does this once per loop()
        if ((f & 31) == 31) fl::Watchdog::instance().feed();
    }
    r.elapsed_us = fl::micros() - start;
    if (input) {
        r.delivered = input->delivered;
        r.dropped = input->dropped;
        FastLED.remove(proc);
        // Too few frames for the first block: this is not a rate with audio on.
        if (r.delivered == 0) r.error = "no_audio_blocks";
    }
    fl::Watchdog::instance().feed();
    return r;
}

// Args: { pixels, frames, pin }. Order is off, typical, all, off: the second
// "off" shows whether anything drifted during the run.
inline fl::json run(const fl::json& args) FL_NO_EXCEPT {
    int pixels = 300;
    int frames = 200;
    int pin = 4;
    if (args.is_array() && args.size() && args[0].is_object()) {
        const fl::json& cfg = args[0];
        if (cfg.contains("pixels") && cfg["pixels"].is_int())
            pixels = static_cast<int>(cfg["pixels"].as_int().value());
        if (cfg.contains("frames") && cfg["frames"].is_int())
            frames = static_cast<int>(cfg["frames"].as_int().value());
        if (cfg.contains("pin") && cfg["pin"].is_int())
            pin = static_cast<int>(cfg["pin"].as_int().value());
    }
    fl::json response = fl::json::object();
    response.set("pixels", pixels);
    response.set("frames", frames);
    response.set("block_us", static_cast<int64_t>(kBlockMicros));
    if (pixels < 1 || pixels > 1024 || frames < 1 || frames > 500 || pin < 0) {
        response.set("success", false);
        response.set("error", "out_of_range");
        return response;
    }
    if (FastLED.count() != 0) {
        response.set("success", false);
        response.set("error", "existing_channels");
        return response;
    }
    fl::vector<CRGB> leds(static_cast<fl::size>(pixels));
    auto channel = fl::Channel::create(fl::ChannelConfig(
        pin, fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>(),
        fl::span<CRGB>(leds), GRB, fl::ChannelOptions()));
    if (!channel) {
        response.set("success", false);
        response.set("error", "channel_create_failed");
        return response;
    }
    FastLED.add(channel);
    auto cleanup = fl::make_scope_exit([&]() {
        FastLED.wait(1000); // the driver may still be sending from `leds`
        FastLED.remove(channel);
    });

    // The driver is chosen by the first show. Without one, show() sends nothing
    // and the loop below would measure an empty call.
    FastLED.show();
    const fl::string engine = channel->getEngineName();
    if (engine.empty()) {
        response.set("success", false);
        response.set("error", "no_led_driver");
        return response;
    }

    bool success = true;
    const int levels[4] = {0, 1, 2, 0};
    const char* names[4] = {"off", "typical", "all", "off_again"};
    for (int i = 0; i < 4; ++i) {
        Result r = runLevel(leds, frames, levels[i]);
        // Another RPC, handled while the loop pumped the scheduler, may have
        // cleared the channels. show() then sent nothing.
        if (!channel->isInDrawList()) r.error = "led_output_lost";
        fl::json entry = fl::json::object();
        entry.set("elapsed_us", static_cast<int64_t>(r.elapsed_us));
        entry.set("fps", r.elapsed_us ? 1e6 * frames / r.elapsed_us : 0.0);
        entry.set("blocks", static_cast<int64_t>(r.delivered));
        entry.set("blocks_dropped", static_cast<int64_t>(r.dropped));
        entry.set("update_us", static_cast<int64_t>(r.update_us));
        entry.set("success", r.error == nullptr);
        if (r.error) {
            entry.set("error", r.error);
            response.set("error", r.error);
            success = false;
        }
        response.set(names[i], entry);
    }
    response.set("detector_us", measureDetectors());
    response.set("engine", engine);
    response.set("success", success);
    return response;
}

struct Job {
    bool pending = false;
    bool done = false;
    fl::json args;
    fl::json result;
};

inline Job& job() FL_NO_EXCEPT { return fl::SingletonShared<Job>::instance(); }

inline fl::json request(const fl::json& args) FL_NO_EXCEPT {
    fl::json response = fl::json::object();
    // Stays pending until poll() has stored the result, so this also covers a
    // request that arrives while the benchmark pumps the scheduler.
    if (job().pending) {
        response.set("success", false);
        response.set("error", "busy");
        return response;
    }
    job().args = args;
    job().done = false;
    job().pending = true;
    response.set("success", true);
    response.set("started", true);
    return response;
}

inline fl::json result() FL_NO_EXCEPT {
    if (job().done) return job().result;
    fl::json response = fl::json::object();
    response.set("success", job().pending);
    response.set("done", false);
    return response;
}

// Call from loop(), outside fl::task::run().
inline void poll() FL_NO_EXCEPT {
    if (!job().pending || job().done) return;
    job().result = run(job().args);
    job().result.set("done", true);
    job().pending = false;
    job().done = true;
}

} // namespace audio_fps
} // namespace autoresearch
