#pragma once

#include "fl/system/fastled.h"

#include "pixeltypes.h"
#include "fl/gfx/rgbw.h"
#include "fl/channels/cled_controller.h"  // IWYU pragma: keep  (controller_unscaled_power_mW)
#include "fl/stl/noexcept.h"

/// @file power_mgt.h
/// Functions to limit the power used by FastLED



/// @defgroup Power Power Management Functions
/// Functions to limit the amount of power used by FastLED
/// @{


/// @defgroup PowerModel LED Power Consumption Models
/// Configurable power consumption models for different LED types
/// @{

/// RGB LED power consumption model
/// Used for standard 3-channel LEDs (WS2812, WS2812B, APA102, etc.)
///
/// The model carries the brightness-to-power response exponent alongside
/// the per-channel draw so the scaling behavior travels with the model and
/// can be set in a single `set_power_model(...)` call.
struct PowerModelRGB {
    fl::u8 red_mW;    ///< Red channel power at full brightness (255), in milliwatts
    fl::u8 green_mW;  ///< Green channel power at full brightness (255), in milliwatts
    fl::u8 blue_mW;   ///< Blue channel power at full brightness (255), in milliwatts
    /// Dark (all channels off) draw per LED IC, in milliwatts, charged as an
    /// undimmable baseline. Default 5 (1 mA @ 5 V). It is chipset specific; per
    /// FastLED/datasheets quiescent IDD x VDD: SK6812, SK9822, WS2801, TM1809,
    /// TM1914 ~5; WS2813A/B 3; WS2813C/D 1; WS2816B <=4; HD107/HD108 ~0;
    /// UCS7604 10; TM1812/TM1829 15; SM16824E 19; WS2815 ~10-25; GS8208
    /// 30 (12 V). WS2811/WS2812B/APA102 publish no figure. Set it to match
    /// your strip, or 0 to charge no dark current.
    fl::u8 dark_mW;
    float  exponent;  ///< Brightness-to-power response exponent (1.0 = linear)

    /// Default constructor - WS2812 @ 5V (16mA/11mA/15mA @ 5V), linear response
    constexpr PowerModelRGB()
        FL_NO_EXCEPT : red_mW(5 * 16), green_mW(5 * 11), blue_mW(5 * 15), dark_mW(5 * 1),
          exponent(1.0f) {}

    /// Custom RGB power model
    /// @param r Red channel power (mW)
    /// @param g Green channel power (mW)
    /// @param b Blue channel power (mW)
    /// @param d Dark state power (mW)
    /// @param e Brightness-to-power response exponent. 1.0 = linear (default),
    ///          values < 1.0 model higher-than-linear draw at mid brightness,
    ///          values > 1.0 model lower-than-linear draw. Non-positive or
    ///          near-1.0 values fall back to linear. Only honored on large-memory
    ///          targets; ignored where `SKETCH_HAS_LARGE_MEMORY==0`.
    constexpr PowerModelRGB(fl::u8 r, fl::u8 g, fl::u8 b, fl::u8 d, float e = 1.0f)
        FL_NO_EXCEPT : red_mW(r), green_mW(g), blue_mW(b), dark_mW(d), exponent(e) {}
};

/// RGBW LED power consumption model
/// Used for 4-channel LEDs (SK6812 RGBW and similar).
struct PowerModelRGBW {
    fl::u8 red_mW;    ///< Red channel power at full brightness (255), in milliwatts
    fl::u8 green_mW;  ///< Green channel power at full brightness (255), in milliwatts
    fl::u8 blue_mW;   ///< Blue channel power at full brightness (255), in milliwatts
    fl::u8 white_mW;  ///< White channel power at full brightness (255), in milliwatts
    fl::u8 dark_mW;   ///< Dark LED baseline power consumption, in milliwatts
    float  exponent;  ///< Brightness-to-power response exponent (1.0 = linear)

    /// Default constructor - SK6812 RGBW @ 5V estimate, linear response
    constexpr PowerModelRGBW()
        FL_NO_EXCEPT : red_mW(90), green_mW(70), blue_mW(90), white_mW(100), dark_mW(5),
          exponent(1.0f) {}

