/// @file fl/chipsets/encoders/pixel_iterator.h
/// Non-templated low level pixel data writing class

#pragma once

#include "fl/stl/stdint.h"
#include "fl/stl/string.h"
#include "fl/stl/iterator.h"
#include "fl/stl/compiler_control.h"
#include "fl/gfx/rgbw.h"
#include "fl/gfx/rgbww.h"
#include "crgb.h"
#include "fl/math/intmap.h"
#include "fl/system/sketch_macros.h"  // IWYU pragma: keep  (FL_PLATFORM_HAS_TINY_MEMORY)
#include "fl/stl/type_traits.h"  // IWYU pragma: keep  (declval for WideLoadBinder)
#include "fl/chipsets/encoders/ws2801.h"
#include "fl/chipsets/encoders/ws2803.h"
#include "fl/chipsets/encoders/ws2812.h"
#include "fl/chipsets/encoders/tm1812.h"
#include "fl/chipsets/encoders/tm1908.h"
#include "fl/chipsets/encoders/apa102.h"
#include "fl/chipsets/encoders/sk9822.h"
#include "fl/chipsets/encoders/hd108.h"
#include "fl/gfx/five_bit_hd_gamma.h"  // five_bit_hd_solve16 (managed HD, #4042)
#include "fl/chipsets/encoders/p9813.h"
#include "fl/chipsets/encoders/lpd8806.h"
#include "fl/chipsets/encoders/lpd6803.h"
#include "fl/chipsets/encoders/sm16716.h"

// Include adapter class definitions (but not implementations yet)
// This provides the full definitions of ScaledPixelIterator* classes
// and makeScaledPixelRange* helper functions
#include "fl/chipsets/encoders/pixel_iterator_adapters.h"
#include "fl/stl/noexcept.h"

namespace fl {

// Forward declaration
class PixelIterator;

// NOTE: FASTLED_PIXEL_ITERATOR_HAS_APA102_HD flag removed - HD functions moved to encoder files
// loadAndScale_APA102_HD() moved to src/fl/chipsets/encoders/apa102.h
// loadAndScale_WS2816_HD() moved to src/fl/chipsets/encoders/ws2816.h

// Due to to the template nature of the PixelController class, the only way we can make
// it a concrete polymorphic class is to manually bind the functions and make our own
// vtable. The PixelControllerVtable is cheaper than doing fl::function<>.
template<typename PixelControllerT>
struct PixelControllerVtable {
  static void loadAndScaleRGBW(void* pixel_controller, const Rgbw& rgbw, u8* b0_out, u8* b1_out, u8* b2_out, u8* b3_out) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->loadAndScaleRGBW(rgbw, b0_out, b1_out, b2_out, b3_out);
  }

  // 5-channel RGBWW path (issue #2558, Phase C of #2545). Same vtable
  // pattern as loadAndScaleRGBW but produces 5 output bytes (RGB + warm-W
  // + cool-W) per pixel in EOrder + EOrderWW wire order.
  static void loadAndScaleRGBWW(void* pixel_controller, Rgbww rgbww,
                                u8* b0_out, u8* b1_out, u8* b2_out,
                                u8* b3_out, u8* b4_out) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->loadAndScaleRGBWW(rgbww, b0_out, b1_out, b2_out, b3_out, b4_out);
  }

  // Order-free loads, bound only for the RGB instantiation (see
  // RgbwLoadBinder). PixelIterator applies the colour order itself, so one
  // PixelController<RGB> serves every order and the other five instantiations
  // -- a full vtable set each -- are never referenced (FastLED#4402).
  static void loadAndScaleRGBWUnordered(void* pixel_controller, const Rgbw& rgbw, u8* r_out, u8* g_out, u8* b_out, u8* w_out) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->loadAndScaleRGBWUnordered(rgbw, r_out, g_out, b_out, w_out);
  }
  static void loadAndScaleRGBWWUnordered(void* pixel_controller, Rgbww rgbww, u8* r_out, u8* g_out, u8* b_out, u8* ww_out, u8* wc_out) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->loadAndScaleRGBWWUnordered(rgbww, r_out, g_out, b_out, ww_out, wc_out);
  }

  /// Raw source-order pixel plus premixed scale: everything the RGBW/RGBWW
  /// conversion reads, so one small thunk replaces the per-type RGBW/RGBWW
  /// thunks and the conversion itself stays type-erased and link-on-use
  /// (#4795).
  static void loadRawPremixed(void* pixel_controller, u8* raw, u8* premix) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    raw[0] = pc->mData[0];
    raw[1] = pc->mData[1];
    raw[2] = pc->mData[2];
    premix[0] = pc->mColorAdjustment.premixed.r;
    premix[1] = pc->mColorAdjustment.premixed.g;
    premix[2] = pc->mColorAdjustment.premixed.b;
  }
  static void loadAndScaleRGB(void* pixel_controller, u8* r_out, u8* g_out, u8* b_out) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->loadAndScaleRGB(r_out, g_out, b_out);
  }
  /// The raw half of loadRawPremixed over a run, with the per-pixel
  /// stepDithering()/advanceData() the per-pixel adapters do (#5377).
  static int loadRawBulk(void* pixel_controller, u8* raw, int max_pixels) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    int n = 0;
    for (; n < max_pixels && pc->has(1); ++n, raw += 3) {
      raw[0] = pc->mData[0];
      raw[1] = pc->mData[1];
      raw[2] = pc->mData[2];
      pc->stepDithering();
      pc->advanceData();
    }
    return n;
  }
  /// The per-pixel ScaledPixelIteratorRGB sequence -- has(1),
  /// loadAndScaleRGB, stepDithering, advanceData -- over a run, in one
  /// type-erased call (#5399). The controller's byte k lands at
  /// `out[slot[k]]`, so the caller's colour order costs nothing per pixel
  /// beyond the store offsets (#5378).
  static int loadScaledRGBBulk(void* pixel_controller, u8* out, int max_pixels,
                               const u8* slot) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    const u8 s0 = slot[0];
    const u8 s1 = slot[1];
    const u8 s2 = slot[2];
    int n = 0;
    for (; n < max_pixels && pc->has(1); ++n, out += 3) {
      pc->loadAndScaleRGB(out + s0, out + s1, out + s2);
      pc->stepDithering();
      pc->advanceData();
    }
    return n;
  }

#if !FL_PLATFORM_HAS_TINY_MEMORY
  // Wide load (P8, #4042), bound only for sources that actually have one.
  //
  // Measured: binding it for every source cost 750 B on an ESP32-S3 Blink
  // build -- six copies of this thunk at 125 B, one per EOrder
  // instantiation, all doing the identical widening. Only a colour-managed
  // source has a wider pixel to offer; every PixelController just widens its
  // 8-bit one, and PixelIterator can do that once for all of them.
  static void loadAndScaleRGB16(void* pixel_controller, u16* r_out, u16* g_out, u16* b_out) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->loadAndScaleRGB16(r_out, g_out, b_out);
  }
