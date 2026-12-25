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
//
// "parlioClockedCheck" RPC: captures clock and data of a clocked strip, reads
// the data on every rising clock edge as the LED chip does, and reports how long
// the data was stable before the edge. It reads the TX pads themselves, so it
// needs no jumper.

#include "fl/system/sketch_macros.h"
#if FL_PLATFORM_HAS_LARGE_MEMORY

#include "AutoResearchRemote.h"
#include "AutoResearchTest.h"
#include "Common.h"
#include "fl/channels/config.h"
#include "fl/channels/rx.h"
#include "fl/stl/atomic.h"
#include "fl/stl/json.h"
#include "fl/stl/vector.h"
#include <Arduino.h>
#include "platforms/esp/32/feature_flags/enabled.h" // ok platform specific - the check needs the ESP32 PARLIO driver

#if defined(FL_IS_ESP32) && FASTLED_ESP32_HAS_PARLIO // ok platform specific - the check needs the ESP32 PARLIO driver
#include "soc/soc_caps.h" // ok platform specific - not every PARLIO chip can receive
#include "esp_idf_version.h" // ok platform specific - parlio_rx.h needs ESP-IDF 5.3
#if defined(SOC_PARLIO_RX_UNITS_PER_GROUP) && SOC_PARLIO_RX_UNITS_PER_GROUP > 0 && ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0) // ok platform specific - no core API samples a pin into DMA
#define FL_PARLIO_WIRE_CHECK 1
#include "driver/parlio_rx.h" // ok platform specific - samples the TX pin
#include "soc/gpio_reg.h" // ok platform specific - is the TX pad driven?
#include "driver/gpio.h" // ok platform specific - reads back the driven TX pad
#include "esp_timer.h" // ok platform specific - keeps the pad input on
#include "esp_heap_caps.h" // ok platform specific - DMA buffer and heap figures
#include "platforms/esp/32/drivers/parlio/parlio_engine.h" // ok platform specific - only this driver counts its transfers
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
// ESP-IDF does not clear the RX FIFO between captures, so a window that follows
// one cut off inside a frame begins with samples of that older frame.
constexpr int kStaleBytes = 64;
constexpr int kMaxLanes = 16;
constexpr u32 kDmaCaps = MALLOC_CAP_DMA | MALLOC_CAP_8BIT; // ok platform specific - heap the PARLIO driver allocates from

/// Samples one pin, or two at once, into a DMA buffer for a fixed time.
class WireSampler {
  public:
    /// `second_pin` >= 0 makes each sample two bits, `pin` on the lower one.
    bool open(int pin, size_t bytes, int second_pin = -1, u32 sample_hz = kSampleHz) {
        mBytes = bytes;
        mBuffer = static_cast<u8*>(heap_caps_malloc(bytes, kDmaCaps)); // ok platform specific - DMA buffer
        if (mBuffer == nullptr) {
            return false;
        }
        parlio_rx_unit_config_t unit = {}; // ok platform specific - no core API samples a pin into DMA
        unit.trans_queue_depth = 1;
        unit.max_recv_size = bytes;
        unit.data_width = second_pin >= 0 ? 2 : 1; // ok platform specific - no core API samples a pin into DMA
        unit.clk_src = PARLIO_CLK_SRC_DEFAULT; // ok platform specific - no core API samples a pin into DMA
        unit.exp_clk_freq_hz = sample_hz; // ok platform specific - no core API samples a pin into DMA
        unit.clk_in_gpio_num = GPIO_NUM_NC;
        unit.clk_out_gpio_num = GPIO_NUM_NC;
        unit.valid_gpio_num = GPIO_NUM_NC;
        for (size_t i = 0; i < SOC_PARLIO_RX_UNIT_MAX_DATA_WIDTH; ++i) { // ok platform specific - no core API samples a pin into DMA
            unit.data_gpio_nums[i] = GPIO_NUM_NC;
        }
        unit.data_gpio_nums[0] = static_cast<gpio_num_t>(pin);
        if (second_pin >= 0) {
            unit.data_gpio_nums[1] = static_cast<gpio_num_t>(second_pin); // ok platform specific - no core API samples a pin into DMA
        }
        parlio_rx_soft_delimiter_config_t delimiter = {}; // ok platform specific - no core API samples a pin into DMA
        delimiter.sample_edge = PARLIO_SAMPLE_EDGE_POS; // ok platform specific - no core API samples a pin into DMA
        delimiter.bit_pack_order = PARLIO_BIT_PACK_ORDER_MSB; // ok platform specific - no core API samples a pin into DMA
        delimiter.eof_data_len = bytes;
        return parlio_new_rx_unit(&unit, &mUnit) == ESP_OK && // ok platform specific - no core API samples a pin into DMA
               parlio_new_rx_soft_delimiter(&delimiter, &mDelimiter) == ESP_OK; // ok platform specific - no core API samples a pin into DMA
    }