    /// Custom RGBW power model
    /// @param r Red channel power (mW)
    /// @param g Green channel power (mW)
    /// @param b Blue channel power (mW)
    /// @param w White channel power (mW)
    /// @param d Dark state power (mW)
    /// @param e Brightness-to-power response exponent. See PowerModelRGB for details.
    constexpr PowerModelRGBW(fl::u8 r, fl::u8 g, fl::u8 b, fl::u8 w, fl::u8 d,
                             float e = 1.0f)
        FL_NO_EXCEPT : red_mW(r), green_mW(g), blue_mW(b), white_mW(w), dark_mW(d),
          exponent(e) {}

    /// The RGB emitters alone, without the white one.
    ///
    /// This is not the power model of an RGBW strip: it describes three of
    /// its four emitters. `set_power_model(const PowerModelRGBW&)` used to
    /// route through here, which is how `white_mW` came to be accepted by
    /// the API and then discarded. Kept because callers who genuinely want
    /// the RGB subset -- driving the same strip as plain RGB, say -- have
    /// no other way to ask for it.
    constexpr PowerModelRGB toRGB() const FL_NO_EXCEPT {
        return PowerModelRGB(red_mW, green_mW, blue_mW, dark_mW, exponent);
    }
};

/// RGBWW LED power consumption model (RGB + warm white + cool white).
/// Managed five-emitter output charges these channels independently. Legacy
/// output retains the historical folded-RGB estimate for compatibility.
struct PowerModelRGBWW {
    fl::u8 red_mW;        ///< Red channel power at full brightness (255), in milliwatts
    fl::u8 green_mW;      ///< Green channel power at full brightness (255), in milliwatts
    fl::u8 blue_mW;       ///< Blue channel power at full brightness (255), in milliwatts
    fl::u8 white_mW;      ///< Cool white channel power at full brightness (255), in milliwatts
    fl::u8 warm_white_mW; ///< Warm white channel power at full brightness (255), in milliwatts
    fl::u8 dark_mW;       ///< Dark LED baseline power consumption, in milliwatts
    float  exponent;      ///< Brightness-to-power response exponent (1.0 = linear)

    /// Default constructor - Hypothetical RGBWW @ 5V estimate, linear response
    constexpr PowerModelRGBWW()
        FL_NO_EXCEPT : red_mW(85), green_mW(65), blue_mW(85),
          white_mW(95), warm_white_mW(95), dark_mW(5),
          exponent(1.0f) {}

    /// Custom RGBWW power model
    /// @param r Red channel power (mW)
    /// @param g Green channel power (mW)
    /// @param b Blue channel power (mW)
    /// @param w Cool white channel power (mW)
    /// @param ww Warm white channel power (mW)
    /// @param d Dark state power (mW)
    /// @param e Brightness-to-power response exponent. See PowerModelRGB for details.
    constexpr PowerModelRGBWW(fl::u8 r, fl::u8 g, fl::u8 b,
                              fl::u8 w, fl::u8 ww, fl::u8 d,
                              float e = 1.0f)
        FL_NO_EXCEPT : red_mW(r), green_mW(g), blue_mW(b),
          white_mW(w), warm_white_mW(ww), dark_mW(d),
          exponent(e) {}