#endif

  // NOTE: loadAndScale_APA102_HD() removed - use fl::loadAndScale_APA102_HD<RGB_ORDER>() from apa102.h encoder
  // NOTE: loadAndScale_WS2816_HD() removed - use fl::loadAndScale_WS2816_HD<RGB_ORDER>() from ws2816.h encoder

  static void stepDithering(void* pixel_controller) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->stepDithering();
  }

  static void advanceData(void* pixel_controller) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->advanceData();
  }

  static int size(void* pixel_controller) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    return pc->size();
  }
  static bool has(void* pixel_controller, int n) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    return pc->has(n);
  }

  // function for loadRGBScaleAndBrightness
  #if FASTLED_HD_COLOR_MIXING
  static void loadRGBScaleAndBrightness(void* pixel_controller, u8* c0, u8* c1, u8* c2, u8* brightness) FL_NO_EXCEPT {
    PixelControllerT* pc = static_cast<PixelControllerT*>(pixel_controller);
    pc->loadRGBScaleAndBrightness(c0, c1, c2, brightness);
  }

  // Deprecated: for backwards compatibility
  static void getHdScale(void* pixel_controller, u8* c0, u8* c1, u8* c2, u8* brightness) FL_NO_EXCEPT {
    loadRGBScaleAndBrightness(pixel_controller, c0, c1, c2, brightness);
  }
  #endif
};

typedef void (*loadAndScaleRGBWFunction)(void* pixel_controller, const Rgbw& rgbw, u8* b0_out, u8* b1_out, u8* b2_out, u8* b3_out);
typedef void (*loadAndScaleRGBWWFunction)(void* pixel_controller, Rgbww rgbww, u8* b0_out, u8* b1_out, u8* b2_out, u8* b3_out, u8* b4_out);
typedef void (*loadAndScaleRGBFunction)(void* pixel_controller, u8* r_out, u8* g_out, u8* b_out);
#if !FL_PLATFORM_HAS_TINY_MEMORY
typedef void (*loadAndScaleRGB16Function)(void* pixel_controller, u16* r_out, u16* g_out, u16* b_out);

/// Binds the wide thunk only when `T` declares `loadAndScaleRGB16`.
///
/// A plain `PixelController` does not, so nothing is emitted for it and the
/// pointer stays null; `PixelIterator::loadAndScaleRGB16` then widens the
/// 8-bit load in one place instead of once per colour order.
template <typename T, typename = void>
struct WideLoadBinder {
    static loadAndScaleRGB16Function get() FL_NO_EXCEPT { return nullptr; }
};

template <typename T>
struct WideLoadBinder<T, decltype(static_cast<void>(
                             fl::declval<T&>().loadAndScaleRGB16(
                                 static_cast<u16*>(nullptr),
                                 static_cast<u16*>(nullptr),
                                 static_cast<u16*>(nullptr))))> {
    static loadAndScaleRGB16Function get() FL_NO_EXCEPT {
        return &PixelControllerVtable<T>::loadAndScaleRGB16;
    }
};
#endif
// NOTE: loadAndScale_APA102_HDFunction removed - use fl::loadAndScale_APA102_HD<RGB_ORDER>() from apa102.h encoder
// NOTE: loadAndScale_WS2816_HDFunction removed - use fl::loadAndScale_WS2816_HD<RGB_ORDER>() from ws2816.h encoder
typedef void (*loadAndScaleRGBWUnorderedFunction)(void* pixel_controller, const Rgbw& rgbw, u8* r_out, u8* g_out, u8* b_out, u8* w_out);
typedef void (*loadRawPremixedFunction)(void* pixel_controller, u8* raw, u8* premix);
/// Up to `max_pixels` raw source-order pixels (3 bytes each) into `raw`,
/// stepping dithering and advancing per pixel; returns how many were read
/// (FastLED#5377: one type-erased call per run instead of several per pixel).
typedef int (*loadRawBulkFunction)(void* pixel_controller, u8* raw, int max_pixels);
/// Up to `max_pixels` loaded, scaled and dithered pixels (3 bytes each) into
/// `out`, the source's byte k at `slot[k]` of each pixel, stepping dithering
/// and advancing per pixel; returns how many were read (FastLED#5399, #5378).
typedef int (*loadScaledRGBBulkFunction)(void* pixel_controller, u8* out, int max_pixels, const u8* slot);
typedef void (*loadAndScaleRGBWWUnorderedFunction)(void* pixel_controller, Rgbww rgbww, u8* r_out, u8* g_out, u8* b_out, u8* ww_out, u8* wc_out);

namespace detail {
/// `type` exists only when `B` is true: a self-contained enable_if so the
/// binder below can key on a constant that only PixelController declares.
template <bool B> struct OnlyIf {};
template <> struct OnlyIf<true> { typedef void type; };
}  // namespace detail

/// Per-type RGBW/RGBWW thunks.
///
/// Off AVR, every `PixelController` (anything with `kColorOrder`) binds none:
/// RawPremixBinder supplies the raw pixel and the type-erased, link-on-use
/// conversion does the rest, applying the source order and this iterator's
/// order (#4795). Colour-managed sources (no `kColorOrder`) keep the fully
/// ordered thunks. On AVR, `PixelController<RGB>` gets the order-free pair
/// and other orders keep the ordered thunks, as before.
template <typename T, typename = void>
struct RgbwLoadBinder {
    static loadAndScaleRGBWFunction ordered() FL_NO_EXCEPT { return &PixelControllerVtable<T>::loadAndScaleRGBW; }
    static loadAndScaleRGBWWFunction orderedWW() FL_NO_EXCEPT { return &PixelControllerVtable<T>::loadAndScaleRGBWW; }
    static loadAndScaleRGBWUnorderedFunction unordered() FL_NO_EXCEPT { return nullptr; }
    static loadAndScaleRGBWWUnorderedFunction unorderedWW() FL_NO_EXCEPT { return nullptr; }
};
#if defined(FL_IS_AVR)
template <typename T>
struct RgbwLoadBinder<T, typename detail::OnlyIf<(T::kColorOrder == RGB)>::type> {
    static loadAndScaleRGBWFunction ordered() FL_NO_EXCEPT { return nullptr; }
    static loadAndScaleRGBWWFunction orderedWW() FL_NO_EXCEPT { return nullptr; }
    static loadAndScaleRGBWUnorderedFunction unordered() FL_NO_EXCEPT { return &PixelControllerVtable<T>::loadAndScaleRGBWUnordered; }
    static loadAndScaleRGBWWUnorderedFunction unorderedWW() FL_NO_EXCEPT { return &PixelControllerVtable<T>::loadAndScaleRGBWWUnordered; }
};
#else
/// Any PixelController (it has kColorOrder): no per-type RGBW/RGBWW thunk at
/// all; RawPremixBinder below supplies the raw pixel and the type-erased
/// conversion does the rest (#4795).
template <typename T>
struct RgbwLoadBinder<T, typename detail::OnlyIf<(T::kColorOrder == T::kColorOrder)>::type> {
    static loadAndScaleRGBWFunction ordered() FL_NO_EXCEPT { return nullptr; }
    static loadAndScaleRGBWWFunction orderedWW() FL_NO_EXCEPT { return nullptr; }
    static loadAndScaleRGBWUnorderedFunction unordered() FL_NO_EXCEPT { return nullptr; }
    static loadAndScaleRGBWWUnorderedFunction unorderedWW() FL_NO_EXCEPT { return nullptr; }
};
#endif

