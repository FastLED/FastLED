// "spiGapBench" RPC: measures the idle time between the DMA chunks of one
// clockless-over-SPI frame, on the wire (#2304).
//
// The SPI driver encodes a frame in 16 KB chunks, 2048 LED data bytes each. If
// the second chunk starts late the data line stays LOW, and a strip that sees
// a LOW longer than its reset time shows a torn frame. A byte compare misses
// this: the decoder accepts gaps, and a whole frame longer than one chunk does
// not fit in the capture buffer. So this arms the RMT receiver part way through
// the frame and reports the longest LOW pulse it saw. The host turns that into
// a verdict (ci/autoresearch/spi_gap.py).

#include "fl/system/sketch_macros.h"
#if FL_PLATFORM_HAS_LARGE_MEMORY

#include "AutoResearchRemote.h"
#include "AutoResearchNet.h"
#include "AutoResearchTest.h"
#include "Common.h"
#include "fl/channels/config.h"
#include "fl/channels/manager.h"
#include "fl/channels/rx.h"
#include "fl/stl/json.h"
#include "fl/stl/vector.h"
#include "fl/system/heap.h"
#include <Arduino.h>
#include "platforms/esp/32/feature_flags/enabled.h" // ok platform specific - the bench needs the ESP32 SPI driver and the RMT5 receiver

#if defined(FL_IS_ESP32) && FASTLED_RMT5 && FASTLED_ESP32_HAS_CLOCKLESS_SPI // ok platform specific - the bench needs the ESP32 SPI driver and the RMT5 receiver
#define FL_SPI_GAP_BENCH 1
#include "platforms/esp/32/drivers/rmt/rmt_5/network_detector.h" // ok platform specific - report whether Wi-Fi is up
#if defined(SOC_WIFI_SUPPORTED) && SOC_WIFI_SUPPORTED // ok platform specific - some ESP32 chips have no Wi-Fi
#define FL_SPI_GAP_WIFI 1
#include "esp_wifi.h" // ok platform specific - channel scans are the interrupt load
#endif
#endif
#ifndef FL_SPI_GAP_BENCH
#define FL_SPI_GAP_BENCH 0
#endif
#ifndef FL_SPI_GAP_WIFI
#define FL_SPI_GAP_WIFI 0
#endif

#if FL_SPI_GAP_BENCH
namespace {

// The receiver stops at the first LOW longer than this. 10 MHz x 15 bits
// limits it to 3.2 ms.
constexpr u32 kGapLimitNs = 3000000;

// SoftAP plus back-to-back active channel scans. Scans are started between
// frames and run in the background while the next frames are sent.
class SpiGapWifiLoad {
  public:
    bool start() {
#if FL_SPI_GAP_WIFI
        if (getNetState().ap_owner != AutoResearchApOwner::NONE) {
            return false; // someone else owns the AP
        }
        (void)startNetServer();
        mStarted = getNetState().ap_owner == AutoResearchApOwner::NET;
        if (!mStarted) {
            return false;
        }
        fl::delay(100);
        if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) { // ok platform specific - scans need the station interface
            return false;
        }
        // A station that is still connecting, for example with credentials an
        // earlier sketch left in flash, refuses to scan.
        (void)esp_wifi_disconnect(); // ok platform specific - see above
        return true;
#else
        return false;
#endif
    }

    void poll() {
#if FL_SPI_GAP_WIFI
        if (!mStarted || fl::millis() - mLastScanMs < 350u) {
            return;
        }
        wifi_scan_config_t sc{}; // ok platform specific - scan settings
        sc.show_hidden = true;
        sc.scan_type = WIFI_SCAN_TYPE_ACTIVE; // ok platform specific - active scan
        sc.scan_time.active.min = 10;
        sc.scan_time.active.max = 25;
        const esp_err_t err = esp_wifi_scan_start(&sc, false); // ok platform specific - non-blocking scan
        if (err == ESP_OK) {
            ++mScans;
        } else {
            mLastScanError = static_cast<int>(err);
        }
        mLastScanMs = fl::millis();
#endif
    }

    int scans() const { return mScans; }
    int lastScanError() const { return mLastScanError; }

    ~SpiGapWifiLoad() { stop(); }

    // Gives the heap back. Safe to call twice.
    void stop() {
#if FL_SPI_GAP_WIFI
        if (mStarted) {
            (void)esp_wifi_scan_stop(); // ok platform specific - end a scan in flight
            (void)esp_wifi_clear_ap_list(); // ok platform specific - free the scan records
            stopNet();
            mStarted = false;
        }
#endif
    }

  private:
    bool mStarted = false;
    int mScans = 0;
    int mLastScanError = 0;
    u32 mLastScanMs = 0;
};

struct GapCapture {
    u32 edges = 0;
    u32 spanNs = 0;      // total time captured
    u32 longestLowNs = 0;
    u32 longestAtNs = 0; // start of that LOW, from the first captured edge
    // The receiver stopped on a LOW longer than kGapLimitNs. It then stores a
    // HIGH with no LOW after it; a full buffer ends with a complete pair.
    bool endsInIdle = false;
};

