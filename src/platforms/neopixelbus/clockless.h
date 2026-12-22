#pragma once

// IWYU pragma: private

/// @file clockless.h
/// NeoPixelBus-based clockless controller implementation
/// 
/// This header provides a FastLED-compatible clockless controller that uses
/// the NeoPixelBus library as the underlying driver. This allows users
/// to leverage the extensive platform support and advanced features
/// of the NeoPixelBus library within the FastLED ecosystem.
///
/// Requirements:
/// - NeoPixelBus library must be included before FastLED
/// - The controller is only available when NeoPixelBus.h is detected

#include "fl/stl/has_include.h"

#ifndef FASTLED_USE_NEOPIXEL_BUS
#ifdef FASTLED_DOXYGEN
#define FASTLED_USE_NEOPIXEL_BUS 1
#else
#define FASTLED_USE_NEOPIXEL_BUS 0
#endif
#endif

#if FASTLED_USE_NEOPIXEL_BUS && !defined(FL_NEOPIXELBUS_HEADER_PROVIDED) && !FL_HAS_INCLUDE("NeoPixelBus.h")
#error "NeoPixelBus.h not found, disabling FASTLED_USE_NEOPIXEL_BUS"
#define FASTLED_USE_NEOPIXEL_BUS 0
#endif

#if FASTLED_USE_NEOPIXEL_BUS

#ifndef FL_NEOPIXELBUS_HEADER_PROVIDED
// IWYU pragma: begin_keep
#include <NeoPixelBus.h>
// IWYU pragma: end_keep
#endif
#include "fl/stl/memory.h"
#include "controller.h"
#include "pixel_controller.h"
#include "color.h"
#include "fastled_config.h"
#include "fl/chipsets/timing_traits.h"
#include "platforms/is_platform.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/type_traits.h"

#if defined(FL_NEOPIXELBUS_TEST_ESP32_CHANNELS)
#define FL_NEOPIXELBUS_ESP32_USE_RMT 1
#elif defined(FL_IS_ESP32)
// NeoPixelBus 2.8.x's NeoEsp32RmtMethod uses ESP-IDF's deprecated legacy
// driver/rmt.h, which is unavailable on ESP32-C6/H2 and triggers IDF 5.x's
// boot-time check_rmt_legacy_driver_conflict() abort when linked alongside
// FastLED's RMT5 / Arduino-ESP32 3.x driver_ng. Use RMT on IDF 4.x and
// NeoEsp32BitBang on IDF 5.x / C6 / H2.
#if (defined(ESP_IDF_VERSION_MAJOR) && (ESP_IDF_VERSION_MAJOR >= 5)) || \
    defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32H2)
#define FL_NEOPIXELBUS_ESP32_USE_RMT 0
#else
#define FL_NEOPIXELBUS_ESP32_USE_RMT 1
#endif
#else
#define FL_NEOPIXELBUS_ESP32_USE_RMT 0
#endif