/// Raw-pixel thunk + the source's own colour order, for PixelController
/// sources on non-AVR targets. Colour-managed sources (no kColorOrder) and
/// AVR (no RGBW conversion) keep the thunks above.
template <typename T, typename = void>
struct RawPremixBinder {
    static loadRawPremixedFunction get() FL_NO_EXCEPT { return nullptr; }
    static loadRawBulkFunction bulk() FL_NO_EXCEPT { return nullptr; }
    static loadScaledRGBBulkFunction rgbBulk() FL_NO_EXCEPT { return nullptr; }
    static EOrder order() FL_NO_EXCEPT { return RGB; }
};
#if !defined(FL_IS_AVR)
template <typename T>
struct RawPremixBinder<T, typename detail::OnlyIf<(T::kColorOrder == T::kColorOrder)>::type> {
    static loadRawPremixedFunction get() FL_NO_EXCEPT { return &PixelControllerVtable<T>::loadRawPremixed; }
    static loadRawBulkFunction bulk() FL_NO_EXCEPT { return &PixelControllerVtable<T>::loadRawBulk; }
    static loadScaledRGBBulkFunction rgbBulk() FL_NO_EXCEPT { return &PixelControllerVtable<T>::loadScaledRGBBulk; }
    static EOrder order() FL_NO_EXCEPT { return T::kColorOrder; }
};
#endif

typedef void (*stepDitheringFunction)(void* pixel_controller);
typedef void (*advanceDataFunction)(void* pixel_controller);
typedef int (*sizeFunction)(void* pixel_controller);
typedef bool (*hasFunction)(void* pixel_controller, int n);
typedef u8 (*globalBrightness)(void* pixel_controller);
typedef void (*loadRGBScaleAndBrightnessFunction)(void* pixel_controller, u8* c0, u8* c1, u8* c2, u8* brightness);
typedef void (*getHdScaleFunction)(void* pixel_controller, u8* c0, u8* c1, u8* c2, u8* brightness);


// PixelIterator is turns a PixelController<> into a concrete object that can be used to iterate
// over pixels and transform them into driver data. See PixelController<>::as_iterator() for how
// to create a PixelIterator.
// Note: This is designed for micro-controllers with a lot of memory. DO NOT use this in the core library
// as a PixelIterator consumes a *lot* more instruction data than an instance of PixelController<RGB_ORDER>.
// This iterator is designed for code in src/platforms/**.
class PixelIterator {
  public:
    template<typename PixelControllerT>
    PixelIterator(PixelControllerT* pc, const Rgbw& rgbw,
                  Rgbww rgbww = RgbwwInvalid::value()) FL_NO_EXCEPT
         : mPixelController(pc), mRgbw(rgbw), mRgbww(rgbww) {
      // Manually build up a vtable.
      // Wait... what? Stupid nerds trying to show off how smart they are...
      // Why not just use a virtual function?!
      //
      // Before you think this then you should know that the alternative straight
      // forward way is to have a virtual interface class that PixelController inherits from.
      // ...and that was already tried. And if you try to do this yourself
      // this then let me tell you what is going to happen...
      //
      // EVERY SINGLE PLATFORM THAT HAS A COMPILED BINARY SIZE CHECK WILL IMMEDIATELY
      // FAIL AS THE BINARY BLOWS UP BY 10-30%!!! It doesn't matter if only one PixelController
      // with a vtable is used, gcc seems not to de-virtualize the calls. And we really care
      // about binary size since FastLED needs to run on those tiny little microcontrollers like
      // the Attiny85 (and family) which are in the sub $1 range used for commercial products.
      //
      // So to satisfy these tight memory requirements we make the dynamic dispatch used in PixelIterator
      // an optional zero-cost abstraction which doesn't affect the binary size for platforms that
      // don't use it. So that's why we are using this manual construction of the vtable that is built
      // up using template magic. If your platform has lots of memory then you'll gladly trade
      // a sliver of memory for the convenience of having a concrete implementation of
      // PixelController that you can use without having to make all your driver code a template.
      //
      // Btw, this pattern in C++ is called the "type-erasure pattern". It allows non virtual
      // polymorphism by leveraging the C++ template system to ensure type safety.
      typedef PixelControllerVtable<PixelControllerT> Vtable;
      mLoadAndScaleRGBW = RgbwLoadBinder<PixelControllerT>::ordered();
      mLoadAndScaleRGBWW = RgbwLoadBinder<PixelControllerT>::orderedWW();
      mLoadAndScaleRGBWUnordered = RgbwLoadBinder<PixelControllerT>::unordered();
      mLoadAndScaleRGBWWUnordered = RgbwLoadBinder<PixelControllerT>::unorderedWW();
      mLoadRawPremixed = RawPremixBinder<PixelControllerT>::get();
      mLoadRawBulk = RawPremixBinder<PixelControllerT>::bulk();
      mLoadScaledRGBBulk = RawPremixBinder<PixelControllerT>::rgbBulk();
      mSourceOrder = RawPremixBinder<PixelControllerT>::order();
      if (mLoadRawPremixed != nullptr) {
        mRgbwConvert = mRgbw.active() ? detail::rgbw_conversion() : nullptr;
        mRgbwConvertBulk = mRgbw.active() ? detail::rgbw_conversion_bulk() : nullptr;
        mRgbwwConvert = mRgbww.active() ? detail::rgbww_conversion() : nullptr;
        mRgbwwConvertBulk = mRgbww.active() ? detail::rgbww_conversion_bulk() : nullptr;
        refreshWireOrder();
      }
      mLoadAndScaleRGB = &Vtable::loadAndScaleRGB;
#if !FL_PLATFORM_HAS_TINY_MEMORY
      mLoadAndScaleRGB16 = WideLoadBinder<PixelControllerT>::get();
#endif
      // NOTE: mLoadAndScale_APA102_HD removed - use fl::loadAndScale_APA102_HD<RGB_ORDER>() from apa102.h encoder
      // NOTE: mLoadAndScale_WS2816_HD removed - use fl::loadAndScale_WS2816_HD<RGB_ORDER>() from ws2816.h encoder
      mStepDithering = &Vtable::stepDithering;
      mAdvanceData = &Vtable::advanceData;
      mSize = &Vtable::size;
      mHas = &Vtable::has;
      #if FASTLED_HD_COLOR_MIXING
      mLoadRGBScaleAndBrightness = &Vtable::loadRGBScaleAndBrightness;
      mGetHdScale = &Vtable::getHdScale;
      #endif
    }