    /// Convert to RGB model (folds W/WW power back into RGB so the brightness
    /// limiter doesn't under-budget).
    ///
    /// Issue #2558 update: the white-channel mW values are no longer dropped.
    /// They're distributed evenly across the three RGB channels, which:
    ///   - matches the brightness limiter's assumption that each RGB byte has
    ///     a fixed mW cost at full drive (the limiter caps total predicted
    ///     mW against a budget),
    ///   - over-estimates rather than under-estimates when only white
    ///     channels are on (safer for power-limited supplies),
    ///   - accepts that a fully RGBWW-aware brightness limiter (per-channel
    ///     accounting using all 5 mW values directly) is the right long-term
    ///     fix — see Phase G in issue #2558.
    constexpr PowerModelRGB toRGB() const FL_NO_EXCEPT {
        // Distribute white-channel mW evenly across R/G/B. Clamp to 255 (u8
        // max) on overflow — a wrapping static_cast<u8> here would make the
        // brightness limiter *less* conservative on the highest-draw configs
        // (where it most needs to be conservative). The worst-case
        // under-budget per channel from the floor division is 2 mW.
        return PowerModelRGB(
            static_cast<fl::u8>(
                (red_mW + (white_mW + warm_white_mW) / 3) > 255
                    ? 255 : (red_mW + (white_mW + warm_white_mW) / 3)),
            static_cast<fl::u8>(
                (green_mW + (white_mW + warm_white_mW) / 3) > 255
                    ? 255 : (green_mW + (white_mW + warm_white_mW) / 3)),
            static_cast<fl::u8>(
                (blue_mW + (white_mW + warm_white_mW) / 3) > 255
                    ? 255 : (blue_mW + (white_mW + warm_white_mW) / 3)),
            dark_mW,
            exponent);
    }
};

/// Set custom RGB LED power consumption model
/// @param model RGB power consumption model. The model's `exponent` field drives
///        the brightness-to-power response curve used by estimation and limiting;
///        pass `PowerModelRGB(r, g, b, d, e)` to set channel weights + response
///        curve in a single call.
/// @note `exponent <= 0` or values within 1e-4 of 1.0 fall back to linear
///       (identity tables) rather than rebuilding with a degenerate curve.
void set_power_model(const PowerModelRGB& model) FL_NO_EXCEPT;

/// Override the MCU board's undimmable baseline draw, in milliwatts. The
/// compile-time default is per MCU family (define FL_MCU_POWER_MW to
/// change it); pass 0 to charge no MCU draw. LED dark current is the power
/// model's `dark_mW` (set it to 0 with set_power_model to drop it).
void set_mcu_power_mW(fl::u16 mcu_mW) FL_NO_EXCEPT;
/// The MCU baseline currently charged, in milliwatts.
fl::u16 get_mcu_power_mW() FL_NO_EXCEPT;

/// Set a non-linear brightness-to-power response exponent
/// @param exponent 1.0 = linear (default), values below 1.0 model higher-than-linear
///        power draw at mid brightness, values above 1.0 model lower-than-linear draw
/// @note Convenience wrapper: equivalent to setting `model.exponent` and calling
///       `set_power_model`. Prefer `set_power_model(PowerModelRGB{..., e})` to
///       configure channel weights and response in one step.
/// @note This only affects power estimation and limiting, not rendered LED brightness.
/// @note `exponent <= 0` or values within 1e-4 of 1.0 fall back to linear
///       (identity tables) rather than rebuilding with a degenerate curve.
/// @note Only enabled on platforms where `SKETCH_HAS_LARGE_MEMORY==1`.
///       Smaller-memory targets keep the legacy linear behavior and ignore this setting.
void set_power_scaling_exponent(float exponent) FL_NO_EXCEPT;

/// Get the current brightness-to-power response exponent
/// @returns the configured exponent. Defaults to 1.0 for linear scaling.
/// @note Returns 1.0 on platforms where `SKETCH_HAS_LARGE_MEMORY==0`.
float get_power_scaling_exponent() FL_NO_EXCEPT;

/// Set custom RGBW LED power consumption model
/// @param model RGBW power consumption model
///
/// `white_mW` is kept and used. It used to be dropped by `toRGB()`, so a
/// caller who declared an RGBW strip got a budget computed over three
/// emitters while four were lit. On the shipped default model
/// (r90 g70 b90 w100) and the shipped conversions, at full white, the
/// three-emitter figure is 249 units against a true four-emitter draw of
/// 348 under `kRGBWMaxBrightness` (40% under budget), 266 under
/// `kRGBWBoostedWhite`, and 99 under `kRGBWExactColors` (2.5x over).
///
/// The white emitter is charged only for controllers actually in RGBW mode;
/// see `calculate_unscaled_power_mW(span, const Rgbw&)`.
void set_power_model(const PowerModelRGBW& model) FL_NO_EXCEPT;