namespace fl {

namespace detail {
#if FL_NEOPIXELBUS_ESP32_USE_RMT
inline u32& neoPixelBusEsp32ChannelMask() FL_NO_EXCEPT {
    static u32 sUsedChannels = 0;
    return sUsedChannels;
}

inline i32 allocateNeoPixelBusEsp32RmtChannel() FL_NO_EXCEPT {
    u32& mask = neoPixelBusEsp32ChannelMask();
    const i32 count = static_cast<i32>(NeoBusChannel_COUNT);
    for (i32 ch = 0; ch < count && ch < 32; ++ch) {
        const u32 bit = u32(1) << ch;
        if ((mask & bit) == 0) {
            mask |= bit;
            return ch;
        }
    }
    return -1;
}

inline void releaseNeoPixelBusEsp32RmtChannel(i32 ch) FL_NO_EXCEPT {
    if (ch < 0 || ch >= 32) {
        return;
    }
    neoPixelBusEsp32ChannelMask() &= ~(u32(1) << ch);
}
#endif
}  // namespace detail

// Timing classifier for NeoPixelBus fixed-bitrate methods (800 kHz = 1250 ns
// nominal, 400 kHz = 2500 ns nominal, ±12% tolerance). Out-of-band timings
// such as TIMING_UCS1912 (1600 ns) or 1600 kHz chipsets are classified as
// unsupported so NeoPixelBusMethodSelector rejects them at compile time.
template<typename TIMING>
struct NeoPixelBusTimingClass {
    static constexpr u32 kBitPeriodNs = TIMING::T1 + TIMING::T2 + TIMING::T3;
    static constexpr bool kIs800Kbps = (kBitPeriodNs >= 1100 && kBitPeriodNs <= 1400);
    static constexpr bool kIs400Kbps = (kBitPeriodNs >= 2200 && kBitPeriodNs <= 2800);
    static constexpr bool kIsSupported = kIs800Kbps || kIs400Kbps;
};

// Method selection keyed on TIMING bit period (800 kHz vs 400 kHz).
// Rejects unsupported clockless bit rates at compile time rather than
// silently running them at 800 kHz.
template<int DATA_PIN, typename TIMING = TIMING_WS2812_800KHZ>
struct NeoPixelBusMethodSelector {
    static constexpr u32 kBitPeriodNs = NeoPixelBusTimingClass<TIMING>::kBitPeriodNs;
    static constexpr bool kIs800Kbps = NeoPixelBusTimingClass<TIMING>::kIs800Kbps;
    static constexpr bool kIs400Kbps = NeoPixelBusTimingClass<TIMING>::kIs400Kbps;
    FL_STATIC_ASSERT(
        NeoPixelBusTimingClass<TIMING>::kIsSupported,
        "NeoPixelBus adapter only supports 800 kHz (1100-1400 ns) and 400 kHz (2200-2800 ns) clockless timings");

#if FL_NEOPIXELBUS_ESP32_USE_RMT
    using DefaultMethod = typename fl::conditional<
        kIs400Kbps, NeoEsp32RmtN400KbpsMethod, NeoEsp32RmtN800KbpsMethod>::type;
#elif defined(FL_IS_ESP32)
    using DefaultMethod = typename fl::conditional<
        kIs400Kbps, NeoEsp32BitBang400KbpsMethod, NeoEsp32BitBang800KbpsMethod>::type;
#elif defined(FL_IS_ESP8266)
    using DefaultMethod = typename fl::conditional<
        kIs400Kbps, NeoEsp8266Uart1400KbpsMethod, NeoEsp8266Uart1800KbpsMethod>::type;
#elif defined(FL_IS_AVR)
    using DefaultMethod = typename fl::conditional<
        kIs400Kbps, NeoAvr400KbpsMethod, NeoAvr800KbpsMethod>::type;
#elif defined(FL_IS_ARM)
    using DefaultMethod = typename fl::conditional<
        kIs400Kbps, NeoArm400KbpsMethod, NeoArm800KbpsMethod>::type;
#else
    FL_STATIC_ASSERT(kIs800Kbps,
        "NeoPixelBus fallback bit-bang method only supports 800 kHz timings");
    using DefaultMethod = NeoBitBangMethod;
#endif
};

// FastLED's PixelController<RGB_ORDER> already emits wire-ordered bytes
// via loadAndScaleRGB(&c0, &c1, &c2). Use NeoRgbFeature (identity wire order)
// so NeoPixelBus does not permute the color channels a second time.
template<EOrder RGB_ORDER>
struct NeoPixelBusColorFeature {
    using Type = NeoRgbFeature;
};

/// Generic template driver for NeoPixelBus-like clockless controllers
/// 
/// This template provides the core functionality for any NeoPixelBus-based
/// clockless controller. It handles the common patterns of initialization,
/// pixel conversion, and output while allowing for customization through
/// template parameters and virtual methods.
///
/// @tparam DATA_PIN the data pin for the LED strip
/// @tparam T1 timing parameter (ignored, for template compatibility)
/// @tparam T2 timing parameter (ignored, for template compatibility) 
/// @tparam T3 timing parameter (ignored, for template compatibility)
/// @tparam RGB_ORDER the RGB ordering for the LEDs (maps to NeoPixelBus color features)
/// @tparam XTRA0 extra parameter (ignored, for template compatibility)
/// @tparam FLIP flip parameter (ignored, for template compatibility)
/// @tparam WAIT_TIME wait time parameter (ignored, for template compatibility)
template <int DATA_PIN, typename TIMING, EOrder RGB_ORDER = GRB,
          int XTRA0 = 0, bool FLIP = false, int WAIT_TIME = 0>
class NeoPixelBusLikeClocklessT : public CPixelLEDController<RGB_ORDER> {
public:
    using ColorFeature = typename NeoPixelBusColorFeature<RGB_ORDER>::Type;
    using Method = typename NeoPixelBusMethodSelector<DATA_PIN, TIMING>::DefaultMethod;
    using BusType = NeoPixelBus<ColorFeature, Method>;
    using RgbwBusType = NeoPixelBus<NeoRgbwFeature, Method>;

private:
    fl::unique_ptr<BusType> mPixelBus;
    fl::unique_ptr<RgbwBusType> mRgbwPixelBus;
#if FL_NEOPIXELBUS_ESP32_USE_RMT
    i32 mEsp32RmtChannel;
#endif
    bool mInitialized;

public:
    /// Constructor - creates uninitialized controller
    NeoPixelBusLikeClocklessT() FL_NO_EXCEPT
        : mPixelBus(nullptr),
          mRgbwPixelBus(nullptr),
#if FL_NEOPIXELBUS_ESP32_USE_RMT
          mEsp32RmtChannel(-1),
#endif
          mInitialized(false) {}