    bool has(int n) FL_NO_EXCEPT { return mHas(mPixelController, n); }
    /// Wire colour order, applied here rather than by instantiating a
    /// `PixelController` per order. Identity by default, so a templated driver
    /// wrapping its own `PixelController<ORDER>` is unaffected: the bytes it
    /// gets are the ones that controller already ordered (FastLED#4402).
    void setColorOrder(EOrder order) FL_NO_EXCEPT {
      // Same bit layout as RGB_BYTE(order, i) in pixel_controller.h.
      for (int i = 0; i < 3; ++i) {
        mOrder[i] = static_cast<u8>((static_cast<int>(order) >> (3 * (2 - i))) & 0x3);
      }
      // Inverse permutation for the bulk load: source channel mOrder[i]
      // is stored at wire byte i.
      mOrderSlot[0] = 0;
      mOrderSlot[1] = 1;
      mOrderSlot[2] = 2;
      for (int i = 0; i < 3; ++i) {
        if (mOrder[i] < 3) {
          mOrderSlot[mOrder[i]] = static_cast<u8>(i);
        }
      }
      refreshWireOrder();
    }

  private:
    /// Recompute the cached source channel of each wire RGB byte: this
    /// iterator's order on top of the source's own (identity for
    /// PixelController<RGB>). Loop-invariant, so done here, not per pixel.
    void refreshWireOrder() FL_NO_EXCEPT {
      for (int i = 0; i < 3; ++i) {
        mWireOrder[i] = static_cast<u8>(
            (static_cast<fl::i32>(mSourceOrder) >> (3 * (2 - mOrder[i]))) & 0x3);
      }
    }

  public:

    void loadAndScaleRGBW(u8 *b0_out, u8 *b1_out, u8 *b2_out, u8 *w_out) FL_NO_EXCEPT {
      if (mLoadRawPremixed != nullptr) {
        // Type-erased RGBW: the conversion is installed by active Rgbw
        // construction / setRgbw(), so RGB-only programs never link it
        // (#4795). Cached at construction (the Rgbw already exists then).
        u8 raw[3];
        u8 premix[3];
        mLoadRawPremixed(mPixelController, raw, premix);
        if (mRgbwConvert != nullptr) {
          mRgbwConvert(mRgbw, raw, premix, mWireOrder, b0_out, b1_out, b2_out, w_out);
          return;
        }
        // Not installed: only an inactive Rgbw can reach here. Exactly what
        // rgb_2_rgbw(kRGBWInvalid) produced: premix-scaled RGB, white off,
        // then the W placement.
        u8 c[3];
        u8 w = 0;
        rgb_2_rgbw_null_white_pixel(mRgbw.white_color_temp, raw[0], raw[1], raw[2],
                                    premix[0], premix[1], premix[2],
                                    &c[0], &c[1], &c[2], &w);
        rgbw_partial_reorder(mRgbw.w_placement, c[mWireOrder[0]], c[mWireOrder[1]],
                             c[mWireOrder[2]], w, b0_out, b1_out, b2_out, w_out);
        return;
      }
#if defined(FL_IS_AVR)
      // AVR keeps the order-free thunk (no type-erased conversion there).
      if (mLoadAndScaleRGBWUnordered != nullptr) {
        // Source-order RGB plus W, then the same two steps the templated
        // `loadAndScaleRGBW` takes: permute RGB, place W.
        u8 c[3];
        u8 w = 0;
        mLoadAndScaleRGBWUnordered(mPixelController, mRgbw, &c[0], &c[1], &c[2], &w);
        rgbw_partial_reorder(mRgbw.w_placement, c[mOrder[0]], c[mOrder[1]], c[mOrder[2]], w,
                             b0_out, b1_out, b2_out, w_out);
        return;
      }
#endif
      mLoadAndScaleRGBW(mPixelController, mRgbw, b0_out, b1_out, b2_out, w_out);
    }
    void loadAndScaleRGBWW(u8 *b0_out, u8 *b1_out, u8 *b2_out,
                           u8 *b3_out, u8 *b4_out) FL_NO_EXCEPT {
      if (mLoadRawPremixed != nullptr) {
        if (mRgbwwConvert != nullptr) {
          u8 raw[3];
          u8 premix[3];
          mLoadRawPremixed(mPixelController, raw, premix);
          mRgbwwConvert(mRgbww, raw, premix, mWireOrder, b0_out, b1_out, b2_out,
                        b3_out, b4_out);
          return;
        }
        // Not installed: only an inactive Rgbww can reach here, and
        // rgb_2_rgbww(kRGBWWInvalid) emits zeros on all five channels.
        *b0_out = *b1_out = *b2_out = *b3_out = *b4_out = 0;
        return;
      }
#if defined(FL_IS_AVR)
      if (mLoadAndScaleRGBWWUnordered != nullptr) {
        u8 c[3];
        u8 ww = 0;
        u8 wc = 0;
        mLoadAndScaleRGBWWUnordered(mPixelController, mRgbww, &c[0], &c[1], &c[2], &ww, &wc);
        rgbww_partial_reorder(mRgbww.w_placement, c[mOrder[0]], c[mOrder[1]], c[mOrder[2]], ww, wc,
                              b0_out, b1_out, b2_out, b3_out, b4_out);
        return;
      }
#endif
      mLoadAndScaleRGBWW(mPixelController, mRgbww, b0_out, b1_out, b2_out, b3_out, b4_out);
    }
    void loadAndScaleRGB(u8 *r_out, u8 *g_out, u8 *b_out) FL_NO_EXCEPT {
      // The source's own order first (identity for PixelController<RGB>),
      // then this iterator's. `loadAndScale<SLOT>` is per source channel --
      // data, dither table and scale all indexed by the same channel -- so
      // reordering after the fact is the same bytes.
      u8 c[3];
      mLoadAndScaleRGB(mPixelController, &c[0], &c[1], &c[2]);
      *r_out = c[mOrder[0]];
      *g_out = c[mOrder[1]];
      *b_out = c[mOrder[2]];
    }
    /// Up to `max_pixels` wire-order RGB pixels (3 bytes each) into `out`,
    /// stepping dithering and advancing per pixel; returns how many were read.
    ///
    /// Byte-identical to calling has(1), loadAndScaleRGB, stepDithering and
    /// advanceData per pixel, but a `PixelController` source does the run in
    /// one type-erased call (FastLED#5399) that stores each byte straight at
    /// its wire position, so no per-run reorder pass is left (FastLED#5378).
    /// Other sources (colour-managed) take that per-pixel sequence.
    int loadScaledRGBBulk(u8* out, int max_pixels) FL_NO_EXCEPT {
      if (mLoadScaledRGBBulk == nullptr) {
        int n = 0;
        for (; n < max_pixels && has(1); ++n, out += 3) {
          loadAndScaleRGB(out, out + 1, out + 2);
          stepDithering();
          advanceData();
        }
        return n;
      }
      return mLoadScaledRGBBulk(mPixelController, out, max_pixels, mOrderSlot);
    }
#if !FL_PLATFORM_HAS_TINY_MEMORY
    /// One pixel at the source's own precision, wire-ordered.
    ///
    /// For an ordinary `PixelController` that is its 8-bit pixel widened
    /// exactly; for a colour-managed source it is the s16.16 device drive
    /// quantized once, to 16 bits rather than to 8 and back up.
    void loadAndScaleRGB16(u16 *r_out, u16 *g_out, u16 *b_out) FL_NO_EXCEPT {
      if (mLoadAndScaleRGB16 != nullptr) {
        mLoadAndScaleRGB16(mPixelController, r_out, g_out, b_out);
        return;
      }
      // The source has no wider pixel than its 8-bit one. Widening exactly,
      // here rather than in a per-source thunk.
      u8 r8, g8, b8;
      loadAndScaleRGB(&r8, &g8, &b8);
      *r_out = fl::map8_to_16(r8);
      *g_out = fl::map8_to_16(g8);
      *b_out = fl::map8_to_16(b8);
    }
#endif
    // NOTE: loadAndScale_APA102_HD() removed - use fl::loadAndScale_APA102_HD<RGB_ORDER>() from apa102.h encoder
    // NOTE: loadAndScale_WS2816_HD() removed - use fl::loadAndScale_WS2816_HD<RGB_ORDER>() from ws2816.h encoder
    void stepDithering() FL_NO_EXCEPT { mStepDithering(mPixelController); }
    void advanceData() FL_NO_EXCEPT { mAdvanceData(mPixelController); }
    int size() FL_NO_EXCEPT { return mSize(mPixelController); }