    bool start() {
        parlio_receive_config_t receive = {}; // ok platform specific - no core API samples a pin into DMA
        receive.delimiter = mDelimiter;
        mRunning = parlio_rx_unit_enable(mUnit, true) == ESP_OK; // ok platform specific - no core API samples a pin into DMA
        return mRunning &&
               parlio_rx_soft_delimiter_start_stop(mUnit, mDelimiter, true) == ESP_OK && // ok platform specific - no core API samples a pin into DMA
               parlio_rx_unit_receive(mUnit, mBuffer, mBytes, &receive) == ESP_OK; // ok platform specific - no core API samples a pin into DMA
    }

    bool finish() {
        const bool done = parlio_rx_unit_wait_all_done(mUnit, 200) == ESP_OK; // ok platform specific - no core API samples a pin into DMA
        stop();
        return done;
    }

    fl::span<const u8> samples() const { return fl::span<const u8>(mBuffer, mBytes); }

    ~WireSampler() {
        if (mUnit != nullptr) {
            stop();
        }
        if (mDelimiter != nullptr) {
            parlio_del_rx_delimiter(mDelimiter); // ok platform specific - no core API samples a pin into DMA
        }
        if (mUnit != nullptr) {
            parlio_del_rx_unit(mUnit); // ok platform specific - no core API samples a pin into DMA
        }
        heap_caps_free(mBuffer); // ok platform specific - DMA buffer
    }

  private:
    void stop() {
        if (mRunning) {
            parlio_rx_soft_delimiter_start_stop(mUnit, mDelimiter, false); // ok platform specific - no core API samples a pin into DMA
            parlio_rx_unit_disable(mUnit); // ok platform specific - no core API samples a pin into DMA
            mRunning = false;
        }
    }

    size_t mBytes = 0;
    u8* mBuffer = nullptr;
    parlio_rx_unit_handle_t mUnit = nullptr; // ok platform specific - no core API samples a pin into DMA
    parlio_rx_delimiter_handle_t mDelimiter = nullptr; // ok platform specific - no core API samples a pin into DMA
    bool mRunning = false;
};

/// ESP-IDF switches the input of a pin off when it sets the pin up for sending,
/// which the driver does for every group of strips. The driver encodes for more
/// than a millisecond after that, so a timer turns the input on again in time.
/// Every 50 us would make show() 1.6 times slower.
/// It also starts a capture at a set time: the loop cannot, it is busy for
/// milliseconds whenever the driver encodes a group.
class PadInput {
  public:
    bool start(int pin) {
        esp_timer_create_args_t args{}; // ok platform specific - periodic pad-input refresh
        args.callback = [](void* arg) {
            auto* self = static_cast<PadInput*>(arg);
            if (self->mStop.load(fl::memory_order_acquire)) {
                (void)esp_timer_stop(self->mTimer); // ok platform specific - periodic pad-input refresh
                self->mStopped.store(true, fl::memory_order_release); // last use of self
                return;
            }
            (void)gpio_input_enable(static_cast<gpio_num_t>(self->mPin)); // ok platform specific - read back the driven pad
            WireSampler* sampler = self->mSampler.load(fl::memory_order_acquire);
            if (sampler != nullptr && static_cast<i32>(fl::micros() - self->mStartAt) >= 0) {
                self->mStarted = sampler->start();
                self->mSampler.store(nullptr, fl::memory_order_release);
            }
        };
        mPin = pin;
        args.arg = this;
        args.name = "wire_pad";
        mRunning = esp_timer_create(&args, &mTimer) == ESP_OK && // ok platform specific - periodic pad-input refresh
                   esp_timer_start_periodic(mTimer, 250) == ESP_OK; // ok platform specific - periodic pad-input refresh
        return mRunning;
    }
    ~PadInput() {
        if (mRunning) {
            // esp_timer_stop() does not wait for a callback that is running on
            // the other core, so the callback stops the timer itself.
            mStop.store(true, fl::memory_order_release);
            while (!mStopped.load(fl::memory_order_acquire)) {
                fl::delay(1);
            }
        }
        if (mTimer != nullptr) {
            (void)esp_timer_delete(mTimer); // ok platform specific - periodic pad-input refresh
        }
    }

    void captureAt(WireSampler& sampler, u32 at) {
        mStartAt = at;
        mSampler.store(&sampler, fl::memory_order_release); // arms it
    }
    bool captureStarted() {
        while (mSampler.load(fl::memory_order_acquire) != nullptr) {
            fl::delay(1);
        }
        return mStarted;
    }

  private:
    int mPin = -1;
    // Set by the loop, cleared by the timer. It hands over the two below.
    fl::atomic<WireSampler*> mSampler{nullptr};
    u32 mStartAt = 0;
    bool mStarted = false;
    bool mRunning = false;
    fl::atomic_bool mStop{false};
    fl::atomic_bool mStopped{false};
    esp_timer_handle_t mTimer = nullptr; // ok platform specific - periodic pad-input refresh
};

struct WireWindow {
    bool placed = false;  // the bits were found in the frame
    bool idle = false;    // no pulse at all: the strip was waiting its turn
    u32 firstBit = 0;     // range of frame bits seen
    u32 endBit = 0;
    u32 badBits = 0;      // wrong bits, and 1 bits after the end of the frame
    u32 longestLowNs = 0; // between two bits of the frame
    u32 longestLowBit = 0; // frame bits before it
    int firstBadBit = -1;
    u64 afterBad = 0;      // the 64 bits on the wire from there
    u32 afterBadCount = 0;
    // Pulse widths in samples around the last LOW of over 5 us before the
    // first wrong bit: LOW, HIGH, ... with that LOW at index 4.
    u16 gapRuns[12] = {};
    u32 gapRunCount = 0;
};