/// Set custom RGBWW LED power consumption model
/// @param model RGBWW power consumption model
///
/// The folded model remains active for legacy RGBWW output. Managed output
/// also retains the original five weights for its physical emitted codes.
void set_power_model(const PowerModelRGBWW& model) FL_NO_EXCEPT;

/// Get current RGB power model
/// @returns Current RGB power consumption model
PowerModelRGB get_power_model() FL_NO_EXCEPT;

/// The white-emitter draw the caller declared, or zero if they declared only
/// an RGB model.
///
/// Zero is the "not declared" reading rather than "declared as free": no
/// emitter costs nothing, so the two cannot be confused.
fl::u8 get_white_emitter_mW() FL_NO_EXCEPT;

/// Charge already-solved physical output bytes in source emitter order:
/// RGB, RGBW, or RGB + warm white + cool white. Used by the managed pipeline's
/// power hook; it must not apply legacy RGB-to-RGBW conversion a second time.
fl::u32 calculate_unscaled_emitter_power_mW(fl::span<const fl::u8> codes,
                                            fl::u8 emitter_count) FL_NO_EXCEPT;

/// @} PowerModel


/// @name Power Control Setup Functions
/// Functions to initialize the power control system
/// @{

/// Set the maximum power used in milliamps for a given voltage
/// @deprecated Use CFastLED::setMaxPowerInVoltsAndMilliamps()
void set_max_power_in_volts_and_milliamps( fl::u8 volts, fl::u32 milliamps) FL_NO_EXCEPT;

/// Set the maximum power used in watts
/// @deprecated Use CFastLED::setMaxPowerInMilliWatts
void set_max_power_in_milliwatts( fl::u32 powerInmW) FL_NO_EXCEPT;

/// Select a pin with an LED that will be flashed to indicate that power management
/// is pulling down the brightness
/// @param pinNumber output pin. Zero is "no indicator LED".
void set_max_power_indicator_LED( fl::u8 pinNumber) FL_NO_EXCEPT; // zero = no indicator LED

/// @} PowerSetup


/// @name Power Control 'show()' and 'delay()' Functions
/// Power-limiting replacements of `show()` and `delay()`. 
/// These are drop-in replacements for CFastLED::show() and CFastLED::delay().
/// In order to use these, you have to actually replace your calls to
/// CFastLED::show() and CFastLED::delay() with these two functions.
/// @deprecated These functions are deprecated as of [6ebcb64](https://github.com/FastLED/FastLED/commit/6ebcb6436273cc9a9dc91733af8dfd1fedde6d60),
/// circa 2015. Do not use them for new programs.
///
/// @{

/// Similar to CFastLED::show(), but pre-adjusts brightness to keep
/// below the power threshold.
/// @deprecated This is now a part of CFastLED::show()
void show_at_max_brightness_for_power() FL_NO_EXCEPT;
/// Similar to CFastLED::delay(), but pre-adjusts brightness to keep below the power
/// threshold.
/// @deprecated This is now a part of CFastLED::delay()
void delay_at_max_brightness_for_power( fl::u16 ms) FL_NO_EXCEPT;

/// @} PowerShowDelay


/// @name Power Control Internal Helper Functions
/// Internal helper functions for power control.
/// @{

/// Determines how many milliwatts the current LED data would draw
/// at max brightness (255)
/// @param ledbuffer the LED data to check
/// @param numLeds the number of LEDs in the data array
/// @returns the number of milliwatts the LED data would consume at max brightness
fl::u32 calculate_unscaled_power_mW( const CRGB* ledbuffer, fl::u16 numLeds) FL_NO_EXCEPT;

/// @copydoc calculate_unscaled_power_mW(const CRGB*, uint16_t)
/// @param leds span of LED data to check
fl::u32 calculate_unscaled_power_mW(fl::span<const CRGB> leds) FL_NO_EXCEPT;