    /// Destructor - automatic cleanup via unique_ptr
    virtual ~NeoPixelBusLikeClocklessT() {
        mPixelBus.reset();
        mRgbwPixelBus.reset();
#if FL_NEOPIXELBUS_ESP32_USE_RMT
        if (mEsp32RmtChannel >= 0) {
            detail::releaseNeoPixelBusEsp32RmtChannel(mEsp32RmtChannel);
            mEsp32RmtChannel = -1;
        }
#endif
    }

    /// Initialize the controller
    /// Creates the NeoPixelBus instance with appropriate color feature and method
    virtual void init() FL_NO_EXCEPT override {
        if (!mInitialized) {
#if FL_NEOPIXELBUS_ESP32_USE_RMT
            if (mEsp32RmtChannel < 0) {
                mEsp32RmtChannel = detail::allocateNeoPixelBusEsp32RmtChannel();
                if (mEsp32RmtChannel < 0) {
                    FL_WARN("No free ESP32 RMT channels available for NeoPixelBus controller on pin " << DATA_PIN);
                    return;
                }
            }
#endif
            if (this->getRgbw().active()) {
                mRgbwPixelBus = createRgbwPixelBus();
                if (!mRgbwPixelBus) {
                    FL_WARN("Failed to create RGBW NeoPixelBus instance");
                    return;
                }
                mRgbwPixelBus->Begin();
            } else {
                // Create NeoPixelBus instance
                // Note: numPixels will be set when FastLED calls setLeds()
                mPixelBus = createPixelBus();
                if (!mPixelBus) {
                    FL_WARN("Failed to create NeoPixelBus instance");
                    return;
                }
                mPixelBus->Begin();
            }
            mInitialized = true;

            // Allow derived classes to perform additional initialization
            onInitialized();
        }
    }

