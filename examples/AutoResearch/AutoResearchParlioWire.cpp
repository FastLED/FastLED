// "parlioWireCheck" RPC: compares a PARLIO frame on the wire, bit by bit, with
// the LED data, and reports the longest LOW inside it (#5803).
//
// The normal loopback test cannot do this on an ESP32-C6: its capture stops at
// about 100 LEDs, and its decoder accepts gaps up to 100 us. This samples the
// TX pad itself (no jumper) at 8 MHz with the PARLIO RX unit, one bit per
// sample. A 2,720-LED frame would need 80 KB, so each frame captures one 24 KB
// window, a later one every time. The LED data is random, so the bits seen in a
// window show where in the frame they belong. The host picks the cases and
// judges them (ci/autoresearch/parlio_wire.py).

#include "fl/system/sketch_macros.h"
#if FL_PLATFORM_HAS_LARGE_MEMORY

#include "AutoResearchRemote.h"
#include "AutoResearchTest.h"
#include "Common.h"
#include "fl/channels/config.h"
#include "fl/channels/rx.h"
#include "fl/stl/json.h"
#include "fl/stl/vector.h"
#include <Arduino.h>
#include "platforms/esp/32/feature_flags/enabled.h" // ok platform specific - the check needs the ESP32 PARLIO driver

#if defined(FL_IS_ESP32) && FASTLED_ESP32_HAS_PARLIO // ok platform specific - the check needs the ESP32 PARLIO driver
#include "soc/soc_caps.h" // ok platform specific - not every PARLIO chip can receive
#include "esp_idf_version.h" // ok platform specific - parlio_rx.h needs ESP-IDF 5.3
#if defined(SOC_PARLIO_RX_UNITS_PER_GROUP) && SOC_PARLIO_RX_UNITS_PER_GROUP > 0 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0)
#define FL_PARLIO_WIRE_CHECK 1
#include "driver/parlio_rx.h" // ok platform specific - samples the TX pin
#include "driver/gpio.h" // ok platform specific - reads back the driven TX pad
#include "esp_heap_caps.h" // ok platform specific - DMA buffer and heap figures
#include "platforms/esp/32/drivers/parlio/parlio_engine.h" // ok platform headers - transfer counters
#endif
#endif
#ifndef FL_PARLIO_WIRE_CHECK
#define FL_PARLIO_WIRE_CHECK 0
#endif

#if FL_PARLIO_WIRE_CHECK
namespace {

constexpr u32 kSampleHz = 8000000; // one captured byte per microsecond
constexpr u32 kSampleNs = 125;
constexpr int kMaxLeds = 2800;
constexpr size_t kWindowBytes = 24 * 1024; // 24.6 ms
constexpr u32 kWindowStepUs = 10000;
constexpr int kMaxLanes = 16;
constexpr u32 kDmaCaps = MALLOC_CAP_DMA | MALLOC_CAP_8BIT; // ok platform specific - heap the PARLIO driver allocates from

/// Samples one pin into a DMA buffer for a fixed time.
class WireSampler {
  public:
    bool open(int pin, size_t bytes) {
        mBytes = bytes;
        mBuffer = static_cast<u8*>(heap_caps_malloc(bytes, kDmaCaps)); // ok platform specific - DMA buffer
        if (mBuffer == nullptr) {
            return false;
        }
        parlio_rx_unit_config_t unit = {};
        unit.trans_queue_depth = 1;
        unit.max_recv_size = bytes;
        unit.data_width = 1;
        unit.clk_src = PARLIO_CLK_SRC_DEFAULT;
        unit.exp_clk_freq_hz = kSampleHz;
        unit.clk_in_gpio_num = GPIO_NUM_NC;
        unit.clk_out_gpio_num = GPIO_NUM_NC;
        unit.valid_gpio_num = GPIO_NUM_NC;
        for (size_t i = 0; i < SOC_PARLIO_RX_UNIT_MAX_DATA_WIDTH; ++i) {
            unit.data_gpio_nums[i] = GPIO_NUM_NC;
        }
        unit.data_gpio_nums[0] = static_cast<gpio_num_t>(pin);
        parlio_rx_soft_delimiter_config_t delimiter = {};
        delimiter.sample_edge = PARLIO_SAMPLE_EDGE_POS;
        delimiter.bit_pack_order = PARLIO_BIT_PACK_ORDER_MSB;
        delimiter.eof_data_len = bytes;
        return parlio_new_rx_unit(&unit, &mUnit) == ESP_OK &&
               parlio_new_rx_soft_delimiter(&delimiter, &mDelimiter) == ESP_OK;
    }

