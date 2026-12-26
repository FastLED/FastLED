// waveFxPerf RPC (#3113): one WaveFx frame with the shipped grid reader, which
// goes row by row, against one WaveSimulation2D::getu8() call per pixel.

#pragma once

#include "FastLED.h"
#include "fl/fx/2d/wave.h"
#include "fl/math/wave/wave_perf_bench.h"
#include "fl/math/xymap.h"
#include "fl/stl/chrono.h"
#include "fl/stl/json.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/vector.h"

namespace autoresearch {
namespace wave_fx {

constexpr int kWarmFrames = 10;

// The mapping of WaveCrgbMapDefault before it read whole rows.
class CellwiseMap : public fl::WaveCrgbMap {
  public:
    void mapWaveToLEDs(const fl::XYMap& xymap, fl::WaveSimulation2D& sim,
                       fl::span<CRGB> leds) FL_NO_EXCEPT override {
        const fl::u32 width = sim.getWidth();
        const fl::u32 height = sim.getHeight();
        for (fl::u32 y = 0; y < height; ++y) {
            for (fl::u32 x = 0; x < width; ++x) {
                const fl::u8 value = sim.getu8(x, y);
                leds[xymap(x, y)] = CRGB(value, value, value);
            }
        }
    }
};

inline fl::u32 drawFrames(fl::WaveFx& fx, fl::span<CRGB> leds, int frames) {
    const fl::u32 start = fl::micros();
    for (int i = 0; i < frames; ++i) {
        fx.draw(fl::Fx::DrawContext(static_cast<fl::u32>(i) * 16u, leds));
    }
    return fl::micros() - start;
}

// Draws kWarmFrames frames and keeps a hash of each. Returns the time without
// the hashing.
inline fl::u32 warmUp(fl::WaveFx& fx, fl::span<CRGB> leds,
                      fl::span<fl::u32> hashes) {
    fl::u32 draw_us = 0;
    for (int i = 0; i < kWarmFrames; ++i) {
        draw_us += drawFrames(fx, leds, 1);
        fl::u32 hash = 2166136261u;
        for (fl::size p = 0; p < leds.size(); ++p) {
            hash = (hash ^ leds[p].r) * 16777619u;
            hash = (hash ^ leds[p].g) * 16777619u;
            hash = (hash ^ leds[p].b) * 16777619u;
        }
        hashes[i] = hash;
    }
    return draw_us;
}

inline fl::json fail(fl::json out, const char* error) {
    out.set("success", false);
    out.set("error", error);
    return out;
}

// A value that is no integer or does not fit an int becomes -1, which
// measure() rejects.
inline int intArg(const fl::json& cfg, const char* name, int fallback) {
    if (!cfg.contains(name)) {
        return fallback;
    }
    if (!cfg[name].is_int()) {
        return -1;
    }
    const fl::i64 value = cfg[name].as_int().value();
    const int narrow = static_cast<int>(value);
    return narrow == value ? narrow : -1;
}

// Args: { W, H (4 to 64), frames (1 to 200), super_sample (1 or 2) }
// "map" times leave out the simulation update.
inline fl::json measure(const fl::json& args) {
    fl::json cfg = fl::json::object();
    if (args.is_array() && args.size() >= 1 && args[0].is_object()) {
        cfg = args[0];
    }
    const int W = intArg(cfg, "W", 32);
    const int H = intArg(cfg, "H", 32);
    const int frames = intArg(cfg, "frames", 50);
    const int factor = intArg(cfg, "super_sample", 1);
    fl::json out = fl::json::object();
    out.set("W", static_cast<int64_t>(W));
    out.set("H", static_cast<int64_t>(H));
    out.set("frames", static_cast<int64_t>(frames));
    out.set("super_sample", static_cast<int64_t>(factor));
    if (W < 4 || H < 4 || W > 64 || H > 64 || frames < 1 || frames > 200 ||
        (factor != 1 && factor != 2)) {
        return fail(out, "out_of_range");
    }

    const fl::XYMap map = fl::XYMap::constructRectangularGrid(
        static_cast<fl::u16>(W), static_cast<fl::u16>(H));
    fl::WaveFxArgs fx_args;
    fx_args.factor = factor == 2 ? fl::SuperSample::SUPER_SAMPLE_2X
                                 : fl::SuperSample::SUPER_SAMPLE_NONE;
    fx_args.dampening = 9.0f;
    const char* const prefixes[] = {"rows", "cells"};
    fl::vector<CRGB> leds[2];
    fl::u32 hashes[2][kWarmFrames] = {};
    fl::u32 spent_us = 0;
    for (int cellwise = 0; cellwise < 2; ++cellwise) {
        leds[cellwise].resize(static_cast<fl::size>(W * H));
        if (leds[cellwise].size() != static_cast<fl::size>(W * H)) {
            return fail(out, "out_of_memory");
        }
        if (cellwise) {
            fx_args.crgbMap = fl::make_shared<CellwiseMap>();
        } else {
            fx_args.crgbMap = fl::make_shared<fl::WaveCrgbMapDefault>();
        }
        if (!fx_args.crgbMap) {  // WaveFx does not check its map.
            return fail(out, "out_of_memory");
        }
        fl::WaveFx fx(map, fx_args);
        const fl::size x = static_cast<fl::size>(W / 3);
        const fl::size y = static_cast<fl::size>(H / 2);
        fx.setf(x, y, 1.0f);
        if (fx.getu8(x, y) == 0) {  // The grids did not fit in memory.
            return fail(out, "out_of_memory");
        }
        // Hash the first, sparse frames for the comparison below. 64x64 at 2X
        // takes 46 ms per frame on an ESP32-C6, so many frames would trip the
        // task watchdog.
        const fl::u32 warm_us = warmUp(fx, leds[cellwise], hashes[cellwise]);
        spent_us += warm_us;
        const int frames_left = cellwise ? 2 * frames : 4 * frames + kWarmFrames;
        if (!fl::wave_perf::fitsTimeBudget(spent_us, warm_us / kWarmFrames + 1,
                                           static_cast<fl::u32>(frames_left))) {
            return fail(out, "duration_budget_exceeded");
        }
        const fl::u32 draw_us = drawFrames(fx, leds[cellwise], frames);
        fx.setAutoUpdate(false);
        const fl::u32 map_us = drawFrames(fx, leds[cellwise], frames);
        spent_us += draw_us + map_us;
        fl::string key = prefixes[cellwise];
        out.set(key + "_draw_us", static_cast<double>(draw_us) / frames);
        out.set(key + "_map_us", static_cast<double>(map_us) / frames);
    }
    int different = 0;
    int lit = 0;
    for (fl::size i = 0; i < leds[0].size(); ++i) {
        different += leds[0][i] != leds[1][i];
        lit += leds[0][i] != CRGB(0, 0, 0);
    }
    int different_frames = 0;
    for (int i = 0; i < kWarmFrames; ++i) {
        different_frames += hashes[0][i] != hashes[1][i];
    }
    out.set("lit_pixels", static_cast<int64_t>(lit));
    out.set("different_pixels", static_cast<int64_t>(different));
    out.set("different_first_frames", static_cast<int64_t>(different_frames));
    if (different != 0 || different_frames != 0) {
        return fail(out, "output_differs");
    }
    if (lit == 0) {  // Two black images would compare equal.
        return fail(out, "no_output");
    }
    out.set("success", true);
    return out;
}

}  // namespace wave_fx
}  // namespace autoresearch