/// Same, for a strip driven through the RGBW conversion.
///
/// The overloads above read the source CRGB triple, which is what the sketch
/// wrote -- not what the strip is driven with. A controller in RGBW mode
/// converts every pixel with `rgb_2_rgbw` before latching, and the resulting
/// four drives are neither bounded by nor proportional to the source triple.
/// Measured on the shipped default `PowerModelRGBW` at full white, in units
/// of the sum below: source-triple 249 against a true 348 under
/// `kRGBWMaxBrightness`, 266 under `kRGBWBoostedWhite`, 99 under
/// `kRGBWExactColors`. The first two are the budget being under-spent
/// against; the third is a strip dimmed for no reason.
///
/// This runs the same conversion the encoder will and charges all four
/// emitters. It needs `white_mW`, so it falls back to the three-emitter
/// figure -- and says so once -- when the caller declared only an RGB model.
///
/// @param leds span of LED data to check
/// @param rgbw the controller's RGBW setting; an inactive one delegates to
///        the three-emitter overload
fl::u32 calculate_unscaled_power_mW(fl::span<const CRGB> leds, const fl::Rgbw& rgbw) FL_NO_EXCEPT;

/// One controller's demand at full brightness, in mW, including idle draw --
/// the quantity the limiter sums and scales.
///
/// A controller whose output runs through a colour pipeline is charged for the
/// drives the pipeline solves, not for its source pixels: the two differ in
/// either direction, by up to 4.45x on dim emitters (#4344, #4156 R3). Any
/// other controller is charged through its RGBW conversion, as before.
fl::u32 controller_unscaled_power_mW(const fl::CLEDController& controller) FL_NO_EXCEPT;

/// The most `BINARY_DITHER` can add to one latched frame of `leds`, in mW
/// (#4342, contract R4: "quantization reserve").
///
/// Dither is applied before scaling and only ever raises a lit channel --
/// `dither()` is `b ? qadd8(b, d) : 0` -- by up to two output codes at any
/// non-zero brightness (the offset `d <= 256/s` is scaled back by `s`, and the
/// FASTLED_SCALE8_FIXED rounding can carry once more). So the reserve is two
/// codes on every lit channel, at the power model's steepest single-code step,
/// rounded up. It does not scale with brightness, which is why the limiter
/// adds it to the fixed part of the demand rather than the scaled part.
fl::u32 dither_reserve_mW(fl::span<const CRGB> leds) FL_NO_EXCEPT;

/// `dither_reserve_mW()` for a controller that dithers, and zero for one that
/// does not: a mode other than `BINARY_DITHER`, or an active RGBW/RGBWW
/// conversion (which reads the raw pixel on every non-AVR target). A
/// legacy AVR RGBW controller also reserves white for every lit source pixel,
/// using the two-code RGB bound, tripled for boosted white, and the
/// conservative undeclared emitter weight.
/// A colour-managed channel never takes the legacy offsets (C5); with
/// `BINARY_DITHER` it runs the pipeline's temporal dither instead, and is
/// reserved one code on every channel of every lit pixel.
///
/// On the TINY memory tier (`FL_PLATFORM_HAS_TINY_MEMORY`) both of these are
/// compiled out and the reserve is zero: the 64-bit arithmetic the bound needs
/// costs 468 B of an ATtiny85's 8 KiB, which is what pushed `TwinkleFox` over
/// the flash region (#4478). Every tier that can afford it keeps the reserve.
fl::u32 controller_dither_reserve_mW(const fl::CLEDController& controller) FL_NO_EXCEPT;

/// Applies the configured power-scaling response to a total power value.
///
/// Pass the *scalable* share only. `calculate_unscaled_power_mW()` includes the
/// per-LED `dark_mW` baseline, which brightness does not reduce; scaling that
/// with the emitters under-reports demand at low brightness (#4156 R4).
///
/// @param total_mW unscaled total power at full brightness
/// @param brightness requested brightness in FastLED's 0-255 brightness space
/// @returns estimated power after applying the configured brightness-to-power response
fl::u32 scale_power_for_brightness(fl::u32 total_mW, fl::u8 brightness) FL_NO_EXCEPT;