    bool start() {
        parlio_receive_config_t receive = {};
        receive.delimiter = mDelimiter;
        mRunning = parlio_rx_unit_enable(mUnit, true) == ESP_OK;
        return mRunning &&
               parlio_rx_soft_delimiter_start_stop(mUnit, mDelimiter, true) == ESP_OK &&
               parlio_rx_unit_receive(mUnit, mBuffer, mBytes, &receive) == ESP_OK;
    }

    bool finish() {
        const bool done = parlio_rx_unit_wait_all_done(mUnit, 200) == ESP_OK;
        stop();
        return done;
    }

    fl::span<const u8> samples() const { return fl::span<const u8>(mBuffer, mBytes); }

    ~WireSampler() {
        if (mUnit != nullptr) {
            stop();
        }
        if (mDelimiter != nullptr) {
            parlio_del_rx_delimiter(mDelimiter);
        }
        if (mUnit != nullptr) {
            parlio_del_rx_unit(mUnit);
        }
        heap_caps_free(mBuffer); // ok platform specific - DMA buffer
    }

  private:
    void stop() {
        if (mRunning) {
            parlio_rx_soft_delimiter_start_stop(mUnit, mDelimiter, false);
            parlio_rx_unit_disable(mUnit);
            mRunning = false;
        }
    }

    size_t mBytes = 0;
    u8* mBuffer = nullptr;
    parlio_rx_unit_handle_t mUnit = nullptr;
    parlio_rx_delimiter_handle_t mDelimiter = nullptr;
    bool mRunning = false;
};

struct WireWindow {
    bool placed = false;  // the bits were found in the frame
    u32 firstBit = 0;     // range of frame bits seen
    u32 endBit = 0;
    u32 badBits = 0;      // wrong bits, and bits after the end of the frame
    u32 longestLowNs = 0; // between two bits of the frame
    u32 longestLowBit = 0; // frame bits before it
};

/// Compares the pulses in a window with the frame. A HIGH of four or more
/// samples is a 1: WS2812B-V5 sends 306 ns or less for a 0 and 612 ns for a 1.
WireWindow checkWindow(fl::span<const u8> samples, fl::span<const u8> expected) {
    WireWindow out;
    const u32 total = static_cast<u32>(expected.size()) * 8;
    auto frameBit = [&](u32 n) { return (expected[n / 8] >> (7 - n % 8)) & 1; };
    u64 head = 0;        // the first 64 bits, used to place the window
    u32 seen = 0;
    u32 low_run = 0;     // since the previous bit
    u32 head_low = 0;    // longest LOW within the first 64 bits
    u32 head_low_bit = 0;
    u32 run = 0;
    bool level = (samples[0] & 0x80) != 0;
    bool partial = level; // the window starts inside a pulse
    for (size_t i = 0; i < samples.size(); ++i) {
        for (int shift = 7; shift >= 0; --shift) {
            const bool now = ((samples[i] >> shift) & 1) != 0;
            if (now == level) {
                ++run;
                continue;
            }
            if (!level) {
                low_run = run;
            } else if (partial) {
                partial = false;
            } else {
                const u32 bit = run >= 4 ? 1 : 0;
                if (seen < 64) {
                    if (seen > 0 && low_run > head_low) {
                        head_low = low_run;
                        head_low_bit = seen;
                    }
                    head = (head << 1) | bit;
                    if (++seen == 64) {
                        u64 rolling = 0;
                        for (u32 n = 0; n < total; ++n) {
                            rolling = (rolling << 1) | static_cast<u64>(frameBit(n));
                            if (n >= 63 && rolling == head) {
                                out.placed = true;
                                out.firstBit = n - 63;
                                out.endBit = n + 1;
                                break;
                            }
                        }
                        if (!out.placed) {
                            return out;
                        }
                        out.longestLowNs = head_low * kSampleNs;
                        out.longestLowBit = out.firstBit + head_low_bit;
                    }
                } else if (out.endBit >= total) {
                    ++out.badBits;
                } else {
                    if (low_run * kSampleNs > out.longestLowNs) {
                        out.longestLowNs = low_run * kSampleNs;
                        out.longestLowBit = out.endBit;
                    }
                    out.badBits += bit != frameBit(out.endBit);
                    ++out.endBit;
                }
            }
            level = now;
            run = 1;
        }
    }
    return out;
}

/// Splits the DMA heap into free blocks of at most `limit` bytes by taking all
/// of it in blocks of that size and giving back every second one.
class HeapFragmenter {
  public:
    void limitBlocks(size_t limit) {
        fl::vector<void*> blocks;
        blocks.reserve(64);
        mHeld.reserve(64);
        while (heap_caps_get_largest_free_block(kDmaCaps) > limit) { // ok platform specific - heap state
            void* block = heap_caps_malloc(limit, kDmaCaps); // ok platform specific - hold heap
            if (block == nullptr) {
                break;
            }
            blocks.push_back(block);
        }
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (i % 2 == 0) {
                mHeld.push_back(blocks[i]);
            } else {
                heap_caps_free(blocks[i]); // ok platform specific - free block of the wanted size
            }
        }
    }
    ~HeapFragmenter() {
        for (void* block : mHeld) {
            heap_caps_free(block); // ok platform specific - release held heap
        }
    }

