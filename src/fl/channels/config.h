#pragma once

#include "crgb.h"  // IWYU pragma: keep
#include "fl/gfx/rgbw.h"  // IWYU pragma: keep
#include "fl/stl/span.h"
#include "fl/stl/vector.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/variant.h"
#include "fl/math/screenmap.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/chipsets/clockless_encoder.h"
#include "fl/chipsets/spi.h"
#include "fl/gfx/eorder.h"
#include "fl/channels/options.h"
#include "fl/spi_bus.h"
#include "fl/stl/optional.h"
#include "fl/stl/string.h"  // fl::string must be complete for Optional<fl::string> below  // IWYU pragma: keep
#include "color.h"  // IWYU pragma: keep
#include "dither_mode.h"  // IWYU pragma: keep
#include "fl/stl/noexcept.h"
#include "fl/stl/compiler_control.h"

namespace fl {

/// @brief Clockless chipset configuration (single data pin)
///
/// Used for timing-sensitive LED protocols like WS2812, SK6812, APA106, etc.
/// These chipsets encode data using precise nanosecond timing on a single data line.
///
/// Carries three concerns as peer fields:
///   - `pin`     — GPIO data pin
///   - `timing`  — bit-period timing (T1/T2/T3/RESET)
///   - `encoder` — byte-level encoding pipeline (WS2812 vs UCS7604 variants)
struct ClocklessChipset {
    int pin;                        ///< GPIO data pin
    ChipsetTimingConfig timing;     ///< T1/T2/T3 timing parameters
    ClocklessEncoder encoder;       ///< Byte-level encoding pipeline (default: WS2812)

    /// @brief Constructor with explicit encoder
    constexpr ClocklessChipset(int pin, const ChipsetTimingConfig& timing,
                               ClocklessEncoder encoder) FL_NO_EXCEPT
        : pin(pin), timing(timing), encoder(encoder) {}

    /// @brief Constructor (encoder defaults to WS2812)
    constexpr ClocklessChipset(int pin, const ChipsetTimingConfig& timing) FL_NO_EXCEPT
        : pin(pin), timing(timing), encoder(ClocklessEncoder::CLOCKLESS_ENCODER_WS2812) {}

    /// @brief Default constructor
    constexpr ClocklessChipset() FL_NO_EXCEPT
        : pin(-1), timing(0, 0, 0, 0), encoder(ClocklessEncoder::CLOCKLESS_ENCODER_WS2812) {}

    /// @brief Copy constructor
    ClocklessChipset(const ClocklessChipset&) FL_NO_EXCEPT = default;

    /// @brief Move constructor
    ClocklessChipset(ClocklessChipset&&) FL_NO_EXCEPT = default;

    /// @brief Copy assignment
    ClocklessChipset& operator=(const ClocklessChipset&) FL_NO_EXCEPT = default;

    /// @brief Move assignment
    ClocklessChipset& operator=(ClocklessChipset&&) FL_NO_EXCEPT = default;

    /// @brief Equality operator
    bool operator==(const ClocklessChipset& other) const FL_NO_EXCEPT {
        return pin == other.pin &&
               timing == other.timing &&
               encoder == other.encoder;
    }

    /// @brief Inequality operator
    bool operator!=(const ClocklessChipset& other) const FL_NO_EXCEPT {
        return !(*this == other);
    }
};

/// @brief Build a `ClocklessChipset` from a compile-time TIMING trait
///
/// Collapses the historical two-step pattern:
/// ```cpp
/// auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
/// fl::ClocklessChipset chipset(PIN, timing);
/// ```
/// into a single expression:
/// ```cpp
/// auto chipset = fl::makeClockless<fl::TIMING_WS2812_800KHZ>(PIN);
/// ```
///
/// The encoder selector is extracted from the TIMING trait via `encoder_for<>()`:
/// timings with a static `ENCODER` member (e.g., `TIMING_UCS7604_800KHZ`) yield
/// that encoder; others default to `CLOCKLESS_ENCODER_WS2812`.
///
/// @tparam TIMING Compile-time chipset timing trait (e.g., `TIMING_WS2812_800KHZ`)
/// @param  pin    GPIO data pin
template <typename TIMING>
constexpr ClocklessChipset makeClockless(int pin) FL_NO_EXCEPT {
    return ClocklessChipset(pin, makeTimingConfig<TIMING>(), encoder_for<TIMING>());
}

/// @brief SPI chipset configuration (data + clock pins)
///
/// Used for clock-based LED protocols like APA102, SK9822, HD108, WS2801, etc.
/// These chipsets use explicit clock and data lines for synchronous transmission.
struct SpiChipsetConfig {
    int dataPin;                    ///< GPIO data pin (MOSI)
    int clockPin;                   ///< GPIO clock pin (SCK)
    SpiEncoder timing;              ///< SPI encoder configuration
    Esp32SpiBus spiBus;             ///< ESP-IDF host override, or AUTO

