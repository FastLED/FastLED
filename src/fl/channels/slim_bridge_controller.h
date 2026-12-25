/// @file slim_bridge_controller.h
/// @brief Shared "slim bridge" legacy `addLeds<>()` controller for channel drivers.
///
/// Extracted (issue #4581, gap register A1-A12 in #4580) from the ESP32 RMT5
/// legacy bridge prototyped in draft PR #4576
/// (`platforms/esp/32/drivers/rmt/rmt_5/idf5_clockless.h`) and the
/// `ClocklessIdf4` `reset_us` folding pattern. This header has NO platform
/// includes -- it is pure `fl::` glue over `IChannelDriver` so every
/// platform's legacy bridge controller can share one implementation and one
/// conformance suite instead of re-deriving the enqueue/wait/encode dance
/// per driver.

#pragma once

#include "fl/stl/compiler_control.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/vector.h"

#include "cpixel_ledcontroller.h"
#include "fl/channels/data.h"
#include "fl/channels/driver.h"
#include "fl/channels/manager.h"
#include "fl/channels/bus_traits.h"  // IWYU pragma: keep (DriverTraits<Bus::X> satisfies the DriverTraits contract)
#include "fl/channels/config.h"
#include "fl/chipsets/encoders/pixel_iterator.h"
#include "fl/log/log.h"
#include "fl/system/sketch_macros.h"

