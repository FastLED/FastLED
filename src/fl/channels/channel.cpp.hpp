/// @file channel.cpp
/// @brief LED channel implementation

#include "platforms/is_platform.h"
#include "fl/channels/channel.h"
#include "fl/channels/channel_events.h"
#include "fl/channels/config.h"
#include "fl/channels/data.h"
#include "fl/channels/driver.h"
#include "fl/channels/manager.h"
#include "fl/stl/atomic.h"
#include "fl/log/log.h"
#include "fl/channels/options.h"
#include "fl/channels/pipeline_binding.h"
#include "fl/gfx/pixel_iterator_any.h"
#include "pixel_controller.h"
#include "fl/system/trace.h"

#include "fl/system/pin.h"
#include "fl/chipsets/encoders/ucs7604.h"
#include "fl/chipsets/ucs7604.h"
#include "fl/math/ease.h"
#include "fl/stl/iterator.h"
#include "fl/system/engine_events.h"
#include "fl/math/xymap.h"
#include "fl/stl/singleton.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/compiler_control.h"  // IWYU pragma: keep - FL_UNUSED

namespace fl {

namespace {

/// @brief Encapsulates pixel iterator construction with optional XYMap reordering
class ReorderingPixelIteratorAny {
  private:
    /// @brief Get thread-local buffer for addressing transformation
    /// @return Reference to thread-local CRGB vector (reused across calls)
    static fl::vector<CRGB>& getReorderBufferTLS() FL_NO_EXCEPT {
        return SingletonThreadLocal<fl::vector<CRGB>>::instance();
    }
    // Initialized before mPixelIterator, which may reference it.
    fl::optional<PixelController<RGB, 1, 0xFFFFFFFF>> mAddressedController;
    PixelIteratorAny mPixelIterator;
#if FL_COLOR_PROFILE_RUNTIME
    // Present only when a colour profile is bound. The managed source keeps
    // a reference to the controller it wraps, so it has to outlive the
    // iterator built over it -- both live here, for the frame.
    //
    // Raw storage rather than the types themselves, because naming them here
    // is what made the whole colour pipeline reachable from `show()` and cost
    // every sketch ~3.5 KB of flash. `colorPipelineHooks()` builds into this,
    // and only `setColorProfile` installs those hooks -- so a program that
    // never binds a profile never references the pipeline and the linker
    // drops it.
    FL_ALIGNAS(8) unsigned char mManagedSourceStorage[kColorPipelineSourceStorage];
    FL_ALIGNAS(8) unsigned char mManagedIteratorStorage[kColorPipelineIteratorStorage];
    PixelIterator* mManagedIterator = nullptr;
#endif

    PixelController<RGB, 1, 0xFFFFFFFF>& applyAddressing(
        PixelController<RGB, 1, 0xFFFFFFFF>& pixels,
        const XYMap* addressing, const fl::string& channelName) FL_NO_EXCEPT {
        FL_UNUSED(channelName);  // only consumed by FL_ERROR, a no-op on small platforms
        if (!addressing) {
            return pixels;
        }

        u16 numLeds = pixels.size();
        u16 width = addressing->getWidth();
        u16 height = addressing->getHeight();
        if (width == 0 || height == 0 || numLeds == 0) {
            return pixels;
        }
        u32 expectedLeds = static_cast<u32>(width) * static_cast<u32>(height);

        // Validate that XYMap dimensions match channel LED count
        if (expectedLeds != numLeds) {
            FL_ERROR("Channel '" << channelName << "': XYMap dimensions (" << width << "x" << height << "=" << expectedLeds << ") don't match LED count (" << numLeds << "). Addressing transformation may produce unexpected results.");
        }

        // Cast mData to CRGB array
        const CRGB* pixelArray = (const CRGB*)pixels.mData;

        // Get thread-local buffer (reuses allocation if size unchanged)
        fl::vector<CRGB>& buffer = getReorderBufferTLS();
        buffer.clear();
        buffer.resize(numLeds);
        if (buffer.size() != numLeds) {
            FL_ERROR("Channel '" << channelName << "': Failed to allocate XYMap reorder buffer for " << numLeds << " LEDs");
            return pixels;
        }

        // Fill buffer by mapping each physical index to its source
        for (u16 physicalIdx = 0; physicalIdx < numLeds; physicalIdx++) {
            u16 x = physicalIdx % width;
            u16 y = physicalIdx / width;
            u16 sourceIdx = addressing->mapToIndex(x, y);
            buffer[physicalIdx] = (sourceIdx < numLeds) ? pixelArray[sourceIdx] : CRGB::Black;
        }

        // Construct PixelController with reordered buffer
        mAddressedController.emplace(
            buffer.data(), buffer.size(),
            pixels.mColorAdjustment, DISABLE_DITHER);
        return mAddressedController.value();
    }

  public:
    /// @brief Construct pixel iterator with optional addressing transformation
    /// @param pixels Source pixel controller
    /// @param addressing Optional XYMap for transformation
    /// @param rgbOrder RGB color order
    /// @param rgbw RGBW settings
    /// @param channelName Channel name for error messages
    ReorderingPixelIteratorAny(
        PixelController<RGB, 1, 0xFFFFFFFF>& pixels,
        const XYMap* addressing,
        EOrder rgbOrder,
        Rgbw rgbw,
        Rgbww rgbww,
        const fl::string& channelName,
#if FL_COLOR_PIPELINE_SHARED
        const StreamingPipelineQ16* pipeline,
#else
        StreamingPipelineQ16* pipeline,
#endif
        u8 ditherPhase, u8 brightness) FL_NO_EXCEPT
        : mPixelIterator(applyAddressing(pixels, addressing, channelName),
                         rgbOrder, rgbw, rgbww) {
        FL_UNUSED(pipeline);
        FL_UNUSED(ditherPhase);  // read only by the colour-managed source
        FL_UNUSED(brightness);   // read only by the colour-managed source

#if FL_COLOR_PROFILE_RUNTIME
        const ColorPipelineHooks& hooks = colorPipelineHooks();
        if (pipeline != nullptr && hooks.makeIterator != nullptr) {
            // Colour-managed: build the iterator over a streaming source
            // instead of over the order-variant controller. The source
            // applies the colour order itself, so it wraps the RGB-ordered
            // controller -- whichever of the two that is after addressing.
            PixelController<RGB, 1, 0xFFFFFFFF>& base =
                mAddressedController ? mAddressedController.value() : pixels;
            mManagedIterator = hooks.makeIterator(
                mManagedSourceStorage, mManagedIteratorStorage, base, rgbOrder,
                *pipeline, rgbw, rgbww, ditherPhase, brightness);
        }
#endif
    }