    /// @brief Constructor
    SpiChipsetConfig(int dataPin, int clockPin, const SpiEncoder& timing,
                     Esp32SpiBus spiBus = Esp32SpiBus::AUTO) FL_NO_EXCEPT
        : dataPin(dataPin), clockPin(clockPin), timing(timing), spiBus(spiBus) {}

    /// @brief Default constructor (requires explicit protocol specification)
    /// @note Protocol defaults to APA102 as a reasonable fallback
    SpiChipsetConfig() FL_NO_EXCEPT : dataPin(-1), clockPin(-1), timing{fl::SpiChipset::APA102, 6000000}, spiBus(Esp32SpiBus::AUTO) {}

    /// @brief Copy constructor
    SpiChipsetConfig(const SpiChipsetConfig&) FL_NO_EXCEPT = default;

    /// @brief Move constructor
    SpiChipsetConfig(SpiChipsetConfig&&) FL_NO_EXCEPT = default;

    /// @brief Copy assignment
    SpiChipsetConfig& operator=(const SpiChipsetConfig&) FL_NO_EXCEPT = default;

    /// @brief Move assignment
    SpiChipsetConfig& operator=(SpiChipsetConfig&&) FL_NO_EXCEPT = default;

    /// @brief Equality operator
    bool operator==(const SpiChipsetConfig& other) const FL_NO_EXCEPT {
        return dataPin == other.dataPin &&
               clockPin == other.clockPin &&
               timing == other.timing &&
               spiBus == other.spiBus;
    }

    /// @brief Inequality operator
    bool operator!=(const SpiChipsetConfig& other) const FL_NO_EXCEPT {
        return !(*this == other);
    }
};

/// @brief Variant type that holds either a clockless or SPI chipset configuration
///
/// This allows ChannelConfig to support both chipset types with compile-time type safety
/// and runtime polymorphism via the visitor pattern.
///
/// @example
/// ```cpp
/// // Clockless chipset (WS2812)
/// ChipsetVariant clockless = ClocklessChipset(5, makeTimingConfig<TIMING_WS2812_800KHZ>());
///
/// // SPI chipset (APA102)
/// ChipsetVariant spi = SpiChipsetConfig(23, 18, SpiEncoder::apa102());
/// ```
using ChipsetVariant = fl::variant<ClocklessChipset, SpiChipsetConfig>;

/// @brief Configuration for a single LED channel
///
/// Contains all settings typically configured via FastLED.addLeds<>().set...() methods:
/// - LED data array and count
/// - Chipset configuration (clockless or SPI)
/// - Color correction and temperature
/// - Dithering mode
/// - RGBW conversion settings
namespace detail {
// Share non-trivial member construction; only the concrete chipset is built
// inline after these constructors return.
struct ChannelConfigMembers {
    FL_NO_INLINE ChannelConfigMembers(fl::span<CRGB>, EOrder) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfigMembers(fl::span<CRGB>, EOrder, const ChannelOptions&) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfigMembers(const fl::string&, fl::span<CRGB>, EOrder) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfigMembers(const fl::string&, fl::span<CRGB>, EOrder,
                         const ChannelOptions&) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfigMembers(const ChannelConfigMembers&) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfigMembers(ChannelConfigMembers&&) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfigMembers& operator=(const ChannelConfigMembers&) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfigMembers& operator=(ChannelConfigMembers&&) FL_NO_EXCEPT;
    FL_NO_INLINE ~ChannelConfigMembers() FL_NO_EXCEPT;