namespace fl {

/// Preserve explicit build overrides while allowing a backend to choose its
/// legacy default without changing other drivers or depending on include order.
template <bool PLATFORM_DEFAULT = !FL_PLATFORM_HAS_LARGE_MEMORY>
struct SlimBridgeDirectShow {
#ifdef FL_SLIM_BRIDGE_DIRECT_SHOW
    static constexpr bool value = (FL_SLIM_BRIDGE_DIRECT_SHOW != 0);
#else
    static constexpr bool value = PLATFORM_DEFAULT;
#endif
};

namespace detail {
template <typename Traits>
auto reject_legacy_frame(int) FL_NO_EXCEPT -> decltype(Traits::rejectLegacyFrame(), void()) {
    Traits::rejectLegacyFrame();
}

template <typename Traits>
void reject_legacy_frame(...) FL_NO_EXCEPT {}

template <typename Traits>
auto show_batched_legacy(int) FL_NO_EXCEPT -> decltype(Traits::showLegacy(), void()) {
    Traits::showLegacy();
}

template <typename Traits>
void show_batched_legacy(...) FL_NO_EXCEPT {
    IChannelDriver& driver = Traits::instance();
    driver.show();
    driver.waitForReady();
}

/// Writes scaled wire-order RGB for `[out, end)`, advancing `pixels`.
template <typename PixelControllerT>
FASTLED_FORCE_INLINE void encode_rgb_run(PixelControllerT& pixels, u8* out,
                                         u8* const end) FL_NO_EXCEPT {
    for (; out != end; out += 3) {
        pixels.loadAndScaleRGB(&out[0], &out[1], &out[2]);
        pixels.stepDithering();
        pixels.advanceData();
    }
}

/// encode_rgb_run() on a local copy. Byte writes through `out` may alias
/// `pixels`, so GCC reloads its fields for every pixel, with or without
/// restrict: about 20 extra instructions per LED on an ESP32-C6 (#5718). A
/// local copy cannot alias and stays in registers. It costs flash, so targets
/// with tight size budgets use the plain loop (#5668).
template <typename PixelControllerT>
FASTLED_FORCE_INLINE void encode_rgb_run_local(PixelControllerT& pixels, u8* out,
                                               u8* const end) FL_NO_EXCEPT {
    PixelControllerT local(pixels);
    encode_rgb_run(local, out, end);
    // Not `pixels = local`: copying a controller rewinds its pixel count.
    pixels.mData = local.mData;
    pixels.mLenRemaining = local.mLenRemaining;
    pixels.d[0] = local.d[0];
    pixels.d[1] = local.d[1];
    pixels.d[2] = local.d[2];
}

/// Plain-RGB WS2812 encode straight from the concrete PixelController into a
/// pre-sized buffer (FastLED#5357). The generic PixelIterator path costs four
/// type-erased calls per pixel plus a capacity check per byte (~115 us for 35
/// LEDs on an ESP32-C6); this one inlines all of it. Byte-identical to
/// PixelIterator::writeWS2812 for RGB: the same loadAndScaleRGB (wire order),
/// stepDithering, advanceData sequence as ScaledPixelIteratorRGB::advance().
template <typename PixelControllerT, typename Buffer>
void encode_ws2812_rgb_direct(PixelControllerT& pixels, Buffer& encoded,
                              fl::size expectedSize) FL_NO_EXCEPT {
    // The caller sizes expectedSize as pixels.size() * 3. fl::vector::resize()
    // leaves the size unchanged when it cannot grow, so never write past what
    // was actually allocated: an empty buffer makes the caller drop the frame.
    // Skip resize() when the buffer is already the exact steady-state size so
    // we do not memset() every byte right before overwriting it (#5356).
    if (encoded.size() != expectedSize) {
        encoded.resize(expectedSize);
    }
    if (encoded.size() != expectedSize ||
        expectedSize != static_cast<fl::size>(pixels.size()) * 3u ||
        !pixels.has(pixels.size())) {
        encoded.clear();
        return;
    }
    u8* const out = encoded.data();
#if defined(FL_IS_ESP32)
    encode_rgb_run_local(pixels, out, out + expectedSize);
#else
    encode_rgb_run(pixels, out, out + expectedSize);
#endif
}

/// RGBW / RGBWW WS2812 encode straight from the concrete PixelController
/// (FastLED#5377). The type is known here, so raw pixels are read inline and
/// the conversion runs once per run of pixels with its mode and W placement
/// resolved once, instead of PixelIterator's five type-erased calls and
/// per-byte capacity-checked appends per pixel. Byte-identical to
/// PixelIterator::writeWS2812WhiteChannel. Leaves `encoded` empty (the
/// caller drops the frame) on a size mismatch or a missing conversion.
template <typename PixelControllerT, typename Buffer>
void encode_ws2812_white_direct(PixelControllerT& pixels, const Rgbw* rgbw,
                                const Rgbww* rgbww, Buffer& encoded,
                                fl::size expectedSize) FL_NO_EXCEPT {
    const bool ww = rgbww && rgbww->active();
    const fl::size bytes = ww ? 5u : 4u;
    const detail::RgbwConvertBulkFn convertW =
        ww ? nullptr : detail::rgbw_conversion_bulk();
    const detail::RgbwwConvertBulkFn convertWW =
        ww ? detail::rgbww_conversion_bulk() : nullptr;
    encoded.resize(expectedSize);
    if ((ww ? convertWW == nullptr : (!(rgbw && rgbw->active()) || convertW == nullptr)) ||
        encoded.size() != expectedSize ||
        expectedSize != static_cast<fl::size>(pixels.size()) * bytes ||
        !pixels.has(pixels.size())) {
        encoded.clear();
        return;
    }
    // Wire byte i comes from source channel order[i] -- the iterator's
    // identity order on top of the controller's own (refreshWireOrder()).
    const fl::i32 sourceOrder = static_cast<fl::i32>(PixelControllerT::kColorOrder);
    const u8 order[3] = {static_cast<u8>((sourceOrder >> 6) & 0x3),
                         static_cast<u8>((sourceOrder >> 3) & 0x3),
                         static_cast<u8>(sourceOrder & 0x3)};
    const u8 premix[3] = {pixels.mColorAdjustment.premixed.r,
                          pixels.mColorAdjustment.premixed.g,
                          pixels.mColorAdjustment.premixed.b};
    constexpr int kRun = 32;
    u8 raw[kRun * 3];
    u8* out = encoded.data();
    for (int left = pixels.size(); left > 0;) {
        const int n = left < kRun ? left : kRun;
        for (int i = 0; i < n; ++i) {
            raw[i * 3 + 0] = pixels.mData[0];
            raw[i * 3 + 1] = pixels.mData[1];
            raw[i * 3 + 2] = pixels.mData[2];
            pixels.stepDithering();
            pixels.advanceData();
        }
        if (ww) {
            convertWW(*rgbww, raw, n, premix, order, out);
        } else {
            convertW(*rgbw, raw, n, premix, order, out);
        }
        out += static_cast<fl::size>(n) * bytes;
        left -= n;
    }
}

template <typename PixelControllerT, typename Buffer>
void encode_ws2812_white_direct(PixelControllerT& pixels, const Rgbw& rgbw,
                                const Rgbww& rgbww, Buffer& encoded,
                                fl::size expectedSize) FL_NO_EXCEPT {
    encode_ws2812_white_direct(pixels, &rgbw, &rgbww, encoded, expectedSize);
}

enum class SlimBridgeDropReason : u8 {
    BufferInUse = 0,
    InvalidFrameSize = 1,
    AllocationFailed = 2,
    IncompleteEncode = 3,
};

#if FL_HAS_WARN
FL_NO_INLINE FL_COLD void warn_slim_bridge_drop(u8 reason) FL_NO_EXCEPT;
inline void warn_slim_bridge_drop(SlimBridgeDropReason reason) FL_NO_EXCEPT {
    warn_slim_bridge_drop(static_cast<u8>(reason));
}
#else
inline void warn_slim_bridge_drop(SlimBridgeDropReason) FL_NO_EXCEPT {}
#endif
} // namespace detail

/// How a SlimBridgeController reaches its driver. Specialized (not an
/// `if`) so the direct variant never names ChannelManager at all.
template <bool DIRECT_SHOW, bool BATCHED = false>
struct SlimBridgeShowPolicy;

/// Default: registered with ChannelManager, which owns enable/disable and
/// flushes every registered driver once at the end of FastLED.show().
template <bool BATCHED>
struct SlimBridgeShowPolicy<false, BATCHED> {
    template <typename DriverTraits>
    static void attach() FL_NO_EXCEPT { DriverTraits::registerWithManager(); }
    static bool enabled(IChannelDriver& driver) FL_NO_EXCEPT {
        return ChannelManager::registry().isDriverEnabled(driver);
    }
    /// An enabled driver that can take `data`, in priority order.
    static fl::shared_ptr<IChannelDriver> fallback(const IChannelDriver& wanted,
                                                   const ChannelDataPtr& data,
                                                   fl::span<u32, 2> lastWarnMs) FL_NO_EXCEPT {
#if FL_HAS_WARN
        return ChannelManager::registry().selectEnabledFallbackWithWarn(wanted, data, lastWarnMs);
#else
        (void)wanted;
        (void)lastWarnMs;
        return ChannelManager::registry().selectEnabledDriverForChannel(data);
#endif
    }
    static void afterEnqueue(IChannelDriver&) FL_NO_EXCEPT {}
    template <typename DriverTraits>
    static void endShow() FL_NO_EXCEPT {}
};

/// Immediate direct mode preserves backends that accept only one strip per
/// show(). There is no registry or runtime driver selection.
template <>
struct SlimBridgeShowPolicy<true, false> {
    template <typename DriverTraits>
    static void attach() FL_NO_EXCEPT {}
    static bool enabled(IChannelDriver&) FL_NO_EXCEPT { return true; }
    static fl::shared_ptr<IChannelDriver> fallback(const IChannelDriver&, const ChannelDataPtr&, fl::span<u32, 2>) FL_NO_EXCEPT { return {}; }
    static void afterEnqueue(IChannelDriver& driver) FL_NO_EXCEPT { driver.show(); }
    template <typename DriverTraits>
    static void endShow() FL_NO_EXCEPT {}
};

/// Batched direct mode is opt-in for drivers that consume a queued batch.
/// Flush after all strips enqueue and poll async completion before returning.
template <>
struct SlimBridgeShowPolicy<true, true> : SlimBridgeShowPolicy<true, false> {
    static void afterEnqueue(IChannelDriver&) FL_NO_EXCEPT {}
    template <typename DriverTraits>
    static void endShow() FL_NO_EXCEPT {
        // RMT4 supplies autonomous completion. Other batched drivers retain
        // the bounded synchronous fallback until they supply that capability.
        detail::show_batched_legacy<DriverTraits>(0);
    }
};

/// @brief Shared legacy `addLeds<>()` bridge controller over an `IChannelDriver`.
///
/// This is the driver-agnostic "slim bridge": a `CPixelLEDController` that
/// owns one `ChannelDataPtr`, builds it once at construction, and on every
/// `showPixels()` call re-encodes into that same buffer (no per-frame
/// allocation) and hands it to the driver named by `DriverTraits`.
///
/// `DriverTraits` contract (mirrors `fl::BusTraits<Bus::X>`, see
/// `fl/channels/bus_traits.h`):
///   - `static IChannelDriver& instance() FL_NO_EXCEPT;`
///       Meyers-singleton accessor for the concrete driver.
///   - `static void registerWithManager() FL_NO_EXCEPT;`
///       Registers `instance()` with `ChannelManager` at some priority.
///       MUST be idempotent -- called from every `SlimBridgeController`
///       instantiation's constructor. `fl::BusTraits<Bus::X>` (see
///       `fl/channels/bus_traits.h`) already satisfies this contract, so
///       any existing `BusTraits<Bus::X>` specialization can be passed
///       directly as `DriverTraits`.
///
/// @tparam DATA_PIN    GPIO data pin for the clockless chipset
/// @tparam TIMING      Compile-time chipset timing trait (see
///                     `fl/chipsets/chipset_timing_config.h`,
///                     `makeTimingConfig<TIMING>()`)
/// @tparam RGB_ORDER   Color byte ordering (RGB, GBR, etc.)
/// @tparam WAIT_TIME   Minimum inter-frame wait time in microseconds. If
///                     greater than the TIMING trait's `reset_us`, this
///                     folds into the built `ChannelData`'s timing so the
///                     driver honors the longer of the two (mirrors the
///                     historical `ClocklessIdf4` `reset_us` folding).
/// @tparam DriverTraits Trait type satisfying the contract documented above.
/// @tparam XTRA0       Legacy clockless trailing zero bits per byte, stored
///                     on the ChannelData for engines that honour it.
/// @tparam DIRECT_SHOW Bypass ChannelManager (see SlimBridgeShowPolicy).
///                     Defaults to the platform memory tier. Build overrides
///                     use FL_SLIM_BRIDGE_DIRECT_SHOW=0/1.
/// @tparam BATCHED_DIRECT_SHOW Flush direct drivers at endShowLeds(). Only
///                     enable for drivers that consume multiple queued strips.
template <int DATA_PIN, typename TIMING, EOrder RGB_ORDER, int WAIT_TIME, typename DriverTraits,
          int XTRA0 = 0, bool DIRECT_SHOW = SlimBridgeDirectShow<>::value,
          bool BATCHED_DIRECT_SHOW = false>
class SlimBridgeController : public CPixelLEDController<RGB_ORDER> {
    using Policy = SlimBridgeShowPolicy<DIRECT_SHOW, BATCHED_DIRECT_SHOW>;

public:
    /// Rebind only the bus; retain the compile-time chipset
    /// timing and slim storage rather than constructing a runtime Channel.
    template<Bus B>
    using WithBus = SlimBridgeController<DATA_PIN, TIMING, RGB_ORDER,
        WAIT_TIME, typename fl::conditional<B == Bus::AUTO, DriverTraits,
                                            BusTraits<B>>::type,
        XTRA0, DIRECT_SHOW, BATCHED_DIRECT_SHOW>;

