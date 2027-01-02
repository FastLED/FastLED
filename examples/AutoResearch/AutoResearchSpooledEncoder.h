#pragma once

// On-device check for fl::SpooledEncoder: does the task run on the requested
// CPU core, does encode() return without waiting for a slow encoder, and does
// stopping the task leave memory intact? Needs no wiring.

#include "fl/codec/adpcm_encoder.h"
#include "fl/codec/spooled_encoder.h"
#include "fl/math/math.h"
#include "fl/stl/chrono.h"
#include "fl/stl/detail/memory_file_handle.h"
#include "fl/stl/json.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/sstream.h"
#include "fl/stl/vector.h"
#include "fl/system/heap.h"
#include <Arduino.h>

namespace autoresearch_spooled {

inline int currentCore() {
#if defined(FL_IS_ESP32) // ok platform specific - only ESP32 pins tasks to a core
    return xPortGetCoreID(); // ok platform specific - no neutral query exists
#else
    return 0;
#endif
}

inline int coreCount() {
#if defined(FL_IS_ESP32) // ok platform specific - only ESP32 pins tasks to a core
    return FL_CPU_CORES;
#else
    return 1;
#endif
}

// Slower than real time on purpose; checks that the audio is a clean counter.
class SlowProbe : public fl::IAudioEncoder {
  public:
    static constexpr int kChunkUs = 20000;
    fl::u32 samples = 0;
    int coresSeen = 0; // bit mask
    bool ordered = true;

    bool begin(const fl::AudioEncoderConfig &, fl::filebuf_ptr) FL_NO_EXCEPT override {
        samples = 0;
        coresSeen = 0;
        ordered = true;
        return true;
    }
    bool encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT override {
        for (fl::i16 s : pcm) {
            ordered = ordered && s == static_cast<fl::i16>(samples++);
        }
        coresSeen |= 1 << currentCore();
        const fl::u32 start = fl::micros();
        while (fl::micros() - start < kChunkUs) {
        }
        return true;
    }
    bool end() FL_NO_EXCEPT override { return true; }
    bool hasError(fl::string * = nullptr) const FL_NO_EXCEPT override { return false; }
};

inline fl::json run() {
    fl::json r = fl::json::object();
    fl::sstream detail;
    fl::string error;
    const fl::u32 begun = fl::millis();
    const fl::AudioEncoderConfig format(16000, 1);
    constexpr int kSamples = 8000;
    constexpr int kBlock = 160; // 10 ms
    fl::vector<fl::i16> block;
    block.resize(kBlock);

    for (int core = 0; core < coreCount() && error.empty(); ++core) {
        auto probe = fl::make_shared<SlowProbe>();
        fl::SpooledEncoder enc(probe, kSamples);
        if (!enc.startTask(core)) {
            error = "startTask failed";
            break;
        }
        enc.begin(format, nullptr);
        fl::u32 worst = 0;
        fl::i16 next = 0;
        for (int at = 0; at < kSamples; at += kBlock) {
            for (fl::i16 &s : block) {
                s = next++;
            }
            const fl::u32 start = fl::micros();
            enc.encode(block);
            worst = fl::max(worst, static_cast<fl::u32>(fl::micros() - start));
            delay(2); // five times real time, so a backlog builds up
        }
        const fl::u32 backlog = enc.stats().backlogSamples;
        const bool ended = enc.end();
        detail << "core " << core << ": ran on mask " << probe->coresSeen
               << ", worst encode() " << worst << " us, backlog " << backlog
               << "; ";
        if (!ended || probe->samples != kSamples || !probe->ordered) {
            error = "audio lost or reordered";
        } else if (probe->coresSeen != (1 << core)) {
            error = "task ran on the wrong core";
        } else if (backlog == 0) {
            error = "no backlog: the test proved nothing";
        } else if (core != currentCore() && worst >= SlowProbe::kChunkUs / 4) {
            // On our own core the two tasks share time slices instead.
            error = "encode() waited for the encoder";
        }
    }

    // Start and stop in mid-stream. Memory freed too early shows up as a
    // crash, memory never freed as a shrinking heap.
    if (error.empty()) {
        auto probe = fl::make_shared<SlowProbe>();
        fl::SpooledEncoder enc(probe, kSamples);
        fl::u32 before = 0;
        for (int i = 0; i < 50 && error.empty(); ++i) {
            if (!enc.startTask(i % coreCount())) {
                error = "startTask failed while cycling";
            }
            if (!enc.isBusy()) {
                enc.begin(format, nullptr);
                fl::i16 next = 0;
                for (fl::i16 &s : block) {
                    s = next++;
                }
                enc.encode(block);
                enc.endInput();
            }
            delay(i % 3);
            enc.stopTask();
            delay(2); // let the idle task free what it must
            if (i == 9) {
                before = fl::getFreeHeap().total();
            }
        }
        const fl::i32 lost = static_cast<fl::i32>(before) -
                             static_cast<fl::i32>(fl::getFreeHeap().total());
        detail << "50 restarts lost " << lost << " bytes; ";
        if (error.empty() && lost > 2000) {
            error = "restarting leaks memory";
        }
    }

    // How fast is the real encoder?
    if (error.empty()) {
        auto file = fl::make_shared<fl::memorybuf>(kSamples / 2 + 1000);
        fl::AdpcmEncoder adpcm;
        adpcm.begin(format, file);
        fl::u32 us = 0;
        for (int at = 0; at < kSamples; at += kBlock) {
            for (int i = 0; i < kBlock; ++i) {
                block[i] = static_cast<fl::i16>(8000.0f * fl::sinf((at + i) * 0.17f));
            }
            const fl::u32 start = fl::micros();
            adpcm.encode(block);
            us += fl::micros() - start;
        }
        if (!adpcm.end()) {
            error = "ADPCM failed";
        }
        detail << "ADPCM " << (us * 2) << " us per second of 16 kHz audio";
    }

    r.set("success", error.empty());
    if (!error.empty()) {
        r.set("error", error);
    }
    r.set("detail", detail.str());
    r.set("durationMs", static_cast<int64_t>(fl::millis() - begun));
    return r;
}

} // namespace autoresearch_spooled
