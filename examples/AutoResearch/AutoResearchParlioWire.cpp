// "parlioWireCheck" RPC: compares a PARLIO frame on the wire, bit by bit, with
// the LED data, and reports the longest LOW inside it (#5803).
//
// The normal loopback test cannot do this on an ESP32-C6: its capture stops at
// about 100 LEDs, and its decoder accepts gaps up to 100 us. This samples the
// pin at 8 MHz with the PARLIO RX unit, one bit per sample, so 1,800 LEDs need
// 63 KB, and walks the samples without storing edges. It reads the TX pad
// itself, so no jumper is needed. The host picks the cases
// and judges them (ci/autoresearch/parlio_wire.py).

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
#include <Preferences.h>
#include <WiFi.h>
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
namespace fl { extern volatile u32 gBenchMaxRefillUs; }
#ifndef BENCH_PAD
#define BENCH_PAD 0
#endif
#ifndef BENCH_IRAM
#define BENCH_IRAM 0
#endif
#if BENCH_PAD > 0
__attribute__((used, noinline, section(".text.bench_pad"))) void benchPad() {
    asm volatile(".space " "%0" :: "i"(BENCH_PAD));
}
#endif
namespace {

/// Background load while frames are sent. 0 none, 1 flash-cache misses,
/// 2 NVS writes, 3 Wi-Fi scanning.
class BenchLoad {
  public:
    explicit BenchLoad(int kind) : mKind(kind) {
        if (kind == 3) {
            WiFi.mode(WIFI_STA);
        }
        if (kind != 0) {
            mRunning = true;
            // Same priority as loop(), so the sender still gets half the CPU.
            xTaskCreate(&BenchLoad::run, "bench", 6144, this, uxTaskPriorityGet(nullptr), nullptr);
        }
    }
    ~BenchLoad() {
        mStop = true;
        while (mRunning) {
            delay(1);
        }
        if (mKind == 3) {
            WiFi.scanDelete();
            WiFi.mode(WIFI_OFF);
        }
    }
    u32 rounds() const { return mRounds; }

  private:
    static void run(void* arg) {
        auto* self = static_cast<BenchLoad*>(arg);
        Preferences prefs;
        if (self->mKind == 2) {
            prefs.begin("bench", false);
        }
        while (!self->mStop) {
            if (self->mKind == 1) {
                // 256 KB of mapped flash through the 32 KB cache.
                const volatile u32* flash = reinterpret_cast<const volatile u32*>(0x42000000);
                for (size_t i = 0; i < 65536; i += 8) {
                    (void)flash[i];
                }
            } else if (self->mKind == 2) {
                prefs.putUInt("n", self->mRounds);
                vTaskDelay(1);
            } else if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) {
                WiFi.scanDelete();
                WiFi.scanNetworks(true);
            } else {
                vTaskDelay(1);
            }
            self->mRounds = self->mRounds + 1;
        }
        if (self->mKind == 2) {
            prefs.end();
        }
        self->mRunning = false;
        vTaskDelete(nullptr);
    }
    const int mKind;
    volatile bool mStop = false;
    volatile bool mRunning = false;
    volatile u32 mRounds = 0;
};

constexpr u32 kSampleHz = 8000000; // one captured byte per microsecond
constexpr u32 kSampleNs = 125;
constexpr int kMaxLeds = 1800;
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

struct WireFrame {
    u32 bits = 0;         // bits seen, including any after the expected end
    u32 badBits = 0;
    u32 longestLowNs = 0; // between the first and the last expected bit
    u32 longestLowBit = 0; // how many bits came before it
};