    SlimBridgeController() FL_NO_EXCEPT {
        ChipsetTimingConfig timing = makeTimingConfig<TIMING>();
        // (A?) Fold WAIT_TIME (microseconds) into reset_us, mirroring the
        // historical ClocklessIdf4 behavior: the driver must honor whichever
        // is longer -- the chipset's own latch/reset requirement, or the
        // caller-requested minimum inter-frame wait.
        if (WAIT_TIME > 0 && static_cast<u32>(WAIT_TIME) > timing.reset_us) {
            timing.reset_us = static_cast<u32>(WAIT_TIME);
        }
        // A clockless controller bound to a unified parallel-IO bus needs
        // that engine's clockless pipeline linked (#4793).
        detail::enable_clockless<DriverTraits>();
        mData = ChannelData::create(DATA_PIN, timing, fl::vector_psram<u8>(),
                                     ChannelPixelFormat::RGB);
        FL_STATIC_ASSERT(XTRA0 >= 0 && XTRA0 <= 32, "XTRA0 out of range");
        if (XTRA0 != 0) {
            mData->setExtraZeroBitsPerByte(static_cast<u8>(XTRA0));
        }
        // Idempotent by contract -- safe to call from every instantiation's
        // constructor (mirrors ClocklessIdf5's registerWithManager() call).
        // A no-op in direct-show mode.
        Policy::template attach<DriverTraits>();
    }