/// Compares the pulses in a window with the frame. A HIGH of four or more
/// samples is a 1: WS2812B-V5 sends 306 ns or less for a 0 and 612 ns for a 1.
/// Up to `paddingBits` zeros may follow the last bit; every other pulse is wrong.
WireWindow checkWindow(fl::span<const u8> samples, fl::span<const u8> expected, u32 paddingBits) {
    WireWindow out;
    const u32 total = static_cast<u32>(expected.size()) * 8;
    // A strip that is shorter than its group is followed by 0 bits.
    auto frameBit = [&](u32 n) {
        return n < total ? (expected[n / 8] >> (7 - n % 8)) & 1 : 0;
    };
    u32 padding = 0;     // bits seen after the last one of the strip
    u64 head = 0;        // the first 64 bits, used to place the window
    u32 seen = 0;
    u32 low_run = 0;     // since the previous bit
    u32 head_low = 0;    // longest LOW within the first 64 bits
    u32 head_low_bit = 0;
    u32 run = 0;
    bool level = (samples[0] & 0x80) != 0;
    bool partial = level; // the window starts inside a pulse
    u16 recent[4] = {};
    for (size_t i = 0; i < samples.size(); ++i) {
        for (int shift = 7; shift >= 0; --shift) {
            const bool now = ((samples[i] >> shift) & 1) != 0;
            if (now == level) {
                ++run;
                continue;
            }
            const u16 width = static_cast<u16>(fl::min<u32>(run, 65535));
            if (!level && run > 40 && seen > 0 && out.firstBadBit < 0) {
                for (int k = 0; k < 4; ++k) {
                    out.gapRuns[k] = recent[k];
                }
                out.gapRunCount = 4;
            }
            if (out.gapRunCount >= 4 && out.gapRunCount < 12) {
                out.gapRuns[out.gapRunCount++] = width;
            }
            for (int k = 0; k < 3; ++k) {
                recent[k] = recent[k + 1];
            }
            recent[3] = width;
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
                        for (u32 n = 0; n < total + 64; ++n) {
                            rolling = (rolling << 1) | static_cast<u64>(frameBit(n));
                            if (n >= 63 && rolling == head) {
                                out.placed = true;
                                out.firstBit = fl::min(n - 63, total);
                                out.endBit = fl::min(n + 1, total);
                                padding = n + 1 - out.endBit;
                                break;
                            }
                        }
                        if (!out.placed) {
                            return out;
                        }
                        if (padding > paddingBits) {
                            out.badBits += padding - paddingBits;
                        }
                        out.longestLowNs = head_low * kSampleNs;
                        out.longestLowBit = out.firstBit + head_low_bit;
                    }
                } else if (out.endBit >= total) {
                    // a longer strip in the group sends 0s here
                    out.badBits += bit != 0 || ++padding > paddingBits ? 1 : 0;
                } else {
                    if (low_run * kSampleNs > out.longestLowNs) {
                        out.longestLowNs = low_run * kSampleNs;
                        out.longestLowBit = out.endBit;
                    }
                    if (bit != frameBit(out.endBit)) {
                        ++out.badBits;
                        if (out.firstBadBit < 0) {
                            out.firstBadBit = static_cast<int>(out.endBit);
                        }
                    }
                    if (out.firstBadBit >= 0 && out.afterBadCount < 64) {
                        out.afterBad = (out.afterBad << 1) | bit;
                        ++out.afterBadCount;
                    }
                    ++out.endBit;
                }
            }
            level = now;
            run = 1;
        }
    }
    out.idle = seen == 0 && !level;
    if (seen > 0 && seen < 64) { // the window caught only the start or the end
        const u64 mask = (u64(1) << seen) - 1;
        u64 rolling = 0;
        for (u32 n = 0; n < total; ++n) {
            rolling = (rolling << 1) | static_cast<u64>(frameBit(n));
            if ((n + 1 == seen || n + 1 == total) && (rolling & mask) == head) {
                out.placed = true;
                out.firstBit = n + 1 - seen;
                out.endBit = n + 1;
                out.longestLowNs = head_low * kSampleNs;
                out.longestLowBit = out.firstBit + head_low_bit;
                break;
            }
        }
    }
    return out;
}

/// Bit index of a 64-bit pattern in the LED data of all strips, or -1.
int findBits(fl::span<const u8> data, u64 pattern) {
    u64 rolling = 0;
    for (size_t n = 0; n < data.size() * 8; ++n) {
        rolling = (rolling << 1) | static_cast<u64>((data[n / 8] >> (7 - n % 8)) & 1);
        if (n >= 63 && rolling == pattern) {
            return static_cast<int>(n) - 63;
        }
    }
    return -1;
}