    void set_rgbw(const Rgbw& rgbw) FL_NO_EXCEPT {
      mRgbw = rgbw;
      if (mLoadRawPremixed != nullptr) {
        mRgbwConvert = mRgbw.active() ? detail::rgbw_conversion() : nullptr;
        mRgbwConvertBulk = mRgbw.active() ? detail::rgbw_conversion_bulk() : nullptr;
      }
    }
    Rgbw get_rgbw() const FL_NO_EXCEPT { return mRgbw; }

    void set_rgbww(Rgbww rgbww) FL_NO_EXCEPT {
      mRgbww = rgbww;
      if (mLoadRawPremixed != nullptr) {
        mRgbwwConvert = mRgbww.active() ? detail::rgbww_conversion() : nullptr;
        mRgbwwConvertBulk = mRgbww.active() ? detail::rgbww_conversion_bulk() : nullptr;
      }
    }
    Rgbww get_rgbww() const FL_NO_EXCEPT { return mRgbww; }

    #if FASTLED_HD_COLOR_MIXING
    void loadRGBScaleAndBrightness(u8* c0, u8* c1, u8* c2, u8* brightness) FL_NO_EXCEPT {
      // Per-slot scale, so it takes the same permutation as the pixel.
      u8 c[3];
      mLoadRGBScaleAndBrightness(mPixelController, &c[0], &c[1], &c[2], brightness);
      *c0 = c[mOrder[0]];
      *c1 = c[mOrder[1]];
      *c2 = c[mOrder[2]];
    }

    FL_DEPRECATED("Use loadRGBScaleAndBrightness() instead")
    void getHdScale(u8* c0, u8* c1, u8* c2, u8* brightness) FL_NO_EXCEPT {
      loadRGBScaleAndBrightness(c0, c1, c2, brightness);
    }
    #endif

    template <typename CONTAINER_UIN8_T>
    void writeWS2812(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        // (#2558) Dispatch order: RGBWW > RGBW > RGB. The variant migration
        // makes these mutually exclusive — at most one alternative is active.
        if (mRgbww.active() || mRgbw.active()) {
            writeWS2812WhiteChannel(out);
        } else {
            writeRGBBulk(out);
        }
    }

    /// @brief The RGBWW / RGBW half of writeWS2812().
    /// For callers that encode plain RGB themselves (SlimBridgeController,
    /// FastLED#5357) so the generic RGB encode is not linked in as dead code.
    /// Writes nothing when neither RGBWW nor RGBW is active.
    template <typename CONTAINER_UIN8_T>
    void writeWS2812WhiteChannel(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        if (mRgbww.active()) {
#if !defined(FL_IS_AVR)
            // AVR's RawPremixBinder never supplies a bulk loader. Keep the
            // unreachable bulk encoder's scratch buffer out of its stack frame.
            if (mLoadRawBulk != nullptr && mRgbwwConvertBulk != nullptr) {
                writeWhiteBulk<5>(out, [this](const u8* raw, int n, const u8 (&premix)[3], u8* dst) {
                    mRgbwwConvertBulk(mRgbww, raw, n, premix, mWireOrder, dst);
                });
                return;
            }
#endif
            auto range = makeScaledPixelRangeRGBWW(this);
            encodeWS2812_RGBWW(range.first, range.second, back_ins);
        } else if (mRgbw.active()) {
#if !defined(FL_IS_AVR)
            if (mLoadRawBulk != nullptr && mRgbwConvertBulk != nullptr) {
                writeWhiteBulk<4>(out, [this](const u8* raw, int n, const u8 (&premix)[3], u8* dst) {
                    mRgbwConvertBulk(mRgbw, raw, n, premix, mWireOrder, dst);
                });
                return;
            }
#endif
            auto range = makeScaledPixelRangeRGBW(this);
            encodeWS2812_RGBW(range.first, range.second, back_ins);
        }
    }

  private:
    /// RGBW/RGBWW in runs (FastLED#5377): one type-erased load and one
    /// conversion call per run of pixels instead of five type-erased calls
    /// and BYTES capacity-checked appends per pixel. Byte-identical to the
    /// per-pixel adapter path; the premixed scale is the controller's, fixed
    /// for the frame.
    template <int BYTES, typename CONTAINER_UIN8_T, typename Convert>
    void writeWhiteBulk(CONTAINER_UIN8_T* out, Convert convert) FL_NO_EXCEPT {
      if (!has(1)) {
        return;
      }
      u8 first[3];
      u8 premix[3];
      mLoadRawPremixed(mPixelController, first, premix);
      constexpr int kRun = 32;
      u8 raw[kRun * 3];
      for (;;) {
        const int n = mLoadRawBulk(mPixelController, raw, kRun);
        if (n <= 0) {
          return;
        }
        const fl::size offset = out->size();
        const fl::size grown = offset + static_cast<fl::size>(n) * BYTES;
        out->resize(grown);
        if (out->size() != grown) {
          return;  // could not grow; the caller's size check drops the frame
        }
        convert(raw, n, premix, out->data() + offset);
      }
    }

    /// Plain-RGB WS2812 in runs (FastLED#5399): one loadScaledRGBBulk() and
    /// one resize per run instead of four type-erased calls and three
    /// capacity-checked appends per pixel. WS2812 bytes are the wire-order
    /// pixel bytes, so the run is copied as is.
    template <typename CONTAINER_UIN8_T>
    void writeRGBBulk(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
      constexpr int kRun = 32;
      u8 run[kRun * 3];
      for (;;) {
        const int n = loadScaledRGBBulk(run, kRun);
        if (n <= 0) {
          return;
        }
        const fl::size bytes = static_cast<fl::size>(n) * 3;
        const fl::size offset = out->size();
        out->resize(offset + bytes);
        if (out->size() != offset + bytes) {
          return;  // could not grow; the caller's size check drops the frame
        }
        u8* dst = out->data() + offset;
        for (fl::size i = 0; i < bytes; ++i) {
          dst[i] = run[i];
        }
      }
    }

  public:

    /// @brief Encode RGBWW pixels into 12-channel TM1812 IC frames.
    template <typename CONTAINER_UIN8_T>
    void writeTM1812RGBWW(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto range = makeScaledPixelRangeRGBWW(this);
        encodeTM1812_RGBWW(range.first, range.second, back_ins);
    }