/// Determines the highest brightness level you can use and still stay under
/// the specified power budget for a given set of LEDs.
///
/// What the budget bounds, stated rather than implied (#4156 R4):
///
/// - **The baseline is not scalable.** `PowerModel::dark_mW` is drawn per LED
///   at every brightness including zero, so it is subtracted from the budget
///   first and only the remainder is divided among the emitters.
/// - **The budget is an upper bound.** The answer is the largest brightness
///   whose modeled draw fits, so it never exceeds the budget and never falls
///   as the budget rises.
/// - **A budget at or below the baseline cannot be met.** No brightness fits,
///   so the answer is 0 and a warning is logged once a second. Lower the
///   baseline with `FastLED.setMcuPowerMilliWatts()` and the power model's
///   `dark_mW`, or raise the budget.
/// - **The bound is on the pre-dither frame.** Demand is computed from the
///   `CRGB` values, and `BINARY_DITHER` adds its offset afterwards, inside the
///   encoder. That offset is shared across the frame, so a dithered frame can
///   exceed the budgeted demand by up to one native code per channel per
///   pixel -- about 0.8 mW per LED on the default WS2812 model. The multi-frame
///   mean is what the budget holds; a single latched frame can sit that much
///   above it.
///
/// @param ledbuffer the LED data to check
/// @param numLeds the number of LEDs in the data array
/// @param target_brightness the brightness you'd ideally like to use
/// @param max_power_mW the max power draw desired, in milliwatts
/// @returns a limited brightness value. No higher than the target brightness,
/// but may be lower depending on the power limit. Zero when the budget is at
/// or below the unscalable baseline.
fl::u8 calculate_max_brightness_for_power_mW(const CRGB* ledbuffer, fl::u16 numLeds, fl::u8 target_brightness, fl::u32 max_power_mW) FL_NO_EXCEPT;

/// @copybrief calculate_max_brightness_for_power_mW()
/// @param ledbuffer the LED data to check
/// @param numLeds the number of LEDs in the data array
/// @param target_brightness the brightness you'd ideally like to use
/// @param max_power_V the max power in volts
/// @param max_power_mA the max power in milliamps
/// @returns a limited brightness value. No higher than the target brightness,
/// but may be lower depending on the power limit.
fl::u8 calculate_max_brightness_for_power_vmA(const CRGB* ledbuffer, fl::u16 numLeds, fl::u8 target_brightness, fl::u32 max_power_V, fl::u32 max_power_mA) FL_NO_EXCEPT;

/// Determines the highest brightness level you can use and still stay under
/// the specified power budget for all sets of LEDs. 
/// Unlike the other internal power functions which use a pointer to a
/// specific set of LED data, this function uses the ::CFastLED linked list
/// of LED controllers and their attached data.
/// @param target_brightness the brightness you'd ideally like to use
/// @param max_power_mW the max power draw desired, in milliwatts
/// @returns a limited brightness value. No higher than the target brightness,
/// but may be lower depending on the power limit.
fl::u8  calculate_max_brightness_for_power_mW( fl::u8 target_brightness, fl::u32 max_power_mW) FL_NO_EXCEPT;

/// The same, for CFastLED::showColor(): every LED of every controller shows
/// `color`, so the limiter charges `color`, not the controllers' own buffers
/// (#1039). Gives what the call above gives once every buffer holds `color`.
/// @param color the colour every LED will show
/// @param target_brightness the brightness you'd ideally like to use
/// @param max_power_mW the max power draw desired, in milliwatts
/// @returns a limited brightness value. No higher than the target brightness,
/// but may be lower depending on the power limit.
fl::u8 calculate_max_brightness_for_color_power_mW(const CRGB& color, fl::u8 target_brightness, fl::u32 max_power_mW) FL_NO_EXCEPT;

/// min(255, floor(255 * num / den)) for den > 0, computed in 32-bit
/// arithmetic. The limiter's brightness ratio; declared for its tests.
fl::u32 power_ratio_of_255(fl::u32 num, fl::u32 den) FL_NO_EXCEPT;

/// @} PowerInternal


/// @} Power