struct ClockedFrame {
    u32 edges = 0; // rising clock edges, including any after the expected end
    u32 badBits = 0;
    u32 minSetup = 0xFFFFFFFFu; // samples the data was stable before an edge
    u32 maxLow = 0; // longest rest of the clock within the frame, in samples
};

/// Clock is the lower bit of each two-bit sample, data the upper one.
ClockedFrame checkClockedFrame(fl::span<const u8> samples, fl::span<const u8> expected) {
    ClockedFrame out;
    const u32 expected_bits = static_cast<u32>(expected.size()) * 8;
    u32 stable = 0;
    u32 low = 0;
    bool clock = true;
    bool data = false;
    for (size_t i = 0; i < samples.size(); ++i) {
        for (int shift = 6; shift >= 0; shift -= 2) {
            const bool now_clock = ((samples[i] >> shift) & 1) != 0;
            const bool now_data = ((samples[i] >> (shift + 1)) & 1) != 0;
            // A change in the same sample as the edge leaves no setup time.
            stable = now_data == data ? stable + 1 : 0;
            low = now_clock ? low : low + 1;
            if (now_clock && !clock) {
                if (out.edges > 0) {
                    out.maxLow = fl::max(out.maxLow, low);
                }
                low = 0;
                if (out.edges < expected_bits) {
                    const bool want = ((expected[out.edges / 8] >> (7 - out.edges % 8)) & 1) != 0;
                    out.badBits += now_data != want;
                    out.minSetup = fl::min(out.minSetup, stable);
                }
                ++out.edges;
            }
            clock = now_clock;
            data = now_data;
        }
    }
    return out;
}

/// The bytes the chipset wants on the wire, written out here on purpose and not
/// taken from the encoder under test. The first LED must have a full channel,
/// so that the brightness in the LED header is 31 in every build.
void clockedWireBytes(bool ws2801, fl::span<const CRGB> leds, fl::vector<u8>& out) {
    out.clear();
    if (!ws2801) {
        out.resize(4, 0x00); // start frame
    }
    for (const auto& led : leds) {
        if (!ws2801) {
            out.push_back(0xFF); // 111, then brightness 31
        }
        out.push_back(led.r);
        out.push_back(led.g);
        out.push_back(led.b);
    }
    if (!ws2801) { // end frame: at least half a clock per LED
        out.resize(out.size() + (leds.size() / 32 + 1) * 4, 0xFF);
    }
}