    /// @brief Encode RGB pixels with the required TM1908 command prefix.
    template <typename CONTAINER_UIN8_T>
    void writeTM1908(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto range = makeScaledPixelRangeRGB(this);
        encodeTM1908(range.first, range.second, back_ins);
    }

    /// @brief Encode pixels in APA102/DOTSTAR format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @param hd_gamma Enable high-definition gamma correction (per-LED brightness)
    /// @note Protocol: [Start:32b 0x00][LED:[0xE0|bri5][B][G][R]] x N, then [End: (N/32)+1 x 32b 0xFF]
    template <typename CONTAINER_UIN8_T>
    void writeAPA102(CONTAINER_UIN8_T* out, bool hd_gamma = false) FL_NO_EXCEPT {
        FL_UNUSED(hd_gamma);  // only read under FASTLED_HD_COLOR_MIXING
        auto back_ins = fl::back_inserter(*out);

        #if FASTLED_HD_COLOR_MIXING
        if (hd_gamma) {
            // HD gamma mode: per-LED brightness
            auto pixel_range = makeScaledPixelRangeRGB(this);
            auto brightness = makeScaledBrightness(this);
            encodeAPA102_HD(pixel_range.first, pixel_range.second,
                                      brightness, back_ins);
            return;
        }
        #endif

        #if FASTLED_USE_GLOBAL_BRIGHTNESS == 1
        // Global brightness mode: extract from first pixel
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeAPA102_AutoBrightness(pixel_range.first, pixel_range.second,
                                              back_ins);
        #else
        // Full brightness mode
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeAPA102(pixel_range.first, pixel_range.second,
                               back_ins, 31);
        #endif
    }

    /// @brief Encode pixels in SK9822 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @param hd_gamma Enable high-definition gamma correction (per-LED brightness)
    /// @note Protocol: Same as APA102, including the all-ones end clock frame.
    template <typename CONTAINER_UIN8_T>
    void writeSK9822(CONTAINER_UIN8_T* out, bool hd_gamma = false) FL_NO_EXCEPT {
        FL_UNUSED(hd_gamma);  // only read under FASTLED_HD_COLOR_MIXING
        auto back_ins = fl::back_inserter(*out);

        #if FASTLED_HD_COLOR_MIXING
        if (hd_gamma) {
            // HD gamma mode: per-LED brightness
            auto pixel_range = makeScaledPixelRangeRGB(this);
            auto brightness = makeScaledBrightness(this);
            encodeSK9822_HD(pixel_range.first, pixel_range.second,
                                      brightness, back_ins);
            return;
        }
        #endif

        #if FASTLED_USE_GLOBAL_BRIGHTNESS == 1
        // Global brightness mode: extract from first pixel
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeSK9822_AutoBrightness(pixel_range.first, pixel_range.second,
                                              back_ins);
        #else
        // Full brightness mode
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeSK9822(pixel_range.first, pixel_range.second,
                               back_ins, 31);
        #endif
    }

#if !FL_PLATFORM_HAS_TINY_MEMORY
    /// LPD8806 over a colour-managed channel's 16-bit drives, quantized once
    /// to the chip's 7 bits (B3: one final quantization). The 8-bit path
    /// rounds to 8 bits and then shifts, which is two, and its encoder also
    /// forces the low bit on every lit value below 254. Same framing as
    /// `encodeLPD8806`: three `0x80 | code` bytes per LED in wire order, then
    /// `(n * 3 + 63) / 64` zero latch bytes.
    template <typename OutputIterator>
    void writeLPD8806Wide(OutputIterator back_ins) FL_NO_EXCEPT {
        fl::size num_leds = 0;
        while (has(1)) {
            u16 w[3];
            loadAndScaleRGB16(&w[0], &w[1], &w[2]);  // wire order
            for (int c = 0; c < 3; ++c) {
                const u32 code = (static_cast<u32>(w[c]) * 127u + 32767u) / 65535u;
                *back_ins++ = static_cast<u8>(0x80 | code);
            }
            stepDithering();
            advanceData();
            ++num_leds;
        }
        const fl::size latch = (num_leds * 3 + 63) / 64;
        for (fl::size i = 0; i < latch; ++i) {
            *back_ins++ = 0x00;
        }
    }

    /// LPD6803 over a colour-managed channel's 16-bit drives, quantized once
    /// to the chip's 5 bits per channel (B3). Same framing as `encodeLPD6803`:
    /// four zero bytes, `1rrrrrgggggbbbbb` per LED in wire order, then
    /// `n / 32` dwords of `FF 00 00 00`.
    template <typename OutputIterator>
    void writeLPD6803Wide(OutputIterator back_ins) FL_NO_EXCEPT {
        for (int i = 0; i < 4; ++i) {
            *back_ins++ = 0x00;
        }
        fl::size num_leds = 0;
        while (has(1)) {
            u16 w[3];
            loadAndScaleRGB16(&w[0], &w[1], &w[2]);  // wire order
            u16 command = 0x8000;
            for (int c = 0; c < 3; ++c) {
                const u32 code = (static_cast<u32>(w[c]) * 31u + 32767u) / 65535u;
                command = static_cast<u16>(command | (code << (10 - 5 * c)));
            }
            *back_ins++ = static_cast<u8>(command >> 8);
            *back_ins++ = static_cast<u8>(command & 0xFF);
            stepDithering();
            advanceData();
            ++num_leds;
        }
        const fl::size end_dwords = num_leds / 32;
        for (fl::size i = 0; i < end_dwords; ++i) {
            *back_ins++ = 0xFF;
            *back_ins++ = 0x00;
            *back_ins++ = 0x00;
            *back_ins++ = 0x00;
        }
    }
#endif

#if FASTLED_HD_COLOR_MIXING && !FL_PLATFORM_HAS_TINY_MEMORY
    /// APA102/SK9822 framing over a colour-managed channel's 16-bit drives,
    /// with the 5-bit field chosen per pixel by `five_bit_hd_solve16` (B1's
    /// joint code/field solve, #4042): start frame, `0xE0 | field` + three
    /// wire-order codes per LED, then `(n / 32) + 1` all-ones dwords -- the
    /// same frame `encodeAPA102_HD` / `encodeSK9822_HD` emit.
    template <typename OutputIterator>
    void writeFiveBitWide(OutputIterator back_ins, u8 min_field) FL_NO_EXCEPT {
        for (int i = 0; i < 4; ++i) {
            *back_ins++ = 0x00;
        }
        fl::size num_leds = 0;
        while (has(1)) {
            u16 w0, w1, w2;
            loadAndScaleRGB16(&w0, &w1, &w2);  // wire order
            CRGB codes;
            u8 field = 31;
            detail::five_bit_hd_solve16(w0, w1, w2, min_field, &codes, &field);
            *back_ins++ = static_cast<u8>(0xE0 | (field & 0x1F));
            *back_ins++ = codes.raw[0];
            *back_ins++ = codes.raw[1];
            *back_ins++ = codes.raw[2];
            stepDithering();
            advanceData();
            ++num_leds;
        }
        const fl::size end_dwords = (num_leds / 32) + 1;
        for (fl::size i = 0; i < end_dwords * 4; ++i) {
            *back_ins++ = 0xFF;
        }
    }
#endif