    /// Output pixels to the LED strip
    /// Converts FastLED pixel data to NeoPixelBus format and displays
    /// @param pixels the pixel controller containing LED data
    virtual void showPixels(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT override {
        if (!mInitialized) {
            return;
        }

        const Rgbw rgbw = this->getRgbw();
        if (rgbw.active()) {
            // Release RGB bus before acquiring the same channel for RGBW
            if (mPixelBus) {
                mPixelBus.reset();
            }
            if (!mRgbwPixelBus || mRgbwPixelBus->PixelCount() != pixels.size()) {
                mRgbwPixelBus.reset();
                mRgbwPixelBus = createRgbwPixelBus(pixels.size());
                if (!mRgbwPixelBus) {
                    FL_WARN("Failed to recreate RGBW NeoPixelBus with new size");
                    return;
                }
                mRgbwPixelBus->Begin();
            }

            beforeShow(pixels);
            convertAndSetRgbwPixels(pixels, rgbw);
            afterConversion(pixels);

            if (mRgbwPixelBus->CanShow()) {
                mRgbwPixelBus->Show();
            }

            afterShow(pixels);
            return;
        }

        // Release RGBW bus if previously active
        if (mRgbwPixelBus) {
            mRgbwPixelBus.reset();
        }

        // Update strip length if needed
        if (!mPixelBus || mPixelBus->PixelCount() != pixels.size()) {
            // Recreate bus with new pixel count
            mPixelBus.reset();
            mPixelBus = createPixelBus(pixels.size());
            if (!mPixelBus) {
                FL_WARN("Failed to recreate NeoPixelBus with new size");
                return;
            }
            mPixelBus->Begin();
        }
        
        // Allow derived classes to perform pre-show operations
        beforeShow(pixels);
        
        // Convert FastLED pixel data to NeoPixelBus format
        convertAndSetPixels(pixels);
        
        // Allow derived classes to perform post-conversion operations
        afterConversion(pixels);
        
        // Check if we can show (not busy)
        if (mPixelBus->CanShow()) {
            // Output to LEDs via NeoPixelBus library
            mPixelBus->Show();
        }
        
        // Allow derived classes to perform post-show operations
        afterShow(pixels);
    }

protected:
    /// Get the NeoPixelBus instance (for derived classes)
    BusType* getPixelBus() const FL_NO_EXCEPT {
        return mPixelBus.get();
    }

    /// Get the RGBW NeoPixelBus instance (when getRgbw().active())
    RgbwBusType* getRgbwPixelBus() const FL_NO_EXCEPT {
        return mRgbwPixelBus.get();
    }
    
    /// Check if the controller is initialized
    bool isInitialized() const FL_NO_EXCEPT {
        return mInitialized;
    }
    
    /// Create the NeoPixelBus instance
    /// Override this in derived classes to customize bus creation
    /// @param pixelCount number of pixels (0 for default)
    /// @return unique pointer to the created bus
    virtual fl::unique_ptr<BusType> createPixelBus(u16 pixelCount = 0) FL_NO_EXCEPT {
#if FL_NEOPIXELBUS_ESP32_USE_RMT
        if (mEsp32RmtChannel < 0) {
            return nullptr;
        }
        return fl::make_unique<BusType>(
            pixelCount, DATA_PIN, static_cast<NeoBusChannel>(mEsp32RmtChannel));
#else
        return fl::make_unique<BusType>(pixelCount, DATA_PIN);
#endif
    }

    /// Create the 4-channel RGBW NeoPixelBus instance (for WS2814 / setRgbw())
    virtual fl::unique_ptr<RgbwBusType> createRgbwPixelBus(u16 pixelCount = 0) FL_NO_EXCEPT {
#if FL_NEOPIXELBUS_ESP32_USE_RMT
        if (mEsp32RmtChannel < 0) {
            return nullptr;
        }
        return fl::make_unique<RgbwBusType>(
            pixelCount, DATA_PIN, static_cast<NeoBusChannel>(mEsp32RmtChannel));
#else
        return fl::make_unique<RgbwBusType>(pixelCount, DATA_PIN);
#endif
    }
    
    /// Called after successful initialization
    /// Override in derived classes for additional setup
    virtual void onInitialized() FL_NO_EXCEPT {
        // Default: no additional initialization
    }
    
    /// Called before showing pixels
    /// Override in derived classes for pre-show operations
    /// @param pixels the pixel controller containing LED data
    virtual void beforeShow(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        // Default: no pre-show operations
    }
    
    /// Convert and set pixels in the NeoPixelBus instance
    /// Override in derived classes to customize pixel conversion
    /// @param pixels the pixel controller containing LED data
    virtual void convertAndSetPixels(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        auto iterator = pixels.as_iterator(RgbwInvalid());
        for (int i = 0; iterator.has(1); ++i) {
            u8 r, g, b;
            iterator.loadAndScaleRGB(&r, &g, &b);
            
            // Convert to NeoPixelBus color type
            RgbColor color(r, g, b);
            mPixelBus->SetPixelColor(i, color);
            
            iterator.advanceData();
        }
    }

    /// Convert and set 4-channel RGBW pixels when getRgbw().active()
    virtual void convertAndSetRgbwPixels(PixelController<RGB_ORDER> &pixels, const Rgbw &rgbw) FL_NO_EXCEPT {
        auto iterator = pixels.as_iterator(rgbw);
        for (int i = 0; iterator.has(1); ++i) {
            u8 c0, c1, c2, c3;
            iterator.loadAndScaleRGBW(&c0, &c1, &c2, &c3);
            RgbwColor color(c0, c1, c2, c3);
            mRgbwPixelBus->SetPixelColor(i, color);
            iterator.advanceData();
        }
    }
    
    /// Called after pixel conversion but before show()
    /// Override in derived classes for post-conversion operations
    /// @param pixels the pixel controller containing LED data
    virtual void afterConversion(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        // Default: no post-conversion operations
    }
    
    /// Called after showing pixels
    /// Override in derived classes for post-show operations
    /// @param pixels the pixel controller containing LED data
    virtual void afterShow(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        // Default: no post-show operations
    }
};

/// WS2812/NeoPixel clockless controller using NeoPixelBus library as the underlying driver
/// 
/// This controller follows the standard FastLED clockless controller template signature
/// and provides duck typing compatibility with other FastLED clockless controllers.
/// The timing parameters (T1, T2, T3) are ignored since NeoPixelBus handles
/// timing internally with platform-specific optimizations.
///
/// @tparam DATA_PIN the data pin for the LED strip
/// @tparam T1 timing parameter (ignored, for template compatibility)
/// @tparam T2 timing parameter (ignored, for template compatibility) 
/// @tparam T3 timing parameter (ignored, for template compatibility)
/// @tparam RGB_ORDER the RGB ordering for the LEDs (maps to NeoPixelBus color features)
/// @tparam XTRA0 extra parameter (ignored, for template compatibility)
/// @tparam FLIP flip parameter (ignored, for template compatibility)
/// @tparam WAIT_TIME wait time parameter (ignored, for template compatibility)
/// @see https://github.com/Makuna/NeoPixelBus
template <int DATA_PIN, typename TIMING, EOrder RGB_ORDER = GRB,
          int XTRA0 = 0, bool FLIP = false, int WAIT_TIME = 0>
class NeoPixelBusClocklessController
    : public NeoPixelBusLikeClocklessT<DATA_PIN, TIMING, RGB_ORDER, XTRA0, FLIP, WAIT_TIME> {
public:
    /// Constructor - creates uninitialized controller
    NeoPixelBusClocklessController() = default;

    /// Destructor - automatic cleanup via base class
    ~NeoPixelBusClocklessController() = default;

    // The base class NeoPixelBusLikeClocklessT provides all the default functionality
    // This class can be extended to add WS2812-specific customizations if needed
};

#ifndef FL_CLOCKLESS_CONTROLLER_DEFINED
#define FL_CLOCKLESS_CONTROLLER_DEFINED 1
#endif

/// RGBW variant controller using NeoPixelBus with white channel support
/// 
/// This controller provides RGBW support with proper white channel extraction.
/// It automatically extracts white from RGB components to optimize color output.
///
/// @tparam DATA_PIN the data pin for the LED strip
/// @tparam T1 timing parameter (ignored, for template compatibility)
/// @tparam T2 timing parameter (ignored, for template compatibility) 
/// @tparam T3 timing parameter (ignored, for template compatibility)
/// @tparam RGB_ORDER the RGB ordering for the LEDs
template <int DATA_PIN, typename TIMING, EOrder RGB_ORDER = GRB,
          int XTRA0 = 0, bool FLIP = false, int WAIT_TIME = 0>
class NeoPixelBusRGBWController : public CPixelLEDController<RGB_ORDER> {
public:
    using Method = typename NeoPixelBusMethodSelector<DATA_PIN, TIMING>::DefaultMethod;
    // PixelController<RGB_ORDER> already emits wire-ordered RGB bytes; use
    // identity wire order (NeoRgbwFeature) so bytes are not permuted twice.
    using BusType = NeoPixelBus<NeoRgbwFeature, Method>;

private:
    fl::unique_ptr<BusType> mPixelBus;
#if FL_NEOPIXELBUS_ESP32_USE_RMT
    i32 mEsp32RmtChannel;
#endif
    bool mInitialized;