/// The driver still has the buffer of the last case, in the middle of the heap.
/// One LED with another timing makes it take a small one, so a case does not
/// depend on those before it.
bool shrinkDriverBuffer(int pin) {
    CRGB led;
    fl::ChannelOptions opts;
    opts.mBus = fl::Bus::FLEX_IO; // PARLIO on every chip that gets here
    fl::ChannelPtr channel = FastLED.add(fl::ChannelConfig(
        pin, fl::makeTimingConfig<fl::TIMING_SK6812>(), fl::span<CRGB>(&led, 1), RGB, opts));
    if (!channel) {
        return false;
    }
    FastLED.show();
    FastLED.wait(1000);
    FastLED.remove(channel);
    return true;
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
        // Give back the larger half: with one block less, the ring for 2,720
        // LEDs does not fit, and a few bytes of heap decided between the two.
        for (size_t i = 0; i < blocks.size(); ++i) {
            if (i % 2 == 0) {
                heap_caps_free(blocks[i]); // ok platform specific - free block of the wanted size
            } else {
                mHeld.push_back(blocks[i]);
            }
        }
        // A freed block can join free space next to it: split those again.
        while (heap_caps_get_largest_free_block(kDmaCaps) > limit) { // ok platform specific - heap state
            void* block = heap_caps_malloc(limit, kDmaCaps); // ok platform specific - hold heap
            if (block == nullptr) {
                break;
            }
            mHeld.push_back(block);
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

/// Transfers that the driver finished since start-up.
u32 transfersSoFar() {
    return fl::detail::ParlioEngine::getInstance().getDebugMetrics().mTotalTxDoneCount; // ok platform specific - no core API counts transfers
}

} // namespace
#endif // FL_PARLIO_WIRE_CHECK

void AutoResearchRemoteControl::bindParlioWireMethods(fl::Remote& remote) {
    // Args: {txPin, lanePins, ledCount, ledCounts, watch, spanMs, frames, maxBlock,
    //        skipBytes, mixedTiming, takePin}
    //   lanePins: more strips, of ledCount LEDs each. Only one pin is captured.
    //   ledCounts: a length for each strip instead, txPin first.
    //   watch:    strip to capture, 0 = txPin.
    //   spanMs:   least length of the whole frame if strips are sent in groups. All
    //             of it is captured, so a pulse on a waiting pin counts as bad.
    //   frames:   how often to go through the windows of a frame.
    //   maxBlock: if set, leave no free DMA block larger than this, so that
    //             the driver has to stream the frame.
    //   skipBytes: samples / 8 to ignore at the start of a window.
    //   takePin: use the watched pin as a plain GPIO before each frame.
    //   mixedTiming: all strips but the first are WS2813, so they are sent in
    //             a group of their own. Watch strip 0 only.
    // One capture is shorter than a long frame, so each frame is sampled in one
    // window only. Together the windows of a round cover every bit, but a rare
    // fault outside the window of its own frame is not seen.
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
        const int skip_bytes = cfg["skipBytes"].as_int().value_or(kStaleBytes);
        const int watch = cfg["watch"].as_int().value_or(0);
        const int span_ms = cfg["spanMs"].as_int().value_or(0);
        const bool mixed_timing = cfg["mixedTiming"].as_bool().value_or(false);
        const bool take_pin = cfg["takePin"].as_bool().value_or(false);
        fl::vector<int> pins; // fl-lint: int-template-ok GPIO numbers
        pins.push_back(tx_pin);
        const fl::json extra = cfg["lanePins"];
        for (size_t i = 0; extra.is_array() && i < extra.size(); ++i) {
            pins.push_back(static_cast<int>(extra[i].as_int().value_or(-1)));
        }
        if (tx_pin < 0 || led_count <= 0 ||
            led_count > kMaxLeds || frames <= 0 || frames > 20 ||
            skip_bytes < 0 || skip_bytes > 1024 || span_ms < 0 || span_ms > 200 ||
            watch < 0 || static_cast<size_t>(watch) >= pins.size() ||
            pins.size() > static_cast<size_t>(kMaxLanes) || max_block < 0 ||
            (mixed_timing && watch != 0)) {
            response.set("error", "InvalidArgs");
            return response;
        }

        fl::ChannelOptions opts;
        opts.mBus = fl::Bus::FLEX_IO; // PARLIO on every chip that gets here
        opts.mDitherMode = DISABLE_DITHER;
        if (!shrinkDriverBuffer(tx_pin)) {
            response.set("error", "TxAddFailed");
            return response;
        }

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
        fl::vector<size_t> starts; // of each strip in leds, and the end
        starts.push_back(0);
        const fl::json counts = cfg["ledCounts"];
        for (size_t i = 0; i < pins.size(); ++i) {
            const int n = counts.is_array() && i < counts.size()
                              ? static_cast<int>(counts[i].as_int().value_or(0))
                              : led_count;
            if (n <= 0 || n > kMaxLeds) {
                response.set("error", "InvalidArgs");
                return response;
            }
            starts.push_back(starts[i] + static_cast<size_t>(n));
        }
        fl::vector<CRGB> leds(starts[starts.size() - 1]);
        const size_t watched = static_cast<size_t>(watch);
        if (watched + 1 >= starts.size()) {
            response.set("error", "InvalidArgs");
            return response;
        }
        const size_t count = starts[watched + 1] - starts[watched];
        const int watch_pin = pins[watched];
        // The normal loopback channel owns the only PARLIO RX unit.
        mState->rx_channel.reset();
        Restore restore{this, FastLED.getBrightness(), {}};
        FastLED.setBrightness(255);

        WireSampler sampler;
        if (!sampler.open(watch_pin, kWindowBytes)) {
            response.set("error", "CaptureSetupFailed");
            return response;
        }

        auto add = [&](int pin, fl::span<CRGB> strip) {
            fl::ChannelPtr channel = FastLED.add(fl::ChannelConfig(
                pin,
                mixed_timing && pin != tx_pin ? fl::makeTimingConfig<fl::TIMING_WS2813>()
                                              : fl::makeTimingConfig<fl::TIMING_WS2812B_V5>(),
                strip, RGB, opts));
            if (channel) {
                restore.tx.push_back(channel);
            }
            return static_cast<bool>(channel);
        };
        HeapFragmenter fragmenter;
        if (max_block > 0) {
            fragmenter.limitBlocks(static_cast<size_t>(max_block));
        }
        for (size_t lane = 0; lane < pins.size(); ++lane) {
            if (!add(pins[lane], fl::span<CRGB>(leds.data() + starts[lane], starts[lane + 1] - starts[lane]))) {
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
        const u32 warm_up_at = fl::micros();
        FastLED.show();
        FastLED.wait(1000);
        const u32 whole_frame_us = static_cast<u32>(fl::micros() - warm_up_at);
        FastLED.watchdog().feed();
        PadInput pad;
        if (!pad.start(watch_pin)) {
            response.set("error", "CaptureSetupFailed");
            return response;
        }
        response.set("freeAfter", static_cast<int64_t>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
        response.set("largestAfter", static_cast<int64_t>(heap_caps_get_largest_free_block(kDmaCaps))); // ok platform specific - DMA heap figures

        // Window 0 starts before show(), window k a little over k - 1 steps
        // after it returns. Bits take 1.225 us.
        const u32 want_bits = static_cast<u32>(count) * 24;
        // A strip in a group is padded with zeros to the longest one in it. The
        // driver picks the groups, so allow for the longest strip of all. With
        // two timings, the watched strip is alone in its group.
        size_t longest = count;
        for (size_t i = 0; !mixed_timing && i + 1 < starts.size(); ++i) {
            longest = fl::max(longest, starts[i + 1] - starts[i]);
        }
        const u32 padding_bits = static_cast<u32>(longest - count) * 24;
        // With little memory the driver makes more groups, so go by the time it
        // really took.
        const u32 frame_us = span_ms > 0 ? fl::max(static_cast<u32>(span_ms) * 1000, whole_frame_us)
                                         : want_bits * 1225 / 1000;
        const u32 windows = 1 + frame_us / kWindowStepUs;
        int good_windows = 0;
        u32 min_transfers = 0xffffffff; // the engine counts per transmission
        u32 max_transfers = 0;
        u32 covered = 0; // frame bits checked without a hole, from the first
        u32 worst_bad = 0;
        u32 worst_low_ns = 0;
        u32 worst_low_bit = 0;
        u32 max_show_us = 0;
        u32 unplaced = 0;     // windows whose bits are not in the frame
        u32 idle = 0;         // windows without a pulse
        u32 late_frames = 0;  // ended because a piece came too late
        u32 idle_out_sel = 0;  // pad state after the first of them
        u32 idle_driven = 0;
        u32 frame_time_us = 0; // show() until the last bit is out
        u32 min_free = 0xffffffff;
        int first_bad_bit = -1;
        fl::json gap_runs = fl::json::array(); // around the gap before the first wrong bit
        int bad_bits_from = -1; // where those bits do occur: strip * wantBits + bit
        const int total_windows = frames * static_cast<int>(windows);
        for (int f = 0; f < total_windows; ++f) {
            const u32 window = static_cast<u32>(f) % windows;
            u32 seed = static_cast<u32>(f) * 7919u + 1u;
            for (auto& led : leds) {
                seed = seed * 1664525u + 1013904223u;
                led = CRGB(static_cast<u8>(seed >> 24), static_cast<u8>(seed >> 16),
                           static_cast<u8>(seed >> 8));
            }
            if (take_pin) {
                gpio_set_level(static_cast<gpio_num_t>(watch_pin), 0); // ok platform specific - as another driver on the pin would
                gpio_set_direction(static_cast<gpio_num_t>(watch_pin), GPIO_MODE_INPUT_OUTPUT); // ok platform specific - keeps the capture input on
            }
            bool started = window > 0 || sampler.start();
            const u32 transfers_before = transfersSoFar();
            const u32 t0 = fl::micros();
            FastLED.show();
            const u32 shown = fl::micros();
            max_show_us = fl::max(max_show_us, shown - t0);
            if (window > 0) {
                pad.captureAt(sampler, shown + (window - 1) * kWindowStepUs + 2000);
            }
            const bool sent = FastLED.wait(1000); // also starts the next groups
            if (window == 0) { // the others wait for their window
                frame_time_us = fl::max(frame_time_us, static_cast<u32>(fl::micros() - t0));
            }
            min_free = fl::min(min_free, static_cast<u32>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
            if (window > 0) {
                started = pad.captureStarted();
            }
            const bool captured = sampler.finish();
            const u32 sent_in = transfersSoFar() - transfers_before; // of all groups
            min_transfers = fl::min(min_transfers, sent_in);
            // The engine keeps this for the last group only.
            late_frames += fl::detail::ParlioEngine::getInstance().getDebugMetrics().mUnderrunCount != 0 ? 1 : 0; // ok platform specific - no core API reports a late piece
            max_transfers = fl::max(max_transfers, sent_in);
            const WireWindow wire = checkWindow(
                sampler.samples().subspan(static_cast<size_t>(skip_bytes)), fl::span<const u8>(leds[starts[watched]].raw, count * 3), padding_bits);
            if (window == 0) {
                covered = 0;
            }
            const bool checked = wire.idle || (wire.placed && wire.badBits == 0 &&
                                               wire.firstBit <= covered);
            if (checked && !wire.idle) {
                covered = fl::max(covered, wire.endBit);
            }
            const bool good = started && sent && captured && checked &&
                              (window + 1 < windows || covered == want_bits);
            good_windows += good ? 1 : 0;
            if (wire.idle && idle++ == 0) {
                // Tells a dead output from a strip that waits its turn.
                idle_out_sel = REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + 4 * static_cast<u32>(watch_pin)) & GPIO_FUNC0_OUT_SEL; // ok platform specific - signal routed to the TX pad
                if (watch_pin < 32) {
                    idle_driven = (REG_READ(GPIO_ENABLE_REG) >> static_cast<u32>(watch_pin)) & 1; // ok platform specific - output of the TX pad
                } else {
#ifdef GPIO_ENABLE1_REG
                    idle_driven = (REG_READ(GPIO_ENABLE1_REG) >> static_cast<u32>(watch_pin - 32)) & 1; // ok platform specific - output of the TX pad
#endif
                }
            }
            unplaced += wire.placed || wire.idle ? 0 : 1;
            if (wire.firstBadBit >= 0 && first_bad_bit < 0) {
                for (u32 k = 0; k < wire.gapRunCount; ++k) {
                    gap_runs.push_back(fl::json(static_cast<int64_t>(wire.gapRuns[k])));
                }
                first_bad_bit = wire.firstBadBit;
                bad_bits_from = findBits(
                    fl::span<const u8>(leds[0].raw, leds.size() * 3), wire.afterBad);
            }
            worst_bad = fl::max(worst_bad, wire.placed || wire.idle ? wire.badBits : want_bits);
            if (wire.longestLowNs > worst_low_ns) {
                worst_low_ns = wire.longestLowNs;
                worst_low_bit = wire.longestLowBit;
            }
            FastLED.watchdog().feed();
        }

        const auto metrics = fl::detail::ParlioEngine::getInstance().getDebugMetrics(); // ok platform specific - no core API counts transfers
        response.set("success", true);
        response.set("driver", restore.tx[0]->getEngineName());
        response.set("windows", static_cast<int64_t>(total_windows));
        response.set("goodWindows", static_cast<int64_t>(good_windows));
        response.set("wantBits", static_cast<int64_t>(want_bits));
        response.set("coveredBits", static_cast<int64_t>(covered));
        response.set("worstBadBits", static_cast<int64_t>(worst_bad));
        response.set("idle", static_cast<int64_t>(idle));
        response.set("lateFrames", static_cast<int64_t>(late_frames));
        response.set("idleOutSel", static_cast<int64_t>(idle_out_sel));
        response.set("idleDriven", static_cast<int64_t>(idle_driven));
        response.set("frameUs", static_cast<int64_t>(frame_time_us));
        response.set("minFree", static_cast<int64_t>(min_free));
        response.set("unplaced", static_cast<int64_t>(unplaced));
        response.set("firstBadBit", static_cast<int64_t>(first_bad_bit));
        response.set("gapRuns", gap_runs);
        response.set("badBitsFrom", static_cast<int64_t>(bad_bits_from));
        response.set("longestLowNs", static_cast<int64_t>(worst_low_ns));
        response.set("longestLowBit", static_cast<int64_t>(worst_low_bit));
        response.set("minTransfers", static_cast<int64_t>(min_transfers));
        response.set("maxTransfers", static_cast<int64_t>(max_transfers));
        response.set("isrRefills", static_cast<int64_t>(metrics.mWorkerIsrCount));
        response.set("maxShowUs", static_cast<int64_t>(max_show_us));
        return response;
#endif
    });

    // Args: {clockPin, dataPin, ledCount, clockHz, frames, chipset}. chipset is
    // "ws2801", "apa102" or "sk9822"; clockHz 0 is the chipset's default.
    remote.bind("parlioClockedCheck", [this](const fl::json& args) -> fl::json {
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
        const int clock_pin = cfg["clockPin"].as_int().value_or(-1);
        const int data_pin = cfg["dataPin"].as_int().value_or(-1);
        const int led_count = cfg["ledCount"].as_int().value_or(100);
        const bool take_pin = cfg["takePin"].as_bool().value_or(false);
        const fl::string chipset = cfg["chipset"].as_string().value_or("ws2801");
        const bool ws2801 = chipset == "ws2801";
        fl::SpiEncoder encoder = ws2801 ? fl::SpiEncoder::ws2801()
                                 : chipset == "sk9822" ? fl::SpiEncoder::sk9822()
                                                       : fl::SpiEncoder::apa102();
        const int asked_hz = cfg["clockHz"].as_int().value_or(1000000);
        if (asked_hz != 0) {
            encoder.clock_hz = static_cast<u32>(asked_hz);
        }
        const int clock_hz = static_cast<int>(encoder.clock_hz);
        const int frames = cfg["frames"].as_int().value_or(10);
        const int max_block = cfg["maxBlock"].as_int().value_or(0);
        if (max_block < 0 || clock_pin < 0 || data_pin < 0 || clock_pin == data_pin ||
            led_count <= 0 || led_count > 520 || clock_hz < 500000 ||
            clock_hz > 12000000 || (!ws2801 && chipset != "apa102" && chipset != "sk9822") || frames <= 0 || frames > 100) {
            response.set("error", "InvalidArgs");
            return response;
        }
        const size_t count = static_cast<size_t>(led_count);
        const u32 want_bits = static_cast<u32>(ws2801 ? count * 24
                                                      : (4 + count * 4 + (count / 32 + 1) * 4) * 8);
        // Four samples per byte. The frame starts after show() has encoded it,
        // up to 7.8 us per LED for the first frame of a strip on an ESP32-C6.
        const u32 capture_us = want_bits * 1000 / (clock_hz / 1000) + 1000 + led_count * 7;
        u32 sample_hz = fl::min(static_cast<u32>(clock_hz) * 8, static_cast<u32>(40000000));
        if (static_cast<size_t>(capture_us) * (sample_hz / 1000000) / 4 > 65000 && clock_hz <= 6000000) {
            sample_hz /= 2; // one transfer cannot hold more
        }
        const size_t bytes = (static_cast<size_t>(capture_us) * (sample_hz / 1000000) / 4 + 3) / 4 * 4;
        if (bytes > 65532) {
            response.set("error", "CaptureTooLong");
            return response;
        }

        mState->rx_channel.reset();
        struct Restore {
            AutoResearchRemoteControl* self;
            u8 brightness;
            fl::ChannelPtr tx;
            ~Restore() {
                FastLED.wait(1000);
                if (tx) {
                    FastLED.remove(tx);
                }
                FastLED.setBrightness(brightness);
                if (self->mState->rx_factory) {
                    self->mState->rx_channel =
                        self->mState->rx_factory(self->mState->pin_rx);
                }
            }
        };
        fl::vector<CRGB> leds(count);
        Restore restore{this, FastLED.getBrightness(), nullptr};
        if (!shrinkDriverBuffer(data_pin)) {
            response.set("error", "TxAddFailed");
            return response;
        }
        FastLED.setBrightness(255);
        WireSampler sampler;
        if (!sampler.open(clock_pin, bytes, data_pin, sample_hz)) {
            response.set("error", "CaptureSetupFailed");
            return response;
        }
        HeapFragmenter fragmenter;
        if (max_block > 0) {
            fragmenter.limitBlocks(static_cast<size_t>(max_block));
        }
        fl::ChannelOptions opts;
        opts.mBus = fl::Bus::FLEX_IO; // PARLIO on every chip that gets here
        opts.mDitherMode = DISABLE_DITHER;
        restore.tx = FastLED.add(fl::ChannelConfig(
            fl::SpiChipsetConfig(data_pin, clock_pin, encoder),
            fl::span<CRGB>(leds.data(), count), RGB, opts));
        if (!restore.tx) {
            response.set("error", "TxAddFailed");
            return response;
        }
        response.set("freeBefore", static_cast<int64_t>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
        FastLED.show(); // claims the pads as outputs
        FastLED.wait(1000);
        response.set("freeAfter", static_cast<int64_t>(heap_caps_get_free_size(kDmaCaps))); // ok platform specific - DMA heap figures
        gpio_input_enable(static_cast<gpio_num_t>(clock_pin)); // ok platform specific - read back the driven pad
        gpio_input_enable(static_cast<gpio_num_t>(data_pin)); // ok platform specific - read back the driven pad

        fl::vector<u8> expected;
        expected.reserve(want_bits / 8);
        int good_frames = 0;
        u32 worst_bad = 0;
        u32 last_edges = 0;
        u32 min_setup = 0xFFFFFFFFu;
        u32 max_low = 0;
        u32 min_transfers = 0xFFFFFFFFu;
        for (int f = 0; f < frames; ++f) {
            u32 seed = static_cast<u32>(f) * 7919u + 1u;
            for (auto& led : leds) {
                seed = seed * 1664525u + 1013904223u;
                led = CRGB(static_cast<u8>(seed >> 24), static_cast<u8>(seed >> 16),
                           static_cast<u8>(seed >> 8));
            }
            leds[0].r = 255;
            clockedWireBytes(ws2801, fl::span<const CRGB>(leds.data(), count), expected);
            if (take_pin) {
                gpio_set_level(static_cast<gpio_num_t>(data_pin), 0); // ok platform specific - as another driver on the pin would
                gpio_set_direction(static_cast<gpio_num_t>(data_pin), GPIO_MODE_INPUT_OUTPUT); // ok platform specific - as another driver on the pin would
                // Setting the output up again switches the pad inputs off, so
                // capture the frame after that. A lost pin stays lost in it.
                FastLED.show();
                FastLED.wait(1000);
                gpio_input_enable(static_cast<gpio_num_t>(clock_pin)); // ok platform specific - read back the driven pad
                gpio_input_enable(static_cast<gpio_num_t>(data_pin)); // ok platform specific - read back the driven pad
            }
            const bool started = sampler.start();
            FastLED.show();
            const bool sent = FastLED.wait(1000);
            const bool captured = sampler.finish();
            const ClockedFrame wire = checkClockedFrame(
                sampler.samples(), fl::span<const u8>(expected));
            if (started && sent && captured && wire.edges == want_bits && wire.badBits == 0) {
                ++good_frames;
            }
            min_transfers = fl::min(min_transfers, static_cast<u32>(
                fl::detail::ParlioEngine::getInstance().getDebugMetrics().mChunksCompleted)); // ok platform specific - transfer count of the driver under test
            last_edges = wire.edges;
            worst_bad = fl::max(worst_bad, wire.badBits);
            min_setup = fl::min(min_setup, wire.minSetup);
            max_low = fl::max(max_low, wire.maxLow);
            FastLED.watchdog().feed();
        }
        response.set("success", true);
        response.set("driver", restore.tx->getEngineName());
        response.set("frames", static_cast<int64_t>(frames));
        response.set("goodFrames", static_cast<int64_t>(good_frames));
        response.set("minTransfers", static_cast<int64_t>(min_transfers));
        response.set("wantBits", static_cast<int64_t>(want_bits));
        response.set("clockHz", static_cast<int64_t>(clock_hz));
        response.set("longestLowNs", static_cast<int64_t>(max_low) * 1000000 / (sample_hz / 1000));
        response.set("sampleNs", static_cast<int64_t>(1000000000 / sample_hz));
        response.set("lastBits", static_cast<int64_t>(last_edges));
        response.set("worstBadBits", static_cast<int64_t>(worst_bad));
        response.set("minSetupNs", last_edges == 0 ? static_cast<int64_t>(0)
                                                   : static_cast<int64_t>(min_setup) * 1000000 / (sample_hz / 1000));
        return response;
#endif
    });
}

#endif // FL_PLATFORM_HAS_LARGE_MEMORY