    // ========== SPI Chipset Encoders ==========
    // Refactored to use standalone encoder functions in src/fl/chipsets/encoders/

    /// @brief Encode pixels in WS2801 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @note Protocol: Simple RGB bytes, no frame overhead
    /// @note Uses unified encoder: src/fl/chipsets/encoders/ws2801.h
    template <typename CONTAINER_UIN8_T>
    void writeWS2801(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeWS2801(pixel_range.first, pixel_range.second, back_ins);
    }

    /// @brief Encode pixels in WS2803 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @note Protocol: Identical to WS2801
    /// @note Uses unified encoder: src/fl/chipsets/encoders/ws2803.h
    template <typename CONTAINER_UIN8_T>
    void writeWS2803(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeWS2803(pixel_range.first, pixel_range.second, back_ins);
    }

    /// @brief Encode pixels in P9813 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @note Protocol: [Boundary:4B][LED:flag+BGR]×N[Boundary:4B]
    template <typename CONTAINER_UIN8_T>
    void writeP9813(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeP9813(pixel_range.first, pixel_range.second, back_ins);
    }

    /// @brief Encode pixels in LPD8806 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @note Protocol: GRB with MSB set + latch bytes
    template <typename CONTAINER_UIN8_T>
    void writeLPD8806(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeLPD8806(pixel_range.first, pixel_range.second, back_ins);
    }

    /// @brief Encode pixels in LPD6803 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @note Protocol: 16-bit per LED (1 bit marker + 5-5-5 RGB)
    template <typename CONTAINER_UIN8_T>
    void writeLPD6803(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeLPD6803(pixel_range.first, pixel_range.second, back_ins);
    }

    /// @brief Encode pixels in SM16716 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @note Protocol: RGB with start bit for each triplet
    template <typename CONTAINER_UIN8_T>
    void writeSM16716(CONTAINER_UIN8_T* out) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);
        auto pixel_range = makeScaledPixelRangeRGB(this);
        encodeSM16716(pixel_range.first, pixel_range.second, back_ins);
    }

    /// @brief Encode pixels in HD108 format (zero allocation)
    /// @param out Output buffer to write encoded bytes
    /// @note Protocol: 16-bit RGB with gamma correction and brightness control
    /// @param managed True when the source is the colour-managed one, i.e.
    ///        `loadAndScaleRGB16` yields a device drive rather than a widened
    ///        8-bit pixel. Then the fixed 2.8 gamma is skipped: it would be a
    ///        second shaping stage after the device solve (#4326).
    template <typename CONTAINER_UIN8_T>
    void writeHD108(CONTAINER_UIN8_T* out, bool managed = false) FL_NO_EXCEPT {
        auto back_ins = fl::back_inserter(*out);

        // One loop for both sources. This used to be two: the managed path
        // written out by hand here, and the 8-bit path routed through
        // `encodeHD108` over `makeScaledPixelRangeRGB`. Each carried its own
        // copy of the framing -- the 8-byte start frame, the per-LED emit of
        // header + three big-endian channels, the latch -- and together they
        // made this the largest encoder body in a Blink build (481 B on
        // esp32dev, ahead of `writeWS2812`, the only one Blink runs). The only
        // thing that differed was where the 16-bit channels came from, so
        // that is now the only branch (FastLED#4402).
        //
        // Byte-identical to the iterator path by construction:
        // `ScaledPixelIteratorRGB::advance()` is exactly `has(1)`,
        // `loadAndScaleRGB` into wire order, `stepDithering`, `advanceData`,
        // once per pixel; the bytes it hands `encodeHD108` are captured before
        // the step, which is what this loop does too.
        //
        // Inline rather than an `encodeHD108_wide` in hd108.h: that header is
        // included *by* this one, before `PixelIterator` exists, and a
        // concrete `PixelIterator&` parameter is not a dependent type -- so
        // its body would be checked there and fail (#4326).
#if FL_PLATFORM_HAS_TINY_MEMORY
        // No wide source exists on TINY, so the flag selects nothing there.
        FL_UNUSED(managed);
#endif
        for (int i = 0; i < 8; i++) {
            *back_ins++ = 0x00;  // start frame
        }
        // `hd108BrightnessHeader` discards its argument and pins every gain
        // at 31, so this is 0xFF 0xFF whatever is passed (#4402).
        u8 f0, f1;
        hd108BrightnessHeader(0, &f0, &f1);
        fl::size num_leds = 0;
        while (has(1)) {
            u16 r16, g16, b16;
#if !FL_PLATFORM_HAS_TINY_MEMORY
            if (managed) {
                // The managed source has already quantized its device drive
                // once, to 16 bits. `hd108GammaCorrect` exists to widen an
                // 8-bit pixel to the 16 this chipset carries; a fixed 2.8
                // curve on top of a solved drive is the second shaping stage
                // B1 and section 6 of the spec forbid after the device
                // solve, and unlike UCS7604's `mGamma.value_or(2.8f)` this
                // one is hardcoded -- no caller could have chosen otherwise.
                loadAndScaleRGB16(&r16, &g16, &b16);
            } else
#endif
            {
                u8 b0, b1, b2;
                loadAndScaleRGB(&b0, &b1, &b2);  // wire order
                r16 = hd108GammaCorrect(b0);
                g16 = hd108GammaCorrect(b1);
                b16 = hd108GammaCorrect(b2);
            }
            *back_ins++ = f0;
            *back_ins++ = f1;
            *back_ins++ = static_cast<u8>(r16 >> 8);
            *back_ins++ = static_cast<u8>(r16 & 0xFF);
            *back_ins++ = static_cast<u8>(g16 >> 8);
            *back_ins++ = static_cast<u8>(g16 & 0xFF);
            *back_ins++ = static_cast<u8>(b16 >> 8);
            *back_ins++ = static_cast<u8>(b16 & 0xFF);
            stepDithering();
            advanceData();
            ++num_leds;
        }
        const fl::size latch = num_leds / 2 + 4;
        for (fl::size i = 0; i < latch; i++) {
            *back_ins++ = 0xFF;  // end frame
        }
    }

  private:
    // vtable emulation
    void* mPixelController = nullptr;
    Rgbw mRgbw;
    Rgbww mRgbww;
    loadAndScaleRGBWFunction mLoadAndScaleRGBW = nullptr;
    loadAndScaleRGBWWFunction mLoadAndScaleRGBWW = nullptr;
    loadAndScaleRGBFunction mLoadAndScaleRGB = nullptr;
    loadAndScaleRGBWUnorderedFunction mLoadAndScaleRGBWUnordered = nullptr;
    loadAndScaleRGBWWUnorderedFunction mLoadAndScaleRGBWWUnordered = nullptr;
    loadRawPremixedFunction mLoadRawPremixed = nullptr;
    loadRawBulkFunction mLoadRawBulk = nullptr;
    loadScaledRGBBulkFunction mLoadScaledRGBBulk = nullptr;
    EOrder mSourceOrder = RGB;
    detail::RgbwConvertFn mRgbwConvert = nullptr;
    detail::RgbwConvertBulkFn mRgbwConvertBulk = nullptr;
    detail::RgbwwConvertFn mRgbwwConvert = nullptr;
    detail::RgbwwConvertBulkFn mRgbwwConvertBulk = nullptr;
    u8 mWireOrder[3] = {0, 1, 2};