    fl::unique_ptr<BusType> createRgbwBus(u16 pixelCount) FL_NO_EXCEPT {
#if FL_NEOPIXELBUS_ESP32_USE_RMT
        if (mEsp32RmtChannel < 0) {
            return nullptr;
        }
        return fl::make_unique<BusType>(
            pixelCount, DATA_PIN, static_cast<NeoBusChannel>(mEsp32RmtChannel));
#else
        return fl::make_unique<BusType>(pixelCount, DATA_PIN);
#endif
    }

public:
    /// Constructor - creates uninitialized controller
    NeoPixelBusRGBWController() FL_NO_EXCEPT
        : mPixelBus(nullptr),
#if FL_NEOPIXELBUS_ESP32_USE_RMT
          mEsp32RmtChannel(-1),
#endif
          mInitialized(false) {}

    /// Destructor - automatic cleanup via unique_ptr
    virtual ~NeoPixelBusRGBWController() {
        mPixelBus.reset();
#if FL_NEOPIXELBUS_ESP32_USE_RMT
        if (mEsp32RmtChannel >= 0) {
            detail::releaseNeoPixelBusEsp32RmtChannel(mEsp32RmtChannel);
            mEsp32RmtChannel = -1;
        }
#endif
    }

    /// Initialize the controller
    virtual void init() FL_NO_EXCEPT override {
        if (!mInitialized) {
#if FL_NEOPIXELBUS_ESP32_USE_RMT
            if (mEsp32RmtChannel < 0) {
                mEsp32RmtChannel = detail::allocateNeoPixelBusEsp32RmtChannel();
                if (mEsp32RmtChannel < 0) {
                    FL_WARN("No free ESP32 RMT channels available for RGBW NeoPixelBus controller on pin " << DATA_PIN);
                    return;
                }
            }
#endif
            mPixelBus = createRgbwBus(0);
            if (!mPixelBus) {
                FL_WARN("Failed to create RGBW NeoPixelBus instance");
                return;
            }

            mPixelBus->Begin();
            mInitialized = true;

            onInitialized();
        }
    }