    void init() FL_NO_EXCEPT override {}

    void endShowLeds(void* data) FL_NO_EXCEPT override {
        CPixelLEDController<RGB_ORDER>::endShowLeds(data);
        // FastLED enqueues every controller before calling any endShowLeds,
        // so the first direct controller flushes the complete parallel batch.
        Policy::template endShow<DriverTraits>();
    }

    /// @brief Expose the underlying `ChannelDataPtr` for conformance tests.
    const ChannelDataPtr& channelData() const FL_NO_EXCEPT { return mData; }

protected:
    void showPixels(PixelController<RGB_ORDER>& pixels) FL_NO_EXCEPT override {
        // (A1) Respect runtime driver enable/disable: ChannelManager is the
        // single source of truth. A disabled driver is never enqueued to (the
        // #2517 silent-drop failure mode); the frame goes to an enabled driver
        // that can handle it instead, with a warning naming the fix.
        fl::shared_ptr<IChannelDriver> fallback;
        IChannelDriver& wanted = DriverTraits::instance();
        if (!Policy::enabled(wanted)) {
#if FL_HAS_WARN
            static u32 sFallbackWarnMs[2] = {0, 0};
            fallback = Policy::fallback(wanted, mData, fl::span<u32, 2>(sFallbackWarnMs));
#else
            u32 unusedWarnMs[2] = {0, 0};
            fallback = Policy::fallback(wanted, mData, fl::span<u32, 2>(unusedWarnMs));
#endif
            if (!fallback) {
                return;
            }
        }
        IChannelDriver& driver = fallback ? *fallback : wanted;

        // Runtime routing can select a different driver while the previous
        // frame still owns this buffer. READY alone cannot release it.
        if (mData->isInUse() &&
            (!driver.waitForReady() || mData->isInUse())) {
            detail::warn_slim_bridge_drop(detail::SlimBridgeDropReason::BufferInUse);
            return;
        }

        // (A5) Publish the pixel byte layout without copying Rgbw/Rgbww
        // (avoids shared_ptr refcount churn on the steady-state RGB hot path).
        const Rgbww* const rgbwwCfg = this->rgbwwConfig();
        const Rgbw* const rgbwCfg = this->rgbwConfig();
        const bool hasRgbww = rgbwwCfg && rgbwwCfg->active();
        const bool hasRgbw = !hasRgbww && rgbwCfg && rgbwCfg->active();
        if (hasRgbww) {
            mData->setPixelFormat(ChannelPixelFormat::RGBWW);
        } else if (hasRgbw) {
            mData->setPixelFormat(ChannelPixelFormat::RGBW);
        } else {
            mData->setPixelFormat(ChannelPixelFormat::RGB);
        }

        const int pixelCount = pixels.size();
        const fl::size bytesPerPixel = channelPixelFormatBytesPerPixel(mData->getPixelFormat());
        if (pixelCount < 0 || bytesPerPixel == 0 ||
            static_cast<fl::size>(pixelCount) > static_cast<fl::size>(-1) / bytesPerPixel) {
            detail::reject_legacy_frame<DriverTraits>(0);
            detail::warn_slim_bridge_drop(detail::SlimBridgeDropReason::InvalidFrameSize);
            return;
        }
        const fl::size expectedSize = static_cast<fl::size>(pixelCount) * bytesPerPixel;
        auto &encoded = mData->getData();
        // Reserve the complete snapshot before modifying the old one. Byte-wise
        // geometric growth could fail partway through encoding and enqueue a
        // silently truncated frame; exact reservation also bounds peak heap.
        if (encoded.capacity() < expectedSize) {
            encoded.reserve(expectedSize);
            if (encoded.capacity() < expectedSize) {
                detail::reject_legacy_frame<DriverTraits>(0);
                detail::warn_slim_bridge_drop(detail::SlimBridgeDropReason::AllocationFailed);
                return;
            }
        }

        // Observe accepted frames only after allocation succeeds (e.g. feeding
        // ActiveStripTracker for stub/WASM channels).
        onBeforeEncode(pixels);

        // (A3) Re-encode into the same buffer every frame -- steady-state RGB
        // overwrites all expectedSize bytes directly without zero-fill (#5356).
        if (!hasRgbww && !hasRgbw) {
            detail::encode_ws2812_rgb_direct(pixels, encoded, expectedSize);
        } else {
            encoded.clear();
            detail::encode_ws2812_white_direct(pixels, rgbwCfg, rgbwwCfg,
                                               encoded, expectedSize);
        }
        if (encoded.size() != expectedSize) {
            encoded.clear();
            detail::reject_legacy_frame<DriverTraits>(0);
            detail::warn_slim_bridge_drop(detail::SlimBridgeDropReason::IncompleteEncode);
            return;
        }

        driver.enqueue(mData);
        Policy::afterEnqueue(driver);
    }

    /// Called once per accepted frame, after the enabled/ready gates pass and BEFORE the
    /// frame is encoded and enqueued. Default: no-op. Used by stub/WASM to feed ActiveStripTracker.
    virtual void onBeforeEncode(PixelController<RGB_ORDER>& pixels) FL_NO_EXCEPT { (void)pixels; }

private:
    ChannelDataPtr mData;
};

}  // namespace fl