#if !FL_PLATFORM_HAS_TINY_MEMORY
    loadAndScaleRGB16Function mLoadAndScaleRGB16 = nullptr;
#endif
    // Wire byte i comes from source channel mOrder[i]. Identity unless
    // setColorOrder() is called; PixelIteratorAny is the caller.
    u8 mOrder[3] = {0, 1, 2};
    // Inverse of mOrder: source channel c is stored at wire byte
    // mOrderSlot[c]. Set with mOrder, so the bulk load needs no reorder.
    u8 mOrderSlot[3] = {0, 1, 2};
    // NOTE: mLoadAndScale_APA102_HD removed - use fl::loadAndScale_APA102_HD<RGB_ORDER>() from apa102.h encoder
    // NOTE: mLoadAndScale_WS2816_HD removed - use fl::loadAndScale_WS2816_HD<RGB_ORDER>() from ws2816.h encoder
    stepDitheringFunction mStepDithering = nullptr;
    advanceDataFunction mAdvanceData = nullptr;
    sizeFunction mSize = nullptr;
    hasFunction mHas = nullptr;
    #if FASTLED_HD_COLOR_MIXING
    loadRGBScaleAndBrightnessFunction mLoadRGBScaleAndBrightness = nullptr;
    getHdScaleFunction mGetHdScale = nullptr;
    #endif
};


// ===========================================================================
// Implementation of adapter advance() methods
// ===========================================================================
// These implementations are defined here (after PixelIterator is complete)
// because they require calling methods on the fully-defined PixelIterator type.

namespace detail {

// ScaledPixelIteratorRGB implementation
inline void ScaledPixelIteratorRGB::advance() FL_NO_EXCEPT {
    if (!mPixels) {
        mHasValue = false;
        return;
    }

    if (mPixels->has(1)) {
        u8 b0, b1, b2;
        mPixels->loadAndScaleRGB(&b0, &b1, &b2);
        mCurrent = array<u8, 3>{{b0, b1, b2}};  // Wire order bytes
        mPixels->stepDithering();
        mPixels->advanceData();
        mHasValue = true;
    } else {
        mHasValue = false;
    }
}

// ScaledPixelIteratorRGBW implementation
inline void ScaledPixelIteratorRGBW::advance() FL_NO_EXCEPT {
    if (!mPixels) {
        mHasValue = false;
        return;
    }

    if (mPixels->has(1)) {
        u8 b0, b1, b2, b3;
        mPixels->loadAndScaleRGBW(&b0, &b1, &b2, &b3);
        mCurrent = array<u8, 4>{{b0, b1, b2, b3}};  // Wire order bytes
        mPixels->stepDithering();
        mPixels->advanceData();
        mHasValue = true;
    } else {
        mHasValue = false;
    }
}

// ScaledPixelIteratorRGBWW implementation (issue #2558)
inline void ScaledPixelIteratorRGBWW::advance() FL_NO_EXCEPT {
    if (!mPixels) {
        mHasValue = false;
        return;
    }

    if (mPixels->has(1)) {
        u8 b0, b1, b2, b3, b4;
        mPixels->loadAndScaleRGBWW(&b0, &b1, &b2, &b3, &b4);
        mCurrent = array<u8, 5>{{b0, b1, b2, b3, b4}};  // Wire-order 5 bytes
        mPixels->stepDithering();
        mPixels->advanceData();
        mHasValue = true;
    } else {
        mHasValue = false;
    }
}

#if FASTLED_HD_COLOR_MIXING
// ScaledPixelIteratorBrightness implementation
//
// Named load() rather than advance() because it advances nothing. It must not
// call stepDithering()/advanceData(): the RGB adapter alongside owns the
// shared cursor, and both moving it consumed two source pixels per emitted
// LED and halved the strip (#4321).
inline void ScaledPixelIteratorBrightness::load() FL_NO_EXCEPT {
    if (!mPixels) {
        return;
    }

    // ColorAdjustment::brightness -- a per-strip constant, so the same value
    // is correct at every position and no cursor movement is needed.
    u8 r, g, b, brightness;
    mPixels->loadRGBScaleAndBrightness(&r, &g, &b, &brightness);
    mCurrent = brightness;
}
#endif  // FASTLED_HD_COLOR_MIXING

// ScaledPixelIteratorRGB16 implementation
inline void ScaledPixelIteratorRGB16::advance() FL_NO_EXCEPT {
    if (!mPixels) {
        mHasValue = false;
        return;
    }

    if (mPixels->has(1)) {
        // Wire-ordered, colour-corrected, brightness-scaled pixel bytes.
        //
        // This used to branch on FASTLED_HD_COLOR_MIXING and call
        // loadRGBScaleAndBrightness() here, treating its three outputs as the
        // pixel. They are not the pixel: that call returns
        // ColorAdjustment::color -- the correction *scale* at full
        // brightness, a per-strip constant -- for a caller that will apply it
        // to a pixel itself. So every LED came out the same colour and the
        // frame never reached the wire (#4323). WS2816, the only user of this
        // range, showed one flat tint on every non-AVR build.
        //
        // loadAndScaleRGB() is the call that loads the pixel. It applies
        // `premixed`, which already carries brightness, so there is no
        // separate brightness step left to do. The old branch existed to
        // defer brightness to 16-bit precision, but it was producing a
        // constant rather than extra precision, so nothing is given up by
        // dropping it. Doing that properly needs a primitive that loads the
        // pixel scaled at full brightness, which PixelIterator does not
        // expose today.
#if !FL_PLATFORM_HAS_TINY_MEMORY
        // The wide load the comment above asks for (P8, #4042). For an
        // ordinary controller it is `map8_to_16` of the same 8-bit pixel, so
        // an unbound channel is byte-identical to what this did before. A
        // colour-managed source instead quantizes its s16.16 drive straight
        // to 16 bits, which is what lets a 16-bit encoder reach more than 256
        // levels.
        u16 r16, g16, b16;
        mPixels->loadAndScaleRGB16(&r16, &g16, &b16);
#else
        // TINY carries no colour pipeline, so there is nothing wider than the
        // 8-bit pixel to load and the extra function pointer is not spent.
        u8 b0, b1, b2;
        mPixels->loadAndScaleRGB(&b0, &b1, &b2);

        const u16 r16 = fl::map8_to_16(b0);
        const u16 g16 = fl::map8_to_16(b1);
        const u16 b16 = fl::map8_to_16(b2);
#endif

        mCurrent = array<u16, 3>{{r16, g16, b16}};  // Wire order 16-bit channels
        mPixels->stepDithering();
        mPixels->advanceData();
        mHasValue = true;
    } else {
        mHasValue = false;
    }
}

} // namespace detail


}  // namespace fl