    fl::span<CRGB> mLeds;
    EOrder rgb_order = RGB;
    ChannelOptions options;
    fl::ScreenMap mScreenMap;
    fl::optional<fl::string> mName;
};
} // namespace detail

struct ChannelConfig : detail::ChannelConfigMembers {

    // ========== New Variant-Based Constructors ==========

    /// @brief Named constructor with chipset variant
    /// @param name User-specified channel name
    /// @param chipset Chipset configuration (clockless or SPI)
    /// @param leds LED data array
    /// @param rgbOrder RGB channel ordering
    /// @param options Channel options (correction, temperature, dither, affinity)
    ChannelConfig(const fl::string& name, const ChipsetVariant& chipset, fl::span<CRGB> leds,
                  EOrder rgbOrder = RGB, const ChannelOptions& options = ChannelOptions()) FL_NO_EXCEPT;

    /// @brief Primary constructor with chipset variant
    /// @param chipset Chipset configuration (clockless or SPI)
    /// @param leds LED data array
    /// @param rgbOrder RGB channel ordering
    /// @param options Channel options (correction, temperature, dither, affinity)
    FASTLED_FORCE_INLINE ChannelConfig(const ChipsetVariant& chipset, fl::span<CRGB> leds,
                  EOrder rgbOrder = RGB) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder), chipset(chipset) {}
    FASTLED_FORCE_INLINE ChannelConfig(const ChipsetVariant& chipset, fl::span<CRGB> leds,
                  EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder, options), chipset(chipset) {}

    FASTLED_FORCE_INLINE ChannelConfig(const ClocklessChipset& clockless, fl::span<CRGB> leds,
                  EOrder rgbOrder = RGB) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder), chipset(clockless) {}
    FASTLED_FORCE_INLINE ChannelConfig(const ClocklessChipset& clockless, fl::span<CRGB> leds,
                  EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder, options), chipset(clockless) {}

    FASTLED_FORCE_INLINE ChannelConfig(const SpiChipsetConfig& spi, fl::span<CRGB> leds,
                  EOrder rgbOrder = RGB) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder), chipset(spi) {}
    FASTLED_FORCE_INLINE ChannelConfig(const SpiChipsetConfig& spi, fl::span<CRGB> leds,
                  EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder, options), chipset(spi) {}

    // ========== Backwards-Compatible Constructors (Deprecated) ==========

    /// @brief Template constructor with TIMING type (backwards compatibility)
    /// @deprecated Use ClocklessChipset constructor instead
    /// @note This constructor creates a ClocklessChipset internally
    template<typename TIMING>
    FASTLED_FORCE_INLINE ChannelConfig(int pin, fl::span<CRGB> leds, EOrder rgbOrder = RGB)
        FL_NO_EXCEPT : ChannelConfig(makeClockless<TIMING>(pin), leds, rgbOrder) {}
    template<typename TIMING>
    FASTLED_FORCE_INLINE ChannelConfig(int pin, fl::span<CRGB> leds, EOrder rgbOrder,
                                      const ChannelOptions& options)
        FL_NO_EXCEPT : ChannelConfig(makeClockless<TIMING>(pin), leds, rgbOrder, options) {}

    FASTLED_FORCE_INLINE ChannelConfig(int pin, const ChipsetTimingConfig& timing,
                  fl::span<CRGB> leds, EOrder rgbOrder = RGB) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder), chipset(ClocklessChipset(pin, timing)) {}
    FASTLED_FORCE_INLINE ChannelConfig(int pin, const ChipsetTimingConfig& timing,
                  fl::span<CRGB> leds, EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder, options), chipset(ClocklessChipset(pin, timing)) {}

    // Copy constructor (needed because of variant)
    ChannelConfig(const ChannelConfig& other) FL_NO_EXCEPT;

    // Move constructor (needed because of variant)
    ChannelConfig(ChannelConfig&& other) FL_NO_EXCEPT;
    ~ChannelConfig() FL_NO_EXCEPT;

    FL_NO_INLINE ChannelConfig& operator=(const ChannelConfig&) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelConfig& operator=(ChannelConfig&&) FL_NO_EXCEPT;

    // ========== Accessors ==========

    /// @brief Get the chipset configuration variant
    const ChipsetVariant& getChipset() const FL_NO_EXCEPT { return chipset; }

    /// @brief Check if this is a clockless chipset
    bool isClockless() const FL_NO_EXCEPT { return chipset.is<ClocklessChipset>(); }

    /// @brief Check if this is an SPI chipset
    bool isSpi() const FL_NO_EXCEPT { return chipset.is<SpiChipsetConfig>(); }

    /// @brief Get clockless chipset (returns nullptr if not clockless)
    const ClocklessChipset* getClocklessChipset() const FL_NO_EXCEPT { return chipset.ptr<ClocklessChipset>(); }

    /// @brief Get SPI chipset (returns nullptr if not SPI)
    const SpiChipsetConfig* getSpiChipset() const FL_NO_EXCEPT { return chipset.ptr<SpiChipsetConfig>(); }

    /// @brief Get data pin (works for both clockless and SPI)
    int getDataPin() const FL_NO_EXCEPT;

    /// @brief Get clock pin (returns -1 for clockless chipsets)
    int getClockPin() const FL_NO_EXCEPT;

    /// @brief Set screen map for JS canvas visualization
    /// @param map ScreenMap with LED positions
    void setScreenMap(const fl::ScreenMap& map) FL_NO_EXCEPT { mScreenMap = map; }

    /// @brief Get screen map for JS canvas visualization
    /// @return Reference to current screen map
    const fl::ScreenMap& getScreenMap() const FL_NO_EXCEPT { return mScreenMap; }

    /// @brief Check if screen map is configured
    /// @return true if screen map has been set with LEDs
    bool hasScreenMap() const FL_NO_EXCEPT { return mScreenMap.getLength() > 0; }

    // Only trivial chipset construction remains at the inline seam.
    ChipsetVariant chipset;
};