/// A HIGH of four or more samples is a 1: WS2812B-V5 sends 306 ns or less for
/// a 0 and 612 ns for a 1.
WireFrame checkFrame(fl::span<const u8> samples, fl::span<const u8> expected) {
    WireFrame out;
    const u32 expected_bits = static_cast<u32>(expected.size()) * 8;
    u32 run = 0;
    bool level = false;
    for (size_t i = 0; i < samples.size(); ++i) {
        for (int bit = 7; bit >= 0; --bit) {
            const bool now = ((samples[i] >> bit) & 1) != 0;
            if (now == level) {
                ++run;
                continue;
            }
            if (level) {
                if (out.bits < expected_bits) {
                    const u8 want = (expected[out.bits / 8] >> (7 - out.bits % 8)) & 1;
                    out.badBits += (run >= 4 ? 1 : 0) != want;
                }
                ++out.bits;
            } else if (out.bits > 0 && out.bits < expected_bits &&
                       run * kSampleNs > out.longestLowNs) {
                out.longestLowNs = run * kSampleNs;
                out.longestLowBit = out.bits;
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
    //   maxBlock: if set, leave no free DMA block larger than this, so that
    //             the driver has to stream the frame.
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
            led_count > kMaxLeds || frames <= 0 || frames > 100 ||
            pins.size() > static_cast<size_t>(kMaxLanes) || max_block < 0) {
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
        fl::vector<CRGB> leds(count * pins.size());
        Restore restore{this, FastLED.getBrightness(), {}};
        FastLED.setBrightness(255);

        // Bits take 1.225 us. Leave time for show() to encode before it sends.
        const size_t capture_us = (count * 24 * 1225 / 1000 + 10000 + 3) / 4 * 4;
        WireSampler sampler;
        if (!sampler.open(tx_pin, fl::min(capture_us, static_cast<size_t>(65532)))) {
            response.set("error", "CaptureSetupFailed");
            return response;
        }

        fl::ChannelOptions opts;
        opts.mBus = fl::Bus::FLEX_IO; // PARLIO on every chip that gets here
        opts.mDitherMode = DISABLE_DITHER;
        for (size_t lane = 0; lane < pins.size(); ++lane) {
            fl::ChannelPtr channel = FastLED.add(fl::ChannelConfig(
                pins[lane], fl::makeTimingConfig<fl::TIMING_WS2812B_V5>(),
                fl::span<CRGB>(leds.data() + lane * count, count), RGB, opts));
            if (!channel) {
                response.set("error", "TxAddFailed");
                return response;
            }
            restore.tx.push_back(channel);
        }

        HeapFragmenter fragmenter;
        if (max_block > 0) {
            fragmenter.limitBlocks(static_cast<size_t>(max_block));
        }
        response.set("freeBefore", static_cast<int64_t>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
        response.set("largestBefore", static_cast<int64_t>(heap_caps_get_largest_free_block(kDmaCaps))); // ok platform specific - DMA heap figures
        FastLED.show(); // the driver allocates its buffers on the first frame
        FastLED.wait(1000);
        gpio_input_enable(static_cast<gpio_num_t>(tx_pin)); // ok platform specific - read back the driven pad
        response.set("freeAfter", static_cast<int64_t>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
        response.set("largestAfter", static_cast<int64_t>(heap_caps_get_largest_free_block(kDmaCaps))); // ok platform specific - DMA heap figures

        const u32 want_bits = static_cast<u32>(led_count) * 24;
        int good_frames = 0;
        u32 worst_bad = 0;
        u32 worst_low_ns = 0;
        u32 worst_low_bit = 0;
        u32 last_bits = 0;
        u32 max_show_us = 0;
        u32 underruns = 0;
        u32 refills = 0;
        fl::gBenchMaxRefillUs = 0;
        BenchLoad load(cfg["load"].as_int().value_or(0));
        for (int f = 0; f < frames; ++f) {
            u32 seed = static_cast<u32>(f) * 7919u + 1u;
            for (auto& led : leds) {
                seed = seed * 1664525u + 1013904223u;
                led = CRGB(static_cast<u8>(seed >> 24), static_cast<u8>(seed >> 16),
                           static_cast<u8>(seed >> 8));
            }
            const bool started = sampler.start();
            const u32 t0 = fl::micros();
            FastLED.show();
            max_show_us = fl::max(max_show_us, static_cast<u32>(fl::micros() - t0));
            const bool sent = FastLED.wait(1000);
            const bool captured = sampler.finish();
            const WireFrame wire = checkFrame(
                sampler.samples(), fl::span<const u8>(leds[0].raw, count * 3));
            if (started && sent && captured && wire.bits == want_bits && wire.badBits == 0) {
                ++good_frames;
            }
            last_bits = wire.bits;
            worst_bad = fl::max(worst_bad, wire.badBits);
            if (wire.longestLowNs > worst_low_ns) {
                worst_low_ns = wire.longestLowNs;
                worst_low_bit = wire.longestLowBit;
            }
            const auto frame = fl::detail::ParlioEngine::getInstance().getDebugMetrics();
            underruns += frame.mUnderrunCount;
            refills += frame.mWorkerIsrCount;
            FastLED.watchdog().feed();
        }

        const auto metrics = fl::detail::ParlioEngine::getInstance().getDebugMetrics();
        response.set("success", true);
        response.set("variant", static_cast<int64_t>(BENCH_IRAM));
        response.set("pad", static_cast<int64_t>(BENCH_PAD));
        response.set("underruns", static_cast<int64_t>(underruns));
        response.set("refillsTotal", static_cast<int64_t>(refills));
        response.set("maxRefillUs", static_cast<int64_t>(fl::gBenchMaxRefillUs));
        response.set("loadRounds", static_cast<int64_t>(load.rounds()));
        response.set("driver", restore.tx[0]->getEngineName());
        response.set("frames", static_cast<int64_t>(frames));
        response.set("goodFrames", static_cast<int64_t>(good_frames));
        response.set("wantBits", static_cast<int64_t>(want_bits));
        response.set("lastBits", static_cast<int64_t>(last_bits));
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