// Kept small: with Wi-Fi up a C6 has too little heap for the JSON arrays.
struct GapFrame {
    u32 armedUs;
    GapCapture cap;
    bool idle;
    bool lineIdle;
    bool captureOk;
};

// getRawEdgeTimes() walks the whole capture on every call, so `chunk` is large.
GapCapture scanCapture(fl::RxChannel& rx, fl::vector<fl::EdgeTime>& chunk) {
    GapCapture out;
    for (;;) {
        const size_t n = rx.getRawEdgeTimes(chunk, out.edges);
        for (size_t i = 0; i < n; ++i) {
            if (!chunk[i].high && chunk[i].ns > out.longestLowNs) {
                out.longestLowNs = chunk[i].ns;
                out.longestAtNs = out.spanNs;
            }
            out.spanNs += chunk[i].ns;
        }
        out.edges += static_cast<u32>(n);
        if (n > 0) {
            out.endsInIdle = chunk[n - 1].high && out.edges % 2 == 1;
        }
        if (n < chunk.size()) {
            return out;
        }
    }
}

} // namespace
#endif // FL_SPI_GAP_BENCH

void AutoResearchRemoteControl::bindSpiGapMethods(fl::Remote& remote) {
    // Args: {txPin, rxPin, ledCount, frames, armUs, busyUs, wifi}
    //   armUs:  when the capture should be running, in microseconds after
    //           show() returns.
    //   busyUs: keep the CPU busy this long after show() returns, without
    //           servicing FastLED, like a sketch doing work in loop().
    // Returns one entry per frame in armedUs/spanUs/gapNs/gapAtUs; times are
    // from the return of show(). idleMidFrame is 1 when a LOW longer than
    // limitNs stopped the receiver before the end of the frame. truncated is 1
    // when the capture buffer filled up first; the data then ends early.
    // lineIdle is 1 when nothing was being sent as the capture was armed: the
    // receiver then starts at some later edge, so its times mean nothing.
    // captureOk is 0 when the receiver could not be armed or the driver did
    // not finish in that frame.
    remote.bind("spiGapBench", [this](const fl::json& args) -> fl::json {
        fl::json response = fl::json::object();
        response.set("success", false);
#if !FL_SPI_GAP_BENCH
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
        const int rx_pin = cfg["rxPin"].as_int().value_or(mState->pin_rx);
        const int led_count = cfg["ledCount"].as_int().value_or(1000);
        const int frames = cfg["frames"].as_int().value_or(50);
        const int arm_us = cfg["armUs"].as_int().value_or(16000);
        const int busy_us = cfg["busyUs"].as_int().value_or(0);
        const bool wifi = cfg["wifi"].as_bool().value_or(false);
        if (tx_pin < 0 || rx_pin < 0 || tx_pin == rx_pin || led_count <= 0 ||
            led_count > 2000 || frames <= 0 || frames > 100 || arm_us < 0 ||
            arm_us > 100000 || busy_us < 0 || busy_us > 100000) {
            response.set("error", "InvalidArgs");
            return response;
        }

        // The capture needs the RMT RX pool and most of the free heap.
        mState->invalidateLedRxValidation();
        mState->rx_channel.reset();
        struct Restore {
            AutoResearchRemoteControl* self;
            u8 brightness;
            fl::ChannelPtr tx;
            ~Restore() {
                if (tx) {
                    FastLED.wait(1000);
                    FastLED.remove(tx);
                }
                FastLED.setBrightness(brightness);
                if (self->mState->rx_factory) {
                    self->mState->rx_channel =
                        self->mState->rx_factory(self->mState->pin_rx);
                }
            }
        };
        fl::vector<CRGB> leds(static_cast<size_t>(led_count));
        for (int i = 0; i < led_count; ++i) {
            leds[i] = CRGB((i * 11 + 5) & 0xFF, (i * 7 + 13) & 0xFF,
                           (i * 3 + 19) & 0xFF);
        }
        Restore restore{this, FastLED.getBrightness(), nullptr};
        FastLED.setBrightness(255);

        SpiGapWifiLoad load;
        if (wifi && !load.start()) {
            response.set("error", "WifiStartFailed");
            return response;
        }

        fl::ChannelOptions opts;
        opts.mBus = fl::Bus::SPI;
        opts.mDitherMode = DISABLE_DITHER;
        restore.tx = FastLED.add(fl::ChannelConfig(
            tx_pin, fl::makeTimingConfig<fl::TIMING_WS2812B_V5>(), leds, GRB,
            opts));
        if (!restore.tx) {
            response.set("error", "TxAddFailed");
            return response;
        }
        FastLED.show(); // the driver sets up its channel on the first frame
        FastLED.wait(1000);

        fl::RxChannelConfig rx_cfg(rx_pin, fl::RxBackend::RMT);
        rx_cfg.hz = 10000000;
        rx_cfg.signal_range_max_ns = kGapLimitNs;
        // One symbol per bit, about 7 ms. Enough to span a chunk boundary, and
        // small enough to fit in the heap while Wi-Fi is up.
        rx_cfg.edge_capacity = 6000;
        fl::RxChannelPtr rx = fl::RxChannel::create(rx_cfg);
        if (!rx) {
            response.set("error", "RxCreateFailed");
            return response;
        }

        // Arming clears the capture buffer, which takes milliseconds on a C6.
        const u32 arm_t0 = fl::micros();
        (void)rx->begin(rx_cfg);
        const u32 arm_cost_us = fl::micros() - arm_t0;
        const u32 arm_at_us = static_cast<u32>(arm_us) > arm_cost_us
                                  ? static_cast<u32>(arm_us) - arm_cost_us
                                  : 0u;

        fl::vector<GapFrame> captures;
        captures.reserve(static_cast<size_t>(frames));
        fl::vector<fl::EdgeTime> edges(1024);
        u32 max_show_us = 0;
        u32 max_frame_us = 0;
        for (int f = 0; f < frames; ++f) {
            load.poll();
            const u32 begin = fl::micros();
            FastLED.show();
            const u32 sent = fl::micros();
            while (fl::micros() - sent < arm_at_us) {
                if (busy_us == 0) {
                    fl::ChannelManager::registry().poll(); // as FastLED.wait() does
                }
            }
            const bool ok = rx->begin(rx_cfg);
            const u32 armed = fl::micros() - sent;
            // Every bit has a HIGH and a LOW part. Compare levels, do not expect
            // LOW: nothing drives the pin of a strip that SPI refused.
            const int level = digitalRead(rx_pin);
            bool line_idle = true;
            while (line_idle && fl::micros() - sent < armed + 50u) {
                line_idle = digitalRead(rx_pin) == level;
            }
            while (fl::micros() - sent < static_cast<u32>(busy_us)) {
            }
            const bool done = FastLED.wait(1000);
            const bool idle = ok && done && rx->finished();
            const u32 frame_us = fl::micros() - begin;
            max_show_us = fl::max(max_show_us, sent - begin);
            max_frame_us = fl::max(max_frame_us, frame_us);

            GapCapture cap;
            if (ok && done) {
                rx->wait(20);
                cap = scanCapture(*rx, edges);
            }
            captures.push_back(GapFrame{armed, cap, idle, line_idle, ok && done});
            FastLED.watchdog().feed();
        }

        response.set("success", true);
        response.set("driver", restore.tx->getEngineName());
        response.set("networkActive", fl::NetworkDetector::isAnyNetworkActive());
        response.set("wifiScans", load.scans());
        response.set("wifiScanError", load.lastScanError());
        response.set("armCostUs", static_cast<int64_t>(arm_cost_us));
        response.set("limitNs", static_cast<int64_t>(kGapLimitNs));
        response.set("maxShowUs", static_cast<int64_t>(max_show_us));
        response.set("maxFrameUs", static_cast<int64_t>(max_frame_us));
        response.set("freeHeap",
                     static_cast<int64_t>(fl::getFreeHeap().free_sram));
        // The arrays need more heap than Wi-Fi and the capture buffer leave.
        load.stop();
        rx.reset();
        fl::json armed_us = fl::json::array();
        fl::json span_us = fl::json::array();
        fl::json gap_ns = fl::json::array();
        fl::json gap_at_us = fl::json::array();
        fl::json idle_mid_frame = fl::json::array();
        fl::json truncated = fl::json::array();
        fl::json line_idle = fl::json::array();
        fl::json capture_ok = fl::json::array();
        for (const GapFrame& f : captures) {
            armed_us.push_back(static_cast<int64_t>(f.armedUs));
            span_us.push_back(static_cast<int64_t>(f.cap.spanNs / 1000u));
            gap_ns.push_back(static_cast<int64_t>(f.cap.longestLowNs));
            gap_at_us.push_back(
                static_cast<int64_t>(f.armedUs + f.cap.longestAtNs / 1000u));
            idle_mid_frame.push_back(f.idle ? 1 : 0);
            truncated.push_back(f.cap.edges > 0 && !f.cap.endsInIdle ? 1 : 0);
            line_idle.push_back(f.lineIdle ? 1 : 0);
            capture_ok.push_back(f.captureOk ? 1 : 0);
        }
        response.set("armedUs", armed_us);
        response.set("spanUs", span_us);
        response.set("gapNs", gap_ns);
        response.set("gapAtUs", gap_at_us);
        response.set("idleMidFrame", idle_mid_frame);
        response.set("truncated", truncated);
        response.set("lineIdle", line_idle);
        response.set("captureOk", capture_ok);
        return response;
#endif
    });
}

#endif // FL_PLATFORM_HAS_LARGE_MEMORY