FASTLED_SHARED_PTR_STRUCT(ChannelConfig);

namespace detail {
/// Copy a clockless chipset field by field. GCC does not fold `encoder` through
/// a whole-struct copy of a constant, which left `FastLED.add<Bus>()` linking
/// every pixel encoder (#5753). A user-written copy constructor would also fold,
/// but the type would no longer be trivially copyable.
FASTLED_FORCE_INLINE ClocklessChipset copyChipset(const ClocklessChipset& c) FL_NO_EXCEPT {
    return ClocklessChipset(c.pin, c.timing, c.encoder);
}
FASTLED_FORCE_INLINE const SpiChipsetConfig& copyChipset(const SpiChipsetConfig& c) FL_NO_EXCEPT {
    return c;
}
} // namespace detail

/// @brief Strongly-typed channel configuration with compile-time chipset family.
///
/// `ChannelConfigOf<Chipset>` is the Phase 3b (issue #2428) templated form of
/// `ChannelConfig`. It carries the same payload as a `ChannelConfig` but encodes
/// the chipset family (`ClocklessChipset` or `SpiChipsetConfig`) as a template
/// parameter so that `FastLED.add<Bus, Chipset>(cfg)` can:
///
///  - Deduce `Chipset` from the configuration without a runtime variant probe.
///  - `static_assert` that the named `Bus` supports `Chipset` at compile time
///    via `BusSupports<B, Chipset>`.
///  - Reject nonsense combinations (e.g. clockless config routed to an
///    SPI-only bus) at compile time rather than at runtime.
///
/// Implicit conversions to/from the non-template `ChannelConfig` preserve
/// backward compatibility -- existing `Channel::create(cfg)` callers and the
/// non-template `FastLED.add(cfg)` overloads continue to work unchanged.
///
/// @tparam Chipset One of `fl::ClocklessChipset` or `fl::SpiChipsetConfig`.
template<typename Chipset>
struct ChannelConfigOf : detail::ChannelConfigMembers {
    /// @brief Construct from a typed chipset, LEDs span, and optional metadata.
    ChannelConfigOf(const Chipset& chipset, fl::span<CRGB> leds,
                    EOrder rgbOrder = RGB) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder), chipset(detail::copyChipset(chipset)) {}
    ChannelConfigOf(const Chipset& chipset, fl::span<CRGB> leds,
                    EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
        : ChannelConfigMembers(leds, rgbOrder, options), chipset(detail::copyChipset(chipset)) {}
    ChannelConfigOf(const fl::string& name, const Chipset& chipset,
                    fl::span<CRGB> leds, EOrder rgbOrder = RGB) FL_NO_EXCEPT
        : ChannelConfigMembers(name, leds, rgbOrder), chipset(detail::copyChipset(chipset)) {}
    ChannelConfigOf(const fl::string& name, const Chipset& chipset,
                    fl::span<CRGB> leds, EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
        : ChannelConfigMembers(name, leds, rgbOrder, options), chipset(detail::copyChipset(chipset)) {}

    /// @brief Implicit conversion to the type-erased `ChannelConfig` so the
    ///        existing non-template `Channel::create()` factory accepts a
    ///        templated config without any per-call-site change.
    FL_NO_INLINE operator ChannelConfig() const FL_NO_EXCEPT {
        ChannelConfig cfg(chipset, mLeds, rgb_order, options);
        cfg.mScreenMap = mScreenMap;
        if (mName.has_value()) {
            cfg.mName = mName;
        }
        return cfg;
    }

    /// @brief Convenience: build the erased form by value (handy in templates
    ///        where the implicit conversion is suppressed by overload rules).
    ChannelConfig toErased() const FL_NO_EXCEPT { return static_cast<ChannelConfig>(*this); }

    // ---- Data members (mirror ChannelConfig, but with typed `chipset`) ----

    /// Typed chipset configuration. No variant -- the `Chipset` template
    /// parameter is the source of truth.
    Chipset chipset;


};

/// @brief Multi-channel LED configuration
///
/// Stores shared pointers to ChannelConfig objects for managing multiple channels.
///
/// @example
/// ```cpp
/// MultiChannelConfig config;
/// auto channel1 = fl::make_shared<ChannelConfig>(pin1, timing);
/// auto channel2 = fl::make_shared<ChannelConfig>(pin2, timing);
/// config.add(channel1);
/// config.add(channel2);
/// ```
struct MultiChannelConfig {
    MultiChannelConfig() FL_NO_EXCEPT = default;
    MultiChannelConfig(const MultiChannelConfig&) FL_NO_EXCEPT = default;
    MultiChannelConfig(MultiChannelConfig&&) FL_NO_EXCEPT = default;

    MultiChannelConfig(fl::span<ChannelConfigPtr> channels) FL_NO_EXCEPT : mChannels(channels.begin(), channels.end()) {}
    MultiChannelConfig(fl::initializer_list<ChannelConfigPtr> channels) FL_NO_EXCEPT : mChannels(channels.begin(), channels.end()) {}

    /// @brief Construct from span of ChannelConfig (copies to shared_ptr internally)
    /// @param channels Span of ChannelConfig objects to copy
    MultiChannelConfig(fl::span<ChannelConfig> channels) FL_NO_EXCEPT;

    /// @brief Construct from initializer list of ChannelConfig (copies to shared_ptr internally)
    /// @param channels Initializer list of ChannelConfig objects to copy
    MultiChannelConfig(fl::initializer_list<ChannelConfig> channels) FL_NO_EXCEPT;

    MultiChannelConfig& operator=(const MultiChannelConfig&) FL_NO_EXCEPT = default;
    MultiChannelConfig& operator=(MultiChannelConfig&&) FL_NO_EXCEPT = default;
    ~MultiChannelConfig() FL_NO_EXCEPT = default;

    /// Add a channel configuration to the multi-channel config
    /// @param channel shared pointer to the channel configuration to add
    /// @returns reference to this object for method chaining
    MultiChannelConfig& add(ChannelConfigPtr channel) FL_NO_EXCEPT;

    /// Vector of shared pointers to channel configurations
    fl::vector<ChannelConfigPtr> mChannels;
};

}