    /// Output pixels to the LED strip with RGBW conversion
    virtual void showPixels(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT override {
        if (!mPixelBus || !mInitialized) {
            return;
        }

        // Update strip length if needed
        if (mPixelBus->PixelCount() != pixels.size()) {
            mPixelBus.reset();
            mPixelBus = createRgbwBus(pixels.size());
            if (!mPixelBus) {
                FL_WARN("Failed to recreate RGBW NeoPixelBus with new size");
                return;
            }
            mPixelBus->Begin();
        }
        
        beforeShow(pixels);
        convertAndSetPixels(pixels);
        afterConversion(pixels);
        
        if (mPixelBus->CanShow()) {
            mPixelBus->Show();
        }
        
        afterShow(pixels);
    }

protected:
    /// Get the NeoPixelBus instance (for derived classes)
    BusType* getPixelBus() const FL_NO_EXCEPT {
        return mPixelBus.get();
    }
    
    /// Check if the controller is initialized
    bool isInitialized() const FL_NO_EXCEPT {
        return mInitialized;
    }
    
    /// Called after successful initialization
    virtual void onInitialized() FL_NO_EXCEPT {
        // Default: no additional initialization
    }
    
    /// Called before showing pixels
    virtual void beforeShow(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        // Default: no pre-show operations
    }
    
    /// Convert RGB to RGBW with white channel extraction
    virtual void convertAndSetPixels(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        auto iterator = pixels.as_iterator(RgbwInvalid());
        for (int i = 0; iterator.has(1); ++i) {
            u8 r, g, b;
            iterator.loadAndScaleRGB(&r, &g, &b);
            
            // Extract white component (simple algorithm - minimum of RGB)
            u8 white = fl::min(r, fl::min(g, b));
            r -= white; 
            g -= white; 
            b -= white;
            
            // Convert to NeoPixelBus RGBW color type
            RgbwColor color(r, g, b, white);
            mPixelBus->SetPixelColor(i, color);
            
            iterator.advanceData();
        }
    }
    
    /// Called after pixel conversion but before show()
    virtual void afterConversion(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        // Default: no post-conversion operations
    }
    
    /// Called after showing pixels
    virtual void afterShow(PixelController<RGB_ORDER> &pixels) FL_NO_EXCEPT {
        // Default: no post-show operations
    }
};

} // namespace fl

#endif  // FASTLED_USE_NEOPIXEL_BUS 