  private:
    fl::vector<void*> mHeld;
};

} // namespace
#endif // FL_PARLIO_WIRE_CHECK

void AutoResearchRemoteControl::bindParlioWireMethods(fl::Remote& remote) {
    // Args: {txPin, lanePins, ledCount, frames, maxBlock}
    //   lanePins: more strips of the same length, sent in parallel. Only txPin
    //             is captured.
    //   frames:   how often to go through the windows of a frame.
    //   maxBlock: if set, leave no free DMA block larger than this, so that
    //             the driver has to stream the frame. Needs one lane pin, which
    //             is not used for the frame.
    remote.bind("parlioWireCheck", [this](const fl::json& args) -> fl::json {
        fl::json response = fl::json::object();
        response.set("success", false);
#if !FL_PARLIO_WIRE_CHECK
        (void)this;
        (void)args;
        response.set("error", "UnsupportedPlatform");
        return response;
#else
        const fl::json cfg =
            (args.is_array() && args.size() >= 1 && args[0].is_object())
                ? args[0]
                : args;
        const int tx_pin = cfg["txPin"].as_int().value_or(mState->pin_tx);
        const int led_count = cfg["ledCount"].as_int().value_or(1000);
        const int frames = cfg["frames"].as_int().value_or(10);
        const int max_block = cfg["maxBlock"].as_int().value_or(0);
        fl::vector<int> pins; // fl-lint: int-template-ok GPIO numbers
        pins.push_back(tx_pin);
        const fl::json extra = cfg["lanePins"];
        for (size_t i = 0; extra.is_array() && i < extra.size(); ++i) {
            pins.push_back(static_cast<int>(extra[i].as_int().value_or(-1)));
        }
        if (tx_pin < 0 || led_count <= 0 ||
            led_count > kMaxLeds || frames <= 0 || frames > 20 ||
            pins.size() > static_cast<size_t>(kMaxLanes) || max_block < 0 ||
            (max_block > 0 && pins.size() != 2)) {
            response.set("error", "InvalidArgs");
            return response;
        }

        // The normal loopback channel owns the only PARLIO RX unit.
        mState->rx_channel.reset();
        struct Restore {
            AutoResearchRemoteControl* self;
            u8 brightness;
            fl::vector<fl::ChannelPtr> tx;
            ~Restore() {
                FastLED.wait(1000);
                for (const auto& channel : tx) {
                    FastLED.remove(channel);
                }
                FastLED.setBrightness(brightness);
                if (self->mState->rx_factory) {
                    self->mState->rx_channel =
                        self->mState->rx_factory(self->mState->pin_rx);
                }
            }
        };
        const size_t count = static_cast<size_t>(led_count);
        fl::vector<CRGB> leds(count * (max_block > 0 ? 1 : pins.size()));
        Restore restore{this, FastLED.getBrightness(), {}};
        FastLED.setBrightness(255);

        WireSampler sampler;
        if (!sampler.open(tx_pin, kWindowBytes)) {
            response.set("error", "CaptureSetupFailed");
            return response;
        }

        fl::ChannelOptions opts;
        opts.mBus = fl::Bus::FLEX_IO; // PARLIO on every chip that gets here
        opts.mDitherMode = DISABLE_DITHER;
        auto add = [&](int pin, fl::span<CRGB> strip) {
            fl::ChannelPtr channel = FastLED.add(fl::ChannelConfig(
                pin, fl::makeTimingConfig<fl::TIMING_WS2812B_V5>(), strip, RGB, opts));
            if (channel) {
                restore.tx.push_back(channel);
            }
            return static_cast<bool>(channel);
        };
        HeapFragmenter fragmenter;
        if (max_block > 0) {
            // The driver keeps a buffer that is large enough. One LED on each
            // of two pins makes it replace that buffer by a small one.
            CRGB two[2];
            if (!add(pins[0], fl::span<CRGB>(two, 1)) || !add(pins[1], fl::span<CRGB>(two + 1, 1))) {
                response.set("error", "TxAddFailed");
                return response;
            }
            FastLED.show();
            FastLED.wait(1000);
            for (const auto& channel : restore.tx) {
                FastLED.remove(channel);
            }
            restore.tx.clear();
            pins.pop_back();
            fragmenter.limitBlocks(static_cast<size_t>(max_block));
        }
        for (size_t lane = 0; lane < pins.size(); ++lane) {
            if (!add(pins[lane], fl::span<CRGB>(leds.data() + lane * count, count))) {
                response.set("error", "TxAddFailed");
                return response;
            }
        }

        response.set("freeBefore", static_cast<int64_t>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
        response.set("largestBefore", static_cast<int64_t>(heap_caps_get_largest_free_block(kDmaCaps))); // ok platform specific - DMA heap figures
        FastLED.watchdog().feed();
        FastLED.show(); // the driver allocates its buffers on the first frame
        FastLED.wait(1000);
        FastLED.watchdog().feed();
        gpio_input_enable(static_cast<gpio_num_t>(tx_pin)); // ok platform specific - read back the driven pad
        response.set("freeAfter", static_cast<int64_t>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
        response.set("largestAfter", static_cast<int64_t>(heap_caps_get_largest_free_block(kDmaCaps))); // ok platform specific - DMA heap figures

        // Window 0 starts before show(), window k a little over k - 1 steps
        // after it returns. Bits take 1.225 us.
        const u32 want_bits = static_cast<u32>(led_count) * 24;
        const u32 frame_us = want_bits * 1225 / 1000;
        const u32 windows = 1 + frame_us / kWindowStepUs;
        int good_frames = 0;
        u32 covered = 0; // frame bits checked without a hole, from the first
        u32 worst_bad = 0;
        u32 worst_low_ns = 0;
        u32 worst_low_bit = 0;
        u32 max_show_us = 0;
        const int total_frames = frames * static_cast<int>(windows);
        for (int f = 0; f < total_frames; ++f) {
            const u32 window = static_cast<u32>(f) % windows;
            u32 seed = static_cast<u32>(f) * 7919u + 1u;
            for (auto& led : leds) {
                seed = seed * 1664525u + 1013904223u;
                led = CRGB(static_cast<u8>(seed >> 24), static_cast<u8>(seed >> 16),
                           static_cast<u8>(seed >> 8));
            }
            bool started = window > 0 || sampler.start();
            const u32 t0 = fl::micros();
            FastLED.show();
            max_show_us = fl::max(max_show_us, static_cast<u32>(fl::micros() - t0));
            if (window > 0) {
                fl::delayMicroseconds((window - 1) * kWindowStepUs + 2000);
                started = sampler.start();
            }
            const bool sent = FastLED.wait(1000);
            const bool captured = sampler.finish();
            const WireWindow wire = checkWindow(
                sampler.samples(), fl::span<const u8>(leds[0].raw, count * 3));
            if (window == 0) {
                covered = 0;
            }
            const bool good = started && sent && captured && wire.placed &&
                              wire.badBits == 0 && wire.firstBit <= covered &&
                              (window + 1 < windows || wire.endBit == want_bits);
            if (good) {
                ++good_frames;
                covered = fl::max(covered, wire.endBit);
            }
            worst_bad = fl::max(worst_bad, wire.placed ? wire.badBits : want_bits);
            if (wire.longestLowNs > worst_low_ns) {
                worst_low_ns = wire.longestLowNs;
                worst_low_bit = wire.longestLowBit;
            }
            FastLED.watchdog().feed();
        }

        const auto metrics = fl::detail::ParlioEngine::getInstance().getDebugMetrics();
        response.set("success", true);
        response.set("driver", restore.tx[0]->getEngineName());
        response.set("frames", static_cast<int64_t>(total_frames));
        response.set("goodFrames", static_cast<int64_t>(good_frames));
        response.set("wantBits", static_cast<int64_t>(want_bits));
        response.set("coveredBits", static_cast<int64_t>(covered));
        response.set("worstBadBits", static_cast<int64_t>(worst_bad));
        response.set("longestLowNs", static_cast<int64_t>(worst_low_ns));
        response.set("longestLowBit", static_cast<int64_t>(worst_low_bit));
        response.set("transfers", static_cast<int64_t>(metrics.mTxDoneCount));
        response.set("isrRefills", static_cast<int64_t>(metrics.mWorkerIsrCount));
        response.set("maxShowUs", static_cast<int64_t>(max_show_us));
        return response;
#endif
    });
}

#endif // FL_PLATFORM_HAS_LARGE_MEMORY