    ~ReorderingPixelIteratorAny() FL_NO_EXCEPT {
#if FL_COLOR_PROFILE_RUNTIME
        // Placement-new'd into our own storage, so the teardown goes back
        // through the hooks too -- this file must not name the types.
        if (mManagedIterator != nullptr) {
            const ColorPipelineHooks& hooks = colorPipelineHooks();
            if (hooks.destroyIterator != nullptr) {
                hooks.destroyIterator(mManagedSourceStorage,
                                      mManagedIteratorStorage);
            }
            mManagedIterator = nullptr;
        }
#endif
    }

    /// @brief Get the constructed pixel iterator
    ///
    /// The colour-managed one when a profile is bound, the legacy one
    /// otherwise. Everything downstream sees the same type either way, which
    /// is why the encoders need no branch of their own.
    PixelIterator& get() FL_NO_EXCEPT {
#if FL_COLOR_PROFILE_RUNTIME
        if (mManagedIterator != nullptr) {
            return *mManagedIterator;
        }
#endif
        return mPixelIterator.get();
    }
    const PixelIterator& get() const FL_NO_EXCEPT {
        return const_cast<ReorderingPixelIteratorAny*>(this)->get();
    }

    /// True when `get()` hands back the colour-managed iterator.
    ///
    /// Not the same question as "is a profile configured". The managed
    /// iterator exists only when a pipeline was actually built and the hooks
    /// were installed; a channel can have a profile on its options and still
    /// be iterating the legacy controller -- a rejected binding, or a build
    /// where the seam is not linked. Asking the options instead would send
    /// 8-bit legacy pixels down the no-gamma path.
    bool isManaged() const FL_NO_EXCEPT {
#if FL_COLOR_PROFILE_RUNTIME
        return mManagedIterator != nullptr;
#else
        return false;
#endif
    }
};

/// @brief Out-of-line cold-path emitter for the #2517 silent-drop
/// DISABLED-driver diagnostic in `Channel::showPixels`.
///
/// `showPixels` runs every frame, but this diagnostic is gated behind a
/// one-shot latch (`mDisabledDriverWarned`) and only fires when a bound
/// driver has been runtime-disabled (typically by
/// `FastLED.setExclusiveDriver<OtherBus>()`). Inlining the two
/// alternative FL_ERROR chains was costing ~10 `operator<<`
/// instantiations in showPixels' prologue/epilogue for code that runs
/// at most once per channel lifetime. Splitting matches the same
/// pattern the maintainer adopted for `resolveDynamicDriver()` in PR
/// #2830 â€” keep the diagnostic chain in a `FL_NO_INLINE` helper so it
/// can't fold back into the hot path. (#2773 follow-up to #2832.)
#if FASTLED_LOG_RUNTIME_ENABLED  // only caller is guarded the same way
FL_NO_INLINE
static void emitDisabledDriverError(const fl::string& channelName,
                                    const fl::string& driverName,
                                    const fl::string& exclusive) FL_NO_EXCEPT {
    FL_UNUSED(channelName);  // only consumed by FL_ERROR, a no-op on small platforms
    FL_UNUSED(driverName);
    if (!exclusive.empty()) {
        FL_ERROR("Channel '" << channelName << "': bound driver '" << driverName << "' is currently DISABLED by exclusive-driver selection '" << exclusive << "'. Frame will be silently dropped. Resolve with: FastLED.enableDrivers<fl::Bus::" << driverName << ">() or FastLED.enableAllDrivers().");
    } else {
        FL_ERROR("Channel '" << channelName << "': bound driver '" << driverName << "' is currently DISABLED. Frame will be silently dropped. Resolve with: FastLED.enableDrivers<fl::Bus::" << driverName << ">() or FastLED.enableAllDrivers().");
    }
}
#endif  // FASTLED_LOG_RUNTIME_ENABLED

}  // anonymous namespace


i32 Channel::nextId() FL_NO_EXCEPT {
    static fl::atomic<i32> gNextChannelId(0); // okay static in header
    return gNextChannelId.fetch_add(1);
}

fl::string Channel::makeName(i32 id, const fl::optional<fl::string>& configName) FL_NO_EXCEPT {
    if (configName.has_value()) {
        return configName.value();
    }
    // Auto-naming `"Channel_<id>"` only matters for diagnostics â€” in release
    // builds (NDEBUG â†’ FASTLED_LOG_VERBOSITY=0 per Stage 1) every FL_WARN /
    // FL_ERROR site that reads mName collapses to `do { } while(0)`, so the
    // string and the supporting `fl::to_string` + `operator+` chain go
    // unused. Empty in release saves the `fl::to_string<i64>` instantiation
    // plus the heap allocation per Channel ctor. See #2942 / #2886.
#if FASTLED_LOG_RUNTIME_ENABLED
    return "Channel_" + fl::to_string(static_cast<i64>(id));
#else
    (void)id;
    return {};
#endif
}

ChannelPtr Channel::create(const ChannelConfig &config) FL_NO_EXCEPT {
    return createWithEncoder(config, EncoderAvailability::select(config.chipset),
                             config.options.mBus, config.options.mBusWhich);
}

ChannelPtr Channel::createWithEncoder(const ChannelConfig &config,
                                      PixelEncoder encoder, Bus bus, u8 which) FL_NO_EXCEPT {
    // Late binding strategy: Always create with empty driver
    // Engine binding happens on first showPixels() call:
    // - Affinity channels: Look up by name and cache
    // - Non-affinity channels: Select dynamically each frame

    auto channel = fl::make_shared<Channel>(config.chipset, config.mLeds,
                                              config.rgb_order, config.options, encoder);
    channel->mBus = bus;
    channel->mBusWhich = which;
    channel->mSettings.mBus = bus;
    channel->mSettings.mBusWhich = which;
    // Consume every caller-owned field before any callback can mutate it.
    auto name = makeName(channel->mId, config.mName);
    auto& events = ChannelEvents::instance();
#if FL_COLOR_PROFILE_RUNTIME
    if (channel->reconcileColorProfile(config.options)) {
        events.onColorProfileFallback(
            ColorProfileEvent{channel->id(), channel->colorProfileStatus(), {}});
    }
#endif
    channel->mName = fl::move(name);
    events.onChannelCreated(*channel);
    return channel;
}

int Channel::getPin() const FL_NO_EXCEPT {
    if (const ClocklessChipset* cs = mChipset.ptr<ClocklessChipset>()) {
        return cs->pin;
    }
    if (const SpiChipsetConfig* spi = mChipset.ptr<SpiChipsetConfig>()) {
        return spi->dataPin;
    }
    return -1;
}

const ChipsetTimingConfig& Channel::getTiming() const FL_NO_EXCEPT {
    if (const ClocklessChipset* cs = mChipset.ptr<ClocklessChipset>()) {
        return cs->timing;
    }
    static const ChipsetTimingConfig sEmpty(0, 0, 0, 0);
    return sEmpty;
}

Channel::Channel(const ChipsetVariant& chipset, fl::span<CRGB> leds,
                 EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
    : Channel(chipset, leds, rgbOrder, options, EncoderAvailability::select(chipset)) {}

Channel::Channel(const ChipsetVariant& chipset, fl::span<CRGB> leds,
                 EOrder rgbOrder, const ChannelOptions& options, PixelEncoder encoder) FL_NO_EXCEPT
    : CPixelLEDController<RGB>(RegistrationMode::DeferRegister)  // Defer registration until FastLED.add()
    , mChipset(chipset)
    , mPixelEncoder(encoder)
    , mRgbOrder(rgbOrder)
    , mDriver()  // Empty weak_ptr - late binding on first showPixels()
    , mBus(options.mBus)  // Bus selection (#2459)
    , mBusWhich(options.mBusWhich)
    , mId(nextId())
    , mName(makeName(mId)) {
    // NOTE: Do NOT call fl::pinMode() here. The pin may already be
    // configured for SPI output by a persistent driver (ChannelEngineSpi).
    // Calling pinMode(InputPulldown) would disconnect the SPI MOSI from the
    // GPIO matrix, causing subsequent transmissions to produce no output.
    // The driver will configure the pin when it first uses it.

    // Set the LED data array
    setLeds(leds);

    // Channels owns its options; copy only the legacy rendering fields into
    // the base controller.
    mSettings = options;

    // Set color correction/temperature/dither/rgbw from ChannelOptions
    syncLegacySettings();

    // Create ChannelData during construction with chipset variant
    mChannelData = ChannelData::create(mChipset);
}

// Backwards-compatible constructor (deprecated)
Channel::Channel(int pin, const ChipsetTimingConfig& timing, fl::span<CRGB> leds,
                 EOrder rgbOrder, const ChannelOptions& options) FL_NO_EXCEPT
    : CPixelLEDController<RGB>(RegistrationMode::DeferRegister)  // Defer registration until FastLED.add()
    , mChipset(ClocklessChipset(pin, timing))  // Convert to variant
    , mPixelEncoder(EncoderAvailability::select(mChipset))
    , mRgbOrder(rgbOrder)
    , mDriver()  // Empty weak_ptr - late binding on first showPixels()
    , mBus(options.mBus)  // Bus selection (#2459)
    , mBusWhich(options.mBusWhich)
    , mId(nextId())
    , mName(makeName(mId)) {
    // NOTE: Do NOT call fl::pinMode() here â€” see comment in the
    // Channel(ChipsetVariant, span, EOrder, ChannelOptions) constructor.

    // Set the LED data array
    setLeds(leds);

    // Channels owns its options; synchronize the base rendering fields.
    mSettings = options;

    // Set color correction/temperature/dither/rgbw from ChannelOptions
    syncLegacySettings();

    // Create ChannelData during construction
    mChannelData = ChannelData::create(mChipset);
}

Channel::~Channel() FL_NO_EXCEPT {
    auto& events = ChannelEvents::instance();
    events.onChannelBeginDestroy(*this);
}

void Channel::syncLegacySettings() FL_NO_EXCEPT {
    mLegacySettings.mCorrection = mSettings.mCorrection;
    mLegacySettings.mTemperature = mSettings.mTemperature;
    mLegacySettings.mDitherMode = mSettings.mDitherMode;
    mLegacySettings.mWhiteCfg = mSettings.mWhiteCfg;
    // Active white config assigned straight into ChannelOptions.mWhiteCfg
    // never passed through setRgbw()/setRgbww(): install its conversion here
    // (#4795).
    if (const Rgbw* rgbw = mLegacySettings.mWhiteCfg.ptr<Rgbw>()) {
        if (rgbw->active()) {
            detail::enable_rgbw_conversion();
        }
    } else if (const Rgbww* rgbww = mLegacySettings.mWhiteCfg.ptr<Rgbww>()) {
        if (rgbww->active()) {
            detail::enable_rgbww_conversion();
        }
    }
    if (const auto* rgbw = mSettings.mWhiteCfg.ptr<Rgbw>()) {
        prepare_rgbw_colorimetric(*rgbw);
        detail::enable_rgbw_power_estimate();
    }
}

#ifndef FL_IS_AVR
void Channel::onSettingsChanged(SettingsChange change) FL_NO_EXCEPT {
    // Frame completion restores dithering through the base setter. Dithering
    // does not change pipeline coefficients and must not rebuild the pipeline.
    mSettings.mDitherMode = mLegacySettings.mDitherMode;
    if (change == SettingsChange::Dither) return;
    mSettings.mWhiteCfg = mLegacySettings.mWhiteCfg;
    if (change == SettingsChange::Correction || change == SettingsChange::Temperature) {
        mStaticProfileCleared = true;
        if (change == SettingsChange::Correction) {
            mSettings.setLegacyCorrection(mLegacySettings.mCorrection);
        } else {
            mSettings.setLegacyTemperature(mLegacySettings.mTemperature);
        }
    }
#if FL_COLOR_PROFILE_RUNTIME
    reconcileColorProfile(mSettings);
#endif
}
#endif

#if FL_COLOR_PROFILE_RUNTIME
void Channel::raiseColorProfileFallback(const char* reason) FL_NO_EXCEPT {
    mColorProfileFallback = true;
    mProfileBindingAccepted = !detail::colorProfileStrictMode();
    // C5's one-time warning. The event fired by the callers is the
    // machine-readable half; this is the half a sketch sees without
    // subscribing to anything (#4333). Strict mode turns the same condition
    // into a disabled channel, so say which happened.
    if (mWarnedColorProfileFallback) {
        return;
    }
    if (mProfileBindingAccepted) {
        FL_WARN("Channel " << id() << ": color management requested but " << reason << "; falling back to the legacy path");
    } else {
        FL_WARN("Channel " << id() << ": color management requested but " << reason << "; strict mode disables this channel");
    }
    mWarnedColorProfileFallback = true;
}

bool Channel::reconcileColorProfile(const ChannelOptions& options) FL_NO_EXCEPT {
    // A strict-mode rejection disables the channel. Remember whether the
    // current disabled state is ours, so that withdrawing the rejection
    // re-enables the channel without also overriding a caller's own
    // setEnabled(false).
    const bool wasRejectedByUs = mColorProfileFallback && !mProfileBindingAccepted;

    // Recompute from scratch. Reconfiguration must not inherit the verdict of
    // the configuration it replaces: a valid profile applied over a rejected
    // one has to clear the fallback, not keep reporting it.
    mColorProfileFallback = false;
    mProfileBindingAccepted = true;

    // C5's fallback, raised by the two conditions that mean the same thing to
    // a caller: management was asked for and is not happening. The second one
    // -- a profile that binds but builds no pipeline -- is raised further
    // down, once the build has been attempted.
    if (options.mColorProfile.mRequested && !options.hasColorProfile()) {
        raiseColorProfileFallback("no profile bound");
    }
    if (options.mColorProfile.mUseGlobalSourceDefault) {
        mSettings.mColorProfile.mSource = detail::defaultSourceProfile();
    }
    // Guards the build below: a binding already rejected by strict mode must
    // not be built. It is deliberately *not* reused for the enablement
    // branch -- the build can raise the fallback itself (#4345), and reading
    // this stale value there left a strict-mode channel reporting Rejected
    // while still enabled and rendering through the legacy path, which is the
    // one thing strict mode exists to prevent.
    const bool rejectedBeforeBuild = mColorProfileFallback && !mProfileBindingAccepted;

    // Derive the pipeline once, here, rather than per frame: it inverts
    // matrices and bisects a lightness bound. A binding that does not
    // describe a usable pipeline leaves the channel on the legacy path
    // rather than failing -- an unbound channel is the ordinary case, not an
    // error.
    mPipeline.reset();
    const ColorPipelineHooks& hooks = colorPipelineHooks();
    if (!rejectedBeforeBuild && hooks.build != nullptr) {
        // Through the hook, not by name. Calling `buildPipelineForBinding`
        // directly from here is what kept the entire pipeline alive in every
        // build; the pointer is null until `setColorProfile` installs it.
        // Built on the stack first, so a binding that does not describe a
        // usable pipeline costs no allocation -- that is the failing half of
        // an ordinary unbound channel, not an exceptional path.
        StreamingPipelineQ16 pipeline;
        if (hooks.build(mSettings.mColorProfile, mSettings, mChipset,
                        &pipeline)) {
#if FL_COLOR_PIPELINE_SHARED
            mPipeline = fl::make_shared<StreamingPipelineQ16>(pipeline);
#else
            mPipeline = fl::make_unique<StreamingPipelineQ16>(pipeline);
#endif
        } else if (options.hasColorProfile()) {
            // R6: a profile outside the numerical bounds must "fail
            // explicitly" and "not become native-drive input". A binding that
            // cannot produce a pipeline used to leave every reporting surface
            // saying the channel was fine -- Configured, no fallback flag, no
            // warning -- while it rendered through the legacy path (#4345).
            //
            // This reports; it does not reject. Refusing the binding at
            // setColorProfile() time is R6's fuller reading and needs the
            // published coefficient bounds it also asks for, which do not
            // exist yet.
            raiseColorProfileFallback("bound profile builds no usable pipeline");
        }
    }

    // Recomputed after the build, so a rejection raised by a failed build
    // reaches this branch.
    const bool rejectedNow = mColorProfileFallback && !mProfileBindingAccepted;
    if (rejectedNow) {
        setEnabled(false);
    } else if (wasRejectedByUs) {
        setEnabled(true);
    }
    return mColorProfileFallback;
}
#endif

void Channel::applyConfig(const ChannelConfig& config) FL_NO_EXCEPT {
    const auto* currentClockless = mChipset.ptr<ClocklessChipset>();
    const auto* incomingClockless = config.chipset.ptr<ClocklessChipset>();
    const auto* currentSpi = mChipset.ptr<SpiChipsetConfig>();
    const auto* incomingSpi = config.chipset.ptr<SpiChipsetConfig>();
    const bool compatible = currentClockless && incomingClockless
        ? currentClockless->timing == incomingClockless->timing &&
              currentClockless->timing.allow_wave3 == incomingClockless->timing.allow_wave3 &&
              currentClockless->timing.allow_gaps == incomingClockless->timing.allow_gaps &&
              currentClockless->encoder == incomingClockless->encoder
        : currentSpi && incomingSpi && currentSpi->timing == incomingSpi->timing &&
              currentSpi->spiBus == incomingSpi->spiBus;
    if (!compatible) {
        FL_WARN("Channel " << id() << ": applyConfig rejected, chipset conflicts with the existing binding");
        return;
    }
    if (config.options.mBus != Bus::AUTO &&
        (config.options.mBus != mBus || config.options.mBusWhich != mBusWhich)) {
        FL_WARN("Channel " << id() << ": applyConfig rejected, bus conflicts with the existing binding");
        return;
    }
    mRgbOrder = config.rgb_order;
    if (config.mName.has_value()) {
        mName = config.mName.value();
    }
    setLeds(config.mLeds);
    // Replace Channel-owned options and synchronize the base rendering fields.
    mSettings = config.options;
#if !FL_COLOR_PROFILE_RUNTIME && !defined(FL_IS_AVR)
    // Tiny options cannot carry a replacement profile; applying them is a
    // legacy transition, just like the base correction/temperature setters.
    mStaticProfileCleared = true;
#endif
    mSettings.mBus = mBus;
    mSettings.mBusWhich = mBusWhich;
    syncLegacySettings();
    auto& events = ChannelEvents::instance();
#if FL_COLOR_PROFILE_RUNTIME
    if (reconcileColorProfile(config.options)) {
        events.onColorProfileFallback(ColorProfileEvent{id(), colorProfileStatus(), {}});
    }
#endif
    events.onChannelConfigured(*this, config);
}

int Channel::getClockPin() const FL_NO_EXCEPT {
    if (const SpiChipsetConfig* spi = mChipset.ptr<SpiChipsetConfig>()) {
        return spi->clockPin;
    }
    return -1;  // Clockless chipsets don't have a clock pin
}


namespace {

/// @brief Encode UCS7604 pixel data into the channel data buffer
/// @param data Output byte vector (cleared by caller)
/// @param pixelIterator Pixel iterator with color order and RGBW conversion
/// @param encoder ClocklessEncoder value identifying the UCS7604 mode
/// @param settings Channel settings (for gamma override)
/// @param rgbOrder RGB ordering for current control reordering
bool writeUCS7604(fl::vector_psram<u8>* data, PixelIterator& pixelIterator,
                  ClocklessEncoder encoder, const ChannelOptions& settings,
                  EOrder rgbOrder, bool managed) FL_NO_EXCEPT {
    // Map encoder enum to UCS7604Mode
    UCS7604Mode mode;
    switch (encoder) {
        case ClocklessEncoder::CLOCKLESS_ENCODER_UCS7604_8BIT:
            mode = UCS7604Mode::UCS7604_MODE_8BIT_800KHZ;
            break;
        case ClocklessEncoder::CLOCKLESS_ENCODER_UCS7604_16BIT:
            mode = UCS7604Mode::UCS7604_MODE_16BIT_800KHZ;
            break;
        case ClocklessEncoder::CLOCKLESS_ENCODER_UCS7604_16BIT_1600:
            mode = UCS7604Mode::UCS7604_MODE_16BIT_1600KHZ;
            break;
        default:
            // Should never happen â€” caller already checked
            mode = UCS7604Mode::UCS7604_MODE_16BIT_800KHZ;
            break;
    }

    // Get current control from global UCS7604 brightness
    UCS7604CurrentControl current = ucs7604::brightness();

    // Reorder current control values to match wire order (same logic as UCS7604ControllerT)
    u8 rgb_currents[3] = {current.r, current.g, current.b};
    u8 pos0 = (static_cast<int>(rgbOrder) >> 6) & 0x3;
    u8 pos1 = (static_cast<int>(rgbOrder) >> 3) & 0x3;
    u8 pos2 = (static_cast<int>(rgbOrder) >> 0) & 0x3;
    UCS7604CurrentControl wire_current(
        rgb_currents[pos0], rgb_currents[pos1], rgb_currents[pos2], current.w);

    // Get gamma LUT.
    //
    // Only the unbound path uses it. With a profile bound the pixel source
    // has already produced the device drive and quantized it once, to 16
    // bits, so widening it again through a curve is the second shaping stage
    // B1 and section 6 forbid after the device solve -- and the 2.8 here is
    // `value_or`'s default rather than anything the caller asked for, since
    // `setColorProfile` clears `mGamma`. #4326.
    // The iterator's own state, not the options'. `hasColorProfile()` says a
    // profile is configured; it does not say the managed iterator was built.
    // A rejected binding leaves the legacy controller in place, and taking
    // the no-gamma path over its 8-bit pixels would drop a stage that path
    // still needs.
    const bool wide_source = managed;
    float gamma = settings.mGamma.value_or(2.8f);
    fl::shared_ptr<const Gamma8> gamma8 = Gamma8::getOrCreate(gamma);

    bool is_rgbw = pixelIterator.get_rgbw().active();
    size_t num_leds = pixelIterator.size();

    // (#2558) UCS7604 is a 4-channel chipset (always RGBW). If the user
    // configured this channel for 5-channel RGBWW (warm-W + cool-W), the
    // chipset can't carry the second W byte. Warn loudly â€” silently dropping
    // the white channels would be very hard to diagnose. The pixel iterator
    // continues to emit RGB-only bytes (is_rgbw=false) so the strip still
    // lights up, just without the W diode.
    if (pixelIterator.get_rgbww().active() && !is_rgbw) {
        FL_WARN_ONCE("UCS7604 cannot carry 5-channel RGBWW â€” this chipset "
                     "always emits 4-channel RGBW. The warm/cool white "
                     "channels in your Rgbww config will be dropped. "
                     "Set ChannelOptions.mWhiteCfg = Rgbw{...} instead to "
                     "silence this warning.");
    }

    // The frame includes a 15-byte preamble and up to two padding bytes.
    constexpr size_t maxSize = static_cast<size_t>(-1);
    if (num_leds > (maxSize - 17) / ucs7604BytesPerLed(mode, is_rgbw)) {
        return false;
    }
    const size_t expectedSize = ucs7604FrameBytes(num_leds, mode, is_rgbw);
    encodeUCS7604(pixelIterator, num_leds, fl::back_inserter(*data),
                  mode, wire_current, is_rgbw, gamma8.get(), wide_source);
    return data->size() == expectedSize;
}

} // anonymous namespace

namespace {

/// Shared color-managed SPI override check. Keeping it out of the per-chipset
/// leaves avoids duplicating the optional pipeline hook in every writer.
FL_NO_INLINE
bool tryEncodeManagedSpi(Channel& channel, PixelIterator& pixels,
                         bool managed, detail::ChannelFrameOutput& output,
                         SpiChipset chipset)
    FL_NO_EXCEPT {
#if FL_COLOR_PROFILE_RUNTIME
    if (!managed) {
        return false;
    }
    const ColorPipelineHooks& hooks = colorPipelineHooks();
    return hooks.encodeManagedSpi != nullptr &&
           hooks.encodeManagedSpi(pixels, &output, chipset, channel);
#else
    FL_UNUSED(channel);
    FL_UNUSED(pixels);
    FL_UNUSED(managed);
    FL_UNUSED(output);
    FL_UNUSED(chipset);
    return false;
#endif
}

SpiChipset spiChipsetFor(const Channel& channel) FL_NO_EXCEPT {
    const SpiChipsetConfig* spi =
        channel.getChipset().ptr<SpiChipsetConfig>();
    return spi->timing.chipset;
}

}  // anonymous namespace

FL_NO_INLINE
bool Channel::encodeWS2812(Channel&, PixelIterator& pixels,
                           bool, fl::vector_psram<u8>& output) FL_NO_EXCEPT {
    pixels.writeWS2812(&output);
    return true;
}

FL_NO_INLINE
bool Channel::encodeTM1812RGBWW(Channel&, PixelIterator& pixels,
                                bool, fl::vector_psram<u8>& output) FL_NO_EXCEPT {
    const auto pixelCount = static_cast<u64>(pixels.size());
    // Two logical pixels per 12-byte IC frame, including a padded odd pixel.
    const u64 expectedSize = ((pixelCount + 1) / 2) * 12;
    pixels.writeTM1812RGBWW(&output);
    return output.size() == expectedSize;
}

FL_NO_INLINE
bool Channel::encodeTM1908(Channel&, PixelIterator& pixels,
                           bool, fl::vector_psram<u8>& output) FL_NO_EXCEPT {
    // Nine command bytes followed by three bytes per pixel.
    const u64 expectedSize = 9 + static_cast<u64>(pixels.size()) * 3;
    pixels.writeTM1908(&output);
    return output.size() == expectedSize;
}

FL_NO_INLINE
bool Channel::encodeUCS7604(Channel& channel, PixelIterator& pixels,
                            bool managed,
                            fl::vector_psram<u8>& output) FL_NO_EXCEPT {
    const ClocklessChipset* clockless =
        channel.mChipset.ptr<ClocklessChipset>();
    return writeUCS7604(&output, pixels, clockless->encoder, channel.mSettings,
                        channel.mRgbOrder, managed);
}

FL_NO_INLINE
bool Channel::encodeAPA102(Channel& channel, PixelIterator& pixels,
                           bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    const SpiChipset chipset = spiChipsetFor(channel);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame, chipset)) {
        const bool hdGamma = chipset == SpiChipset::APA102HD ||
                             chipset == SpiChipset::DOTSTARHD ||
                             chipset == SpiChipset::HD107HD;
        pixels.writeAPA102(&frame, hdGamma);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeSK9822(Channel& channel, PixelIterator& pixels,
                           bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    const SpiChipset chipset = spiChipsetFor(channel);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame, chipset)) {
        pixels.writeSK9822(&frame, chipset == SpiChipset::SK9822HD);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeWS2801(Channel& channel, PixelIterator& pixels,
                           bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame,
                           spiChipsetFor(channel))) {
        pixels.writeWS2801(&frame);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeWS2803(Channel& channel, PixelIterator& pixels,
                           bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame,
                           spiChipsetFor(channel))) {
        pixels.writeWS2803(&frame);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeP9813(Channel& channel, PixelIterator& pixels,
                          bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame,
                           spiChipsetFor(channel))) {
        pixels.writeP9813(&frame);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeLPD8806(Channel& channel, PixelIterator& pixels,
                            bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame,
                           spiChipsetFor(channel))) {
        pixels.writeLPD8806(&frame);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeLPD6803(Channel& channel, PixelIterator& pixels,
                            bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame,
                           spiChipsetFor(channel))) {
        pixels.writeLPD6803(&frame);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeSM16716(Channel& channel, PixelIterator& pixels,
                            bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame,
                           spiChipsetFor(channel))) {
        pixels.writeSM16716(&frame);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeHD108(Channel& channel, PixelIterator& pixels,
                          bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    if (!tryEncodeManagedSpi(channel, pixels, managed, frame,
                           spiChipsetFor(channel))) {
        pixels.writeHD108(&frame, managed);
    }
    return !frame.failed();
}

FL_NO_INLINE
bool Channel::encodeMY9221(Channel& channel, PixelIterator& pixels,
                           bool managed, fl::vector_psram<u8>& output)
    FL_NO_EXCEPT {
    detail::ChannelFrameOutput frame(output);
    (void)tryEncodeManagedSpi(channel, pixels, managed, frame,
                             spiChipsetFor(channel));
    return !frame.failed();
}

/// @brief Resolve the driver for this channel. Handles dynamic
///        `ChannelManager::selectDriverForChannel` lookup AND the
///        bus-key-miss diagnostic chain. Hoisted out of `showPixels` so the
///        hot path stays compact -- see #2773 item 2.1. This is the only
///        driver-resolution path; there is no pre-bound fast path.
///
/// Marked `noinline` (via `FL_NO_INLINE`) so the compiler doesn't fold the
/// cold body back into `showPixels`.
FL_NO_INLINE
fl::shared_ptr<IChannelDriver> Channel::resolveDynamicDriver() FL_NO_EXCEPT {
#if defined(FASTLED_DISABLE_DYNAMIC_DRIVER) && FASTLED_DISABLE_DYNAMIC_DRIVER
    // Body excluded via FASTLED_DISABLE_DYNAMIC_DRIVER (#2926). The
    // showPixels call site is also gated so this is unreachable; the
    // empty body lets the linker dead-strip ChannelManager::findDriverByName
    // and selectDriverForChannel along with this symbol.
    return {};
#else
    // Build busKey only when we actually need it (mBus != AUTO).
    fl::string busKey;
    if (mBus != Bus::AUTO) {
        busKey = fl::string::from_literal(busDriverName(mBus, mBusWhich, isSpi()));
    }

    fl::shared_ptr<IChannelDriver> driver =
        ChannelManager::instance().selectDriverForChannel(mChannelData, busKey);
    if (!mSettings.mWorker.isDefault()) {
        // Explicit worker isolation must never silently fall back to a
        // different bus or an engine that ignores the requested affinity.
        if (!driver || (mBus != Bus::AUTO && driver->getName() != busKey) ||
            !driver->configureWorker(mSettings.mWorker)) {
            FL_ERROR("Channel: worker configuration rejected - dropping frame");
            mDriver.reset();
            return {};
        }
    }
    mDriver = driver;

    // #2455 / #2459: diagnostic when a typed-Bus request is not honored.
    // Probe via `findDriverByName` (silent) to tell "not enabled", "disabled"
    // and "cannot handle this chipset" apart; each names its own fix.
#if FASTLED_LOG_RUNTIME_ENABLED
    if (mBus != Bus::AUTO && (!driver || driver->getName() != busKey)) {
        // Repeats once a second while the requested driver is unavailable, so
        // the problem stays visible for as long as it lasts.
        const fl::string using_name = driver ? driver->getName()
                                             : fl::string::from_literal("nothing (frame dropped)");
        auto busDriver = ChannelManager::instance().findDriverByName(busKey);
        if (!busDriver) {
            FL_WARN_EVERY(1000, "Channel '" << mName << "': driver '" << busKey
                          << "' is not enabled - falling back to " << using_name
                          << ". Fix: FastLED.enable<fl::Bus::" << busKey
                          << ">() (links only this driver) or FastLED.enableAllDrivers().");
        } else if (!ChannelManager::instance().isDriverEnabled(*busDriver)) {
            FL_WARN_EVERY(1000, "Channel '" << mName << "': driver '" << busKey
                          << "' is disabled - falling back to " << using_name
                          << ". Fix: FastLED.setDriverEnabled(\"" << busKey
                          << "\", true), or drop the setExclusiveDriver() that disabled it.");
        } else {
            FL_WARN_EVERY(1000, "Channel '" << mName << "': driver '" << busKey
                          << "' cannot handle this chipset (bus/chipset mismatch) - falling back to "
                          << using_name << ". Fix: pick a bus that supports this chipset.");
        }
    }
    if (!driver) {
        FL_ERROR("Channel '" << mName << "': No compatible driver found - cannot transmit");
    }
#endif  // FASTLED_LOG_RUNTIME_ENABLED â€” release skips the per-frame
        // driver->getName() != busKey compare + the silent
        // findDriverByName probe (used only to differentiate the
        // FL_ERROR message). The functional return value below is
        // preserved in both builds. See #2952.
    return driver;
#endif  // !FASTLED_DISABLE_DYNAMIC_DRIVER
}

// Cold path of showPixels(): the previous frame's buffer is still owned by the
// driver. Returns false when showPixels() must drop this frame (#4566).
bool Channel::waitForInUseBuffer() FL_NO_EXCEPT {
    FL_WARN("Channel '" << mName << "': showPixels() called while mChannelData is in use by driver, attempting to wait");
    auto driver = mDriver.lock();
    if (!driver) {
        FL_ERROR("Channel '" << mName << "': No driver bound yet the mChannelData is in use - cannot transmit");
        return false;
    }
    // wait until the driver is in a READY state.
    bool ok = driver->waitForReady();
    if (!ok) {
        FL_ERROR("Channel '" << mName << "': Timeout occurred while waiting for driver to become READY");
        return false;
    }
    return !mChannelData->isInUse();
}

// showPixels() is only a dispatcher (#4566): in-use wait, driver resolution,
// encodeFrame(), submitFrame(). Each helper is FL_NO_INLINE so the entry
// point stays small and the bodies exist exactly once.
void Channel::showPixels(PixelController<RGB, 1, 0xFFFFFFFF> &pixels) FL_NO_EXCEPT {
    FL_SCOPED_TRACE;

    // Safety check: don't modify buffer if driver is currently transmitting it
    if (mChannelData->isInUse() && !waitForInUseBuffer()) {
        return;
    }

    // Channels created via the manager-based API (Channel::create(cfg))
    // always resolve their driver dynamically through resolveDynamicDriver(),
    // which handles the busKey construction, ChannelManager lookup, and
    // diagnostics. Legacy addLeds<> controllers no longer go through Channel
    // at all -- they route through fl::SlimBridgeController.
    fl::shared_ptr<IChannelDriver> driver;
#if !defined(FASTLED_DISABLE_DYNAMIC_DRIVER) || !FASTLED_DISABLE_DYNAMIC_DRIVER
    driver = resolveDynamicDriver();
    if (!driver) {
        return;
    }
#else
    // Dynamic-driver lookup gated out via FASTLED_DISABLE_DYNAMIC_DRIVER
    // (#2926). The gate lets `--gc-sections` drop the resolveDynamicDriver
    // body plus the ChannelManager::findDriverByName /
    // selectDriverForChannel chain (~400-900 B). Under this flag, runtime
    // Channels emit nothing -- user accepts the constraint.
    return;
#endif

    if (encodeFrame(pixels)) {
        submitFrame(driver);
    }
}

// Encode `pixels` into mChannelData with the construction-bound encoder and
// fire onChannelDataEncoded (#4566: out of line from showPixels()).
bool Channel::encodeFrame(PixelController<RGB, 1, 0xFFFFFFFF> &pixels) FL_NO_EXCEPT {
    // Build pixel iterator with optional addressing transformation
    // (#2558) Pass both Rgbw and Rgbww from the current rendering settings; the iterator
    // carries both, and the encoder dispatch below picks the right path based
    // on which white-channel variant the controller currently holds.
#if FL_COLOR_PROFILE_RUNTIME
    // Brightness reaches the pipeline as C4's flux scalar and nowhere else.
    // `premixed` is the brightness on this path: binding a profile sets
    // correction and temperature to identity, so nothing else is folded into
    // it -- and reading it rather than `ColorAdjustment::brightness` keeps
    // this working when FASTLED_HD_COLOR_MIXING is off, where that field
    // does not exist.
    //
    // The shared pipeline is never written after it is built (#4440): this
    // managed iterator takes a reference, copies it, and sets flux on the copy, so a
    // concurrent reader -- the power estimate copies the same pipeline --
    // never sees a half-written flux, and a reconfiguration replaces
    // `mPipeline` without touching what this frame encodes through. Small
    // tiers encode synchronously and keep single ownership, mutated in place.
#if FL_COLOR_PIPELINE_SHARED
    const ColorPipelineStorage pipeline_ref = mPipeline;
    const StreamingPipelineQ16* pipeline = pipeline_ref.get();
#else
    StreamingPipelineQ16* pipeline = mPipeline.get();
#endif
#else
    StreamingPipelineQ16* pipeline = nullptr;
#endif
    // Dither advances on presentation, not on attempt (#4347, R8): this
    // channel's phase moves only when its driver accepts a frame (submitFrame()), so
    // a dropped submission -- no driver, a disabled one, a busy buffer --
    // does not consume a phase and the cycle's average stays unbiased. Both
    // the legacy offsets and the colour-managed temporal dither read it.
    if (pixels.ditherActive()) {
        pixels.reseed_binary_dithering(mDitherPhase);
    }
#ifdef FL_IS_AVR
    // AVR omits base settings notifications, so base setters are authoritative.
    const auto& whiteSettings = mLegacySettings;
#else
    const auto& whiteSettings = mSettings;
#endif
    ReorderingPixelIteratorAny iterator(pixels, mScreenMap.getXYMap(), mRgbOrder,
                                        whiteSettings.rgbw(), whiteSettings.rgbww(),
                                        mName, pipeline, mDitherPhase,
                                        pixels.mColorAdjustment.premixed.r);
    PixelIterator& pixelIterator = iterator.get();

    // Encode pixels with the writer selected once from the immutable chipset.
    auto& data = mChannelData->getData();
    data.clear();
    const auto* rgbww = whiteSettings.mWhiteCfg.ptr<Rgbww>();
    const auto* rgbw = whiteSettings.mWhiteCfg.ptr<Rgbw>();
    if (rgbww != nullptr && rgbww->active()) {
        mChannelData->setPixelFormat(ChannelPixelFormat::RGBWW);
    } else if (rgbw != nullptr && rgbw->active()) {
        mChannelData->setPixelFormat(ChannelPixelFormat::RGBW);
    } else {
        mChannelData->setPixelFormat(ChannelPixelFormat::RGB);
    }

    if (mPixelEncoder != nullptr) {
        const auto* clockless = mChipset.ptr<ClocklessChipset>();
        const bool usesWS2812 =
            clockless != nullptr && clockless->encoder == ClocklessEncoder::CLOCKLESS_ENCODER_WS2812;
        const auto pixelCount = usesWS2812 ? pixelIterator.size() : 0;
        const bool complete = mPixelEncoder(*this, pixelIterator, iterator.isManaged(), data);
        // A failed buffer growth can leave a prefix of the frame in data.
        if (!complete || (usesWS2812 &&
            data.size() != static_cast<u64>(pixelCount) * mChannelData->getBytesPerPixel())) {
            data.clear();
            return false;
        }
    }

    // Fire event after encoding completes
    {
        auto& events = ChannelEvents::instance();
        events.onChannelDataEncoded(*this, *mChannelData);
    }
    return true;
}

// Submit the encoded frame to `driver` (#4566: out of line from showPixels()).
void Channel::submitFrame(const fl::shared_ptr<IChannelDriver>& driver) FL_NO_EXCEPT {
    // #2517: detect the silent-drop scenario before enqueuing â€” if the
    // resolved driver is registered with ChannelManager but currently
    // disabled (typically by `FastLED.setExclusiveDriver<OtherBus>()`),
    // `ChannelManager::onEndFrame()` will skip its `show()` call and the
    // frame is silently dropped on the floor. Emit an actionable
    // FL_ERROR so users can diagnose the missing output.
    //
    // One-shot via `mDisabledDriverWarned` to avoid per-frame spam.
    // Reset the latch whenever the driver returns to ENABLED so a later
    // disable re-emits the diagnostic.
    fl::string driverName = driver->getName();
    auto& manager = ChannelManager::instance();
    auto status = manager.driverStatus(driverName);
    if (status == ChannelManager::DriverStatus::STATUS_DISABLED) {
#if FASTLED_LOG_RUNTIME_ENABLED
        if (!mDisabledDriverWarned) {
            emitDisabledDriverError(
                mName, driverName,
                manager.exclusiveDriverName());
            mDisabledDriverWarned = true;
        }
#endif
        // Skip the enqueue â€” the data wouldn't be sent anyway, and dropping
        // it here matches the existing behaviour (rather than leaving stale
        // bytes in the driver's pending queue across an enable/disable flip).
        // The drop happens in both debug and release; only the diagnostic
        // and the one-shot latch are gated. In release, the empty
        // emitDisabledDriverError + the exclusiveDriverName() call + the
        // 3-arg fl::string chain dead-strip (see #2950).
        return;
    } else if (status == ChannelManager::DriverStatus::STATUS_ENABLED) {
#if FASTLED_LOG_RUNTIME_ENABLED
        // Reset the one-shot guard so a future disable re-emits the diagnostic.
        mDisabledDriverWarned = false;
#endif
    }
    // NOT_REGISTERED: driver is not managed by ChannelManager (e.g. a custom
    // test driver, or one that was removed). Fall through to enqueue and let
    // the driver decide what to do â€” this is the historic behaviour.

    // Enqueue for transmission (will be sent when driver->show() is called)
    driver->enqueue(mChannelData);
    manager.onDriverEnqueued();  // The next frame start must poll (#5381).
    // Presented, per the driver contract: an accepted enqueue is the frame.
    ++mDitherPhase;
    auto& events = ChannelEvents::instance();
    // Reuse the name fetched for driverStatus() instead of a second getName().
    events.onChannelEnqueued(*this, driverName);
}

void Channel::init() FL_NO_EXCEPT {
    // TODO: Implement initialization
}

// Stub driver - provides no-op implementation for testing or unsupported platforms
namespace {
class StubChannelEngine : public IChannelDriver {
public:
    virtual ~StubChannelEngine() FL_NO_EXCEPT = default;

    virtual bool canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT override {
        (void)data;
        return true;  // Test driver accepts all channel types
    }

    virtual void enqueue(ChannelDataPtr /*channelData*/) FL_NO_EXCEPT override {
        // No-op: stub driver does nothing
        static bool warned = false;
        if (!warned) {
            FL_DBG("StubChannelEngine: No-op enqueue (use for testing or unsupported platforms)");
            warned = true;
        }
    }

    virtual void show() FL_NO_EXCEPT override {
        // No-op: no hardware to drive
    }

    virtual DriverState poll() FL_NO_EXCEPT override {
        return DriverState(DriverState::READY);  // Always "ready" (does nothing)
    }

    virtual fl::string getName() const FL_NO_EXCEPT override {
        return fl::string::from_literal("STUB");
    }

    virtual Capabilities getCapabilities() const FL_NO_EXCEPT override {
        return Capabilities(true, true);  // Stub accepts both clockless and SPI
    }
};

} // anonymous namespace

IChannelDriver* getStubChannelEngine() FL_NO_EXCEPT {
    static StubChannelEngine instance;
    return &instance;
}

// Re-exposed protected base class methods
void Channel::addToDrawList() FL_NO_EXCEPT {
    if (isInList()) {
        FL_WARN("Channel '" << mName << "': Skipping addToDrawList() - already in draw list");
        return;
    }
    CPixelLEDController<RGB>::addToList();
    // Fire event after adding to draw list (detectable even if user bypasses FastLED.add())
    auto& events = ChannelEvents::instance();
    events.onChannelAdded(*this);
}

void Channel::removeFromDrawList() FL_NO_EXCEPT {
    if (!isInList()) {
        FL_WARN("Channel '" << mName << "': Skipping removeFromDrawList() - not in draw list");
        return;
    }
    CPixelLEDController<RGB>::removeFromDrawList();
    // Fire event after removing from draw list (detectable even if user bypasses FastLED.remove())
    auto& events = ChannelEvents::instance();
    events.onChannelRemoved(*this);

    // Clear driver weak_ptr when removed from draw list
    mDriver.reset();
}

int Channel::size() const FL_NO_EXCEPT {
    return CPixelLEDController<RGB>::size();
}

void Channel::showLeds(u8 brightness) FL_NO_EXCEPT {
    CPixelLEDController<RGB>::showLeds(brightness);
}

u8 Channel::ditherPhase() const FL_NO_EXCEPT {
    return mDitherPhase;
}

bool Channel::isInDrawList() const FL_NO_EXCEPT {
    return CPixelLEDController<RGB>::isInList();
}

fl::span<CRGB> Channel::leds() FL_NO_EXCEPT {
    return fl::span<CRGB>(CPixelLEDController<RGB>::leds(), CPixelLEDController<RGB>::size());
}

fl::span<const CRGB> Channel::leds() const FL_NO_EXCEPT {
    return fl::span<const CRGB>(CPixelLEDController<RGB>::leds(), CPixelLEDController<RGB>::size());
}

CRGB Channel::getCorrection() FL_NO_EXCEPT {
    return CPixelLEDController<RGB>::getCorrection();
}

CRGB Channel::getTemperature() FL_NO_EXCEPT {
    return CPixelLEDController<RGB>::getTemperature();
}

u8 Channel::getDither() FL_NO_EXCEPT {
    return CPixelLEDController<RGB>::getDither();
}

#if FL_COLOR_PIPELINE_SHARED
fl::shared_ptr<StreamingPipelineQ16> Channel::colorPipeline() const FL_NO_EXCEPT {
    return mPipeline;
}
#endif

Rgbw Channel::getRgbw() const FL_NO_EXCEPT {
    return CPixelLEDController<RGB>::getRgbw();
}

Channel& Channel::setGamma(float gamma) FL_NO_EXCEPT {
    mSettings.mGamma = gamma;
    return *this;
}

fl::optional<float> Channel::getGamma() const FL_NO_EXCEPT {
    return mSettings.mGamma;
}

fl::string Channel::getEngineName() const FL_NO_EXCEPT {
    // Lock the weak_ptr to get a shared_ptr
    auto driver = mDriver.lock();
    if (driver) {
        return driver->getName();
    }
    return fl::string();  // Return empty string if no driver bound
}

Channel& Channel::setScreenMap(const fl::XYMap& map, float diameter) FL_NO_EXCEPT {
    fl::ScreenMap screenmap = map.toScreenMap();
    if (diameter <= 0.0f) {
        screenmap.setDiameter(.15f);  // Default diameter for small matrices
    } else {
        screenmap.setDiameter(diameter);
    }
    mScreenMap = screenmap;
    fl::EngineEvents::onCanvasUiSet(asController(), screenmap);
    return *this;
}

Channel& Channel::setScreenMap(const fl::ScreenMap& map) FL_NO_EXCEPT {
    mScreenMap = map;
    fl::EngineEvents::onCanvasUiSet(asController(), map);
    return *this;
}

Channel& Channel::setScreenMap(fl::u16 width, fl::u16 height, float diameter) FL_NO_EXCEPT {
    fl::XYMap xymap = fl::XYMap::constructRectangularGrid(width, height);
    return setScreenMap(xymap, diameter);
}

Channel& Channel::setScreenMap(const fl::XMap& map) FL_NO_EXCEPT {
    // Convert 1D XMap to 2D XYMap (width=length, height=1) and reuse existing logic
    fl::XYMap xymap = fl::XYMap::fromXMap(map);
    return setScreenMap(xymap, .15f);  // Use default diameter for 1D strips
}

const fl::ScreenMap& Channel::getScreenMap() const FL_NO_EXCEPT {
    return mScreenMap;
}

bool Channel::hasScreenMap() const FL_NO_EXCEPT {
    return mScreenMap.getLength() > 0;
}

} // namespace fl
