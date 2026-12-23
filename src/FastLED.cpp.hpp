#define FASTLED_INTERNAL
// IWYU pragma: begin_keep
#include <stdint.h>
// IWYU pragma: end_keep  // for u8, u32, u16
#if defined(NEED_CXX_BITS) && (defined(FL_IS_ESP32) || defined(FL_IS_ESP8266))
#error FastLED #4994: NEED_CXX_BITS on ESP32/ESP8266 breaks thread-safe local statics with LTO
#endif
#include "FastLED.h"  // ok include: this file implements CFastLED, declared in FastLED.h
#include "fl/system/engine_events.h"
#include "fl/stl/bit_cast.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/static_assert.h"
#include "fl/channels/all_drivers.h"
#include "fl/channels/channel.h"
#include "fl/channels/driver_bindings.h"
#include "fl/channels/channel_events.h"
#include "fl/channels/five_bit_semantics.h"
#include "fl/channels/manager.h"
#include "fl/channels/pipeline_binding.h"
#include "fl/channels/power_prepass.h"
#include "fl/system/trace.h"
#include "fl/channels/driver.h"  // for IChannelDriver
#include "fl/channels/detail/wait_spin_budget.h"  // for tiered-wait spin-budget setters (#2818)
#include "fl/channels/detail/driver_completion_wait.h"
#include "fl/system/delay.h"  // for delayMicroseconds
#include "fl/system/yield.h"  // for fl::yield
#include "fl/system/sketch_macros.h"
#if SKETCH_HAS_LARGE_MEMORY
#include "fl/task/executor.h"
#include "fl/net/network_detector.h"  // adaptive yield gate in the refresh throttle (#3762)
#endif
#include "fl/log/log.h"  // for FL_WARN
#include "fl/stl/assert.h"  // for FL_ASSERT
#include "fl/audio/audio_manager.h"  // for AudioManager
#include "fl/ui/audio.h"  // for UIAudio (CFastLED::add(UIAudio&))
#include "hsv2rgb.h"  // for CRGB
#include "fl/stl/int.h"  // for u32, u16
#include "fl/stl/type_traits.h"  // for conditional_t
#include "platforms/init.h"  // IWYU pragma: keep
#include "fl/channels/config.h"  // for ChannelConfig
#include "fl/stl/singleton.h"  // for fl::Singleton
#include "platforms/is_platform.h"
#include "fl/stl/noexcept.h"

/// @file FastLED.cpp
/// Central source file for FastLED, implements the CFastLED class/object

#ifndef MAX_CLED_CONTROLLERS
#ifdef FL_IS_AVR
// Uno/Nano-class (328P family) parts keep 8 slots to save RAM, as in 3.10.3;
// larger ATmegas allow 16. Define MAX_CLED_CONTROLLERS to override (#4788).
#if defined(FL_IS_AVR_ATMEGA) && !defined(FL_IS_AVR_ATMEGA_328P)
#define MAX_CLED_CONTROLLERS 16
#else
#define MAX_CLED_CONTROLLERS 8
#endif
#else
#define MAX_CLED_CONTROLLERS 64
#endif  // FL_IS_AVR
#endif  // MAX_CLED_CONTROLLERS

#if defined(FL_IS_SAM)
volatile fl::u32 fuckit;
#endif


#ifndef FASTLED_NO_ATEXIT
#define FASTLED_NO_ATEXIT 0
#endif

#if !FASTLED_NO_ATEXIT
extern "C" FL_LINK_WEAK int atexit(void (* /*func*/ )()) { return 0; }
#endif

#ifdef FASTLED_NEEDS_YIELD
extern "C" void yield(void) { }
#endif

// Implementation of cled_contoller_size() moved to src/fl/fastled_internal.cpp

fl::u8 get_brightness() FL_NO_EXCEPT;

#if !FL_PLATFORM_HAS_TINY_MEMORY
// FL_LINT_ALLOW_GLOBAL(shared dither phase is required once per logical frame)
fl::u8 fl::detail::gDitherFrame;
#endif

/// Pointer to the matrix object when using the Smart Matrix Library
/// @see https://github.com/pixelmatix/SmartMatrix
// FL_LINT_ALLOW_GLOBAL(extern ABI: smartmatrix_t3.h declares `extern SmartMatrix *pSmartMatrix`)
void *pSmartMatrix = nullptr;

FL_DISABLE_WARNING_PUSH
FL_DISABLE_WARNING_GLOBAL_CONSTRUCTORS

CFastLED FastLED;  // global constructor allowed in this case.

FL_DISABLE_WARNING_POP

CLEDController *CLEDController::mPHead = nullptr;
static fl::u32 lastshow = 0;

namespace fl {
/// Frame counter for ESP8266 clockless drivers (FASTLED_DEBUG_COUNT_FRAME_RETRIES).
/// Declared as fl::_frame_cnt in platforms/esp/8266/clockless*_esp8266.h.
// FL_LINT_ALLOW_GLOBAL(mutable counter written by the driver via extern)
u32 _frame_cnt=0;

/// Frame retry counter for ESP8266 clockless drivers (FASTLED_DEBUG_COUNT_FRAME_RETRIES).
// FL_LINT_ALLOW_GLOBAL(mutable counter written by the driver via extern)
u32 _retry_cnt=0;
}  // namespace fl

// uint32_t CRGB::Squant = ((uint32_t)((__TIME__[4]-'0') * 28))<<16 | ((__TIME__[6]-'0')*50)<<8 | ((__TIME__[7]-'0')*28);

CFastLED::CFastLED() FL_NO_EXCEPT {
	// clear out the array of led controllers
	// m_nControllers = 0;
	mScale = 255;
	mNFPS = 0;
	mPPowerFunc = nullptr;
	mNPowerData = 0xFFFFFFFF;
	mLastRequestedScale = 255;
	mLastShownScale = 255;
	mMaxRefreshHz = 0;
}

#if FL_COLOR_PIPELINE_SHARED
const fl::FramePowerDispatch*& fl::activeFramePowerDispatch() FL_NO_EXCEPT {
	static const FramePowerDispatch* dispatch = nullptr;
	return dispatch;
}
#endif

void CFastLED::init() FL_NO_EXCEPT {
	// Call platform-specific initialization once
	// Uses the trampoline pattern: platforms/init.h dispatches to platform-specific headers
	// FL_RUN_ONCE ensures this is only called once, even if init() is called multiple times
	FL_RUN_ONCE(fl::platforms::init());
}

int CFastLED::size() FL_NO_EXCEPT {
	return (*this)[0].size();
}

CRGB* CFastLED::leds() FL_NO_EXCEPT {
	return (*this)[0].leds();
}

CLEDController &CFastLED::addLeds(CLEDController *pLed,
								  CRGB *data,
								  int nLedsOrOffset, int nLedsIfOffset) FL_NO_EXCEPT {
	int nOffset = (nLedsIfOffset > 0) ? nLedsOrOffset : 0;
	int nLeds = (nLedsIfOffset > 0) ? nLedsIfOffset : nLedsOrOffset;

	pLed->init();
	pLed->setLeds(data + nOffset, nLeds);
	FastLED.setMaxRefreshRate(pLed->getMaxRefreshRate(),true);
	fl::EngineEvents::onStripAdded(pLed, nLedsOrOffset - nOffset);
	return *pLed;
}

fl::vector<fl::ChannelPtr>& CFastLED::channels() FL_NO_EXCEPT {
	return fl::Singleton<fl::vector<fl::ChannelPtr>>::instance();
}

#if FL_COLOR_PIPELINE_SHARED
fl::shared_ptr<fl::StreamingPipelineQ16> fl::channelColorPipeline(
    const fl::CLEDController& controller) FL_NO_EXCEPT {
    const fl::Channel* channel = controller.asChannel();
    return channel != nullptr ? channel->colorPipeline()
                              : fl::shared_ptr<fl::StreamingPipelineQ16>();
}
#endif

fl::PowerCodecPolicy fl::powerChannelCodecPolicy(
    const fl::CLEDController& controller) FL_NO_EXCEPT {
    PowerCodecPolicy policy;
    const fl::vector<fl::ChannelPtr>& registered = ::CFastLED::channels();
    for (fl::size i = 0; i < registered.size(); ++i) {
        const fl::Channel* channel = registered[i].get();
        if (channel != &controller) continue;
        policy.kind = PowerCodecKind::Byte;
        const fl::SpiChipsetConfig* spi =
            channel->getChipset().ptr<fl::SpiChipsetConfig>();
        if (spi == nullptr) return policy;
        switch (spi->timing.chipset) {
            case fl::SpiChipset::LPD6803:
                policy.kind = PowerCodecKind::Native5;
                break;
            case fl::SpiChipset::LPD8806:
                policy.kind = PowerCodecKind::Native7;
                break;
            case fl::SpiChipset::APA102HD:
            case fl::SpiChipset::DOTSTARHD:
            case fl::SpiChipset::SK9822HD:
            case fl::SpiChipset::HD107HD: {
                policy.kind = PowerCodecKind::FiveBit;
                const fl::EmitterProfile* profile = channel->emitterProfile();
                const fl::FiveBitSemantics semantics = fl::fiveBitSemanticsFor(
                    spi->timing.chipset, profile != nullptr
                        ? profile->five_bit_semantics
                        : fl::FiveBitSemantics::NotApplicable);
                policy.min_field = fl::hdMinimumField(
                    semantics, fl::detail::hdFieldFloor());
                break;
            }
            default:
                break;
        }
        return policy;
    }
    // A custom managed controller has no known wire encoding. Charging full
    // code for every lit emitter is conservative, never a silent guess.
    return policy;
}

void CFastLED::add(fl::ChannelPtr channel) FL_NO_EXCEPT {
	if (!channel) {
		return;
	}
	auto& chnls = channels();
	// Protect against double-add
	if (chnls.has(channel)) {
		return;
	}
	chnls.push_back(channel);
	// Add channel to the CLEDController linked list
	// fl::Channel uses DeferRegister mode, so explicit addToDrawList() call is required
	// Note: addToDrawList() now fires onChannelAdded event
	channel->addToDrawList();
}

void CFastLED::remove(fl::ChannelPtr channel) FL_NO_EXCEPT {
	if (!channel) {
		return;
	}
	// Note: removeFromDrawList() now fires onChannelRemoved event
	channel->removeFromDrawList();
	// Remove from internal storage (safe if not found - erase is a no-op)
	channels().erase(channel);
}

void CFastLED::clear(ClearFlags flags) FL_NO_EXCEPT {
	// Lambda to check if flag is set, clear it, and return true if it was set
	auto clearFlag = [&flags](ClearFlags flag) -> bool {
		if ((flags & flag) != ClearFlags::NONE) {
			flags = static_cast<ClearFlags>(static_cast<fl::u32>(flags) & ~static_cast<fl::u32>(flag));
			return true;
		}
		return false;
	};


	// Reset POWER_SETTINGS - reset power management to defaults
	if (clearFlag(ClearFlags::POWER_SETTINGS)) {
		FastLED.mPPowerFunc = nullptr;      // No power limiting function
		FastLED.mNPowerData = 0xFFFFFFFF;   // No power limit (max value)
		FastLED.mLastRequestedScale = 255;
		FastLED.mLastShownScale = 255;
	}

	// Reset BRIGHTNESS - reset global brightness to 255 (full brightness)
	if (clearFlag(ClearFlags::BRIGHTNESS)) {
		FastLED.mScale = 255;
	}

	// Reset REFRESH_RATE - reset refresh rate limiting to unlimited
	if (clearFlag(ClearFlags::REFRESH_RATE)) {
		FastLED.mMaxRefreshHz = 0;  // No minimum delay between frames
	}

	// Reset FPS_COUNTER - reset FPS tracking counter to 0
	if (clearFlag(ClearFlags::FPS_COUNTER)) {
		FastLED.mNFPS = 0;
	}

	// Reset CHANNELS - remove all channels from controller list
	if (clearFlag(ClearFlags::CHANNELS)) {
		// Wait for engines to complete, with 2s timeout to prevent infinite hang
		// if an engine is permanently stalled (e.g. PARLIO on ESP32-C6 hw bug)
		FastLED.wait(2000);

		// Remove all channels by iterating through a copy of the vector
		// (we make a copy because remove() modifies channels())
		fl::vector<fl::ChannelPtr> channelsCopy = channels();
		for (auto& channel : channelsCopy) {
			remove(channel);
		}

		// Reset bus manager state (clear enqueued and transmitting channels)
		fl::ChannelManager& manager = fl::channelManager();
		manager.reset();

		// Clear the internal storage (should already be empty, but ensure it)
		channels().clear();
	}

	// Reset CHANNEL_ENGINES - clear all registered channel drivers
	if (clearFlag(ClearFlags::CHANNEL_ENGINES)) {
		// Always wait for all channel bus transmissions to complete first
		FastLED.wait();
		fl::ChannelManager& manager = fl::channelManager();
		manager.clearAllDrivers();
	}

	// Ensure all flags were handled - catches typos or missing implementations
	FL_ASSERT(flags == ClearFlags::NONE, "Unhandled flags in FastLED.clear()");
}

namespace {
#ifdef FL_IS_AVR
// On AVR, CLEDController::beginShowLeds/endShowLeds are non-virtual.
// The only token they exchange is the u8 dither mode, encoded as a pointer.
struct ControllerShowState {
	fl::u8 dither;
	void operator=(void* token) FL_NO_EXCEPT {
		dither = static_cast<fl::u8>(fl::ptr_to_int(token));
	}
	operator void*() const FL_NO_EXCEPT {
		return fl::int_to_ptr<void>(dither);
	}
};
FL_STATIC_ASSERT(sizeof(ControllerShowState) == 1, "AVR show state must fit in one byte per controller");
#else
// Virtual overrides may return arbitrary pointers on other platforms.
using ControllerShowState = void*;
#endif
} // namespace

// FL_LINT_ALLOW_GLOBAL(intentional ATtiny85 code-size optimization — moving to Singleton<T> reverses the size win)
static ControllerShowState gControllersData[MAX_CLED_CONTROLLERS];

// Refresh-rate throttle shared by show() and showColor().
//
// This mirrors the tiered wait already shipped in
// IChannelDriver::waitForCondition (refs #2818 for the spin tier, #2815/#2817
// for the adaptive yield). show() was the last call site still taking an
// UNCONDITIONAL deep yield, which is the root cause of FastLED#2994.
//
// Why it matters: fl::task::run(<non-zero>, SYSTEM) routes to
// pumpCoroutines(), which on ESP32 floors at one FreeRTOS tick
// (coroutine_esp32.impl.hpp, the `if (ticks == 0) ticks = 1` branch added for
// the #2254 websocket-starvation fix). That is >=1 ms at
// CONFIG_FREERTOS_HZ=1000 and >=10 ms at the 100 Hz default. With
// setMaxRefreshRate(800) the throttle only needs 1250 us, so every frame
// overshot to a tick boundary -- ~500 shows per sequence x sub-ms jitter is
// the 63-300 ms drift reported in #2994, against a rock-steady 2495 ms on
// 3.10.3 (which used a plain busy-wait).
//
// Two tiers:
//   - No radio up: taskYIELD() only. Equal-priority tasks still run, and there
//     is no tick floor, so the wait stays microsecond-accurate.
//   - Radio up: keep the deep yield -- WiFi/lwIP/BT genuinely need the CPU --
//     but stop taking it once less than the spin budget remains, so the final
//     stretch is spun out instead of overshooting past our deadline.
static fl::u32 throttleToMaxRefreshRate(fl::u32 minMicros) FL_NO_EXCEPT {
	fl::u32 now = fl::micros();
	if (!minMicros) {
		return now;
	}
#if SKETCH_HAS_LARGE_MEMORY
	const fl::u32 spinBudget = fl::detail::getWaitSpinBudgetUs();
#endif
	while (true) {
		const fl::u32 elapsed = now - lastshow;
		if (elapsed >= minMicros) {
			return now;
		}
#if SKETCH_HAS_LARGE_MEMORY
		const fl::u32 remaining = minMicros - elapsed;
		// Deep yield only while a radio is up AND there is more than the spin
		// budget left to burn. Once inside the budget we spin, because a deep
		// yield costs a whole tick and would overshoot the deadline.
		if (remaining > spinBudget && fl::NetworkDetector::isAnyNetworkActive()) {
			fl::task::yield_system(250);
		} else {
			// taskYIELD()-equivalent: equal-priority tasks still get CPU, but
			// there is no FreeRTOS tick floor, so this stays sub-microsecond.
			fl::task::yield_system(0);
		}
#endif
		now = fl::micros();
	}
}

fl::u8 CFastLED::getLastShowBrightness() const FL_NO_EXCEPT {
	return mLastShownScale;
}

bool CFastLED::isPowerLimited() const FL_NO_EXCEPT {
	return mLastShownScale < mLastRequestedScale;
}

#if defined(FL_IS_ESP_32S3) && FASTLED_RMT5
// Keep the dispatch loop resident with RMT5 submission on S3 (#5356).
// This is task code and still requires the flash cache enabled.
IRAM_ATTR
#endif
FL_KEEP_ALIVE void CFastLED::show(fl::u8 scale) FL_NO_EXCEPT {
	FL_SCOPED_TRACE;
	onBeginFrame();
	lastshow = throttleToMaxRefreshRate(mMaxRefreshHz ? 1000000UL / mMaxRefreshHz : 0);

	mLastRequestedScale = scale;
	// If we have a function for computing power, use it!
	if(mPPowerFunc) {
		scale = (*mPPowerFunc)(scale, mNPowerData);
	}
	mLastShownScale = scale;


	// A byte index saves bookkeeping on 16-bit-int targets; retain wider limits.
	using ControllerIndex = fl::conditional_t<
		(sizeof(int) == 2 && MAX_CLED_CONTROLLERS <= 255), fl::u8, int>;
	ControllerIndex length = 0;
	CLEDController *pCur = CLEDController::head();

	while(pCur && length < MAX_CLED_CONTROLLERS) {
		if (pCur->getEnabled()) {
			gControllersData[length] = pCur->beginShowLeds(pCur->size());
		} else {
			gControllersData[length] = nullptr;
		}
		length++;
		if (mNFPS < FL_DITHER_ENABLE_MIN_REFRESH_HZ) { pCur->setDither(0); }
		pCur = pCur->next();
	}

	pCur = CLEDController::head();
	for (length = 0; length < MAX_CLED_CONTROLLERS && pCur; length++) {
		if (pCur->getEnabled()) {
			pCur->showLedsInternal(scale);
		}
		pCur = pCur->next();

	}

	length = 0;  // Reset length to 0 and iterate again.
	pCur = CLEDController::head();
	while(pCur && length < MAX_CLED_CONTROLLERS) {
		if (pCur->getEnabled()) {
			pCur->endShowLeds(gControllersData[length]);
		}
		length++;
		pCur = pCur->next();
	}
	countFPS();
	onEndFrame();
	onEndShowLeds();
}

void CFastLED::onEndFrame() FL_NO_EXCEPT {
	fl::EngineEvents::onEndFrame();
}

int CFastLED::count() FL_NO_EXCEPT {
    int x = 0;
	CLEDController *pCur = CLEDController::head();
	while( pCur) {
        ++x;
		pCur = pCur->next();
	}
    return x;
}

CLEDController & CFastLED::operator[](int x) FL_NO_EXCEPT {
	CLEDController *pCur = CLEDController::head();
	while(x-- && pCur) {
		pCur = pCur->next();
	}
	if(pCur == nullptr) {
		return *(CLEDController::head());
	} else {
		return *pCur;
	}
}

void CFastLED::showColor(const CRGB & color, fl::u8 scale) FL_NO_EXCEPT {
	onBeginFrame();
	lastshow = throttleToMaxRefreshRate(mMaxRefreshHz ? 1000000UL / mMaxRefreshHz : 0);

	mLastRequestedScale = scale;
	// If we have a function for computing power, use it!
	if(mPPowerFunc) {
		// showColor() encodes a constant, not controller source pixels; the
		// source-frame managed prepass cannot model it. The buffers are not
		// what is shown either, so charge the constant (#1039).
		scale = calculate_max_brightness_for_color_power_mW(color, scale, mNPowerData);
	}
	mLastShownScale = scale;

	int length = 0;
	CLEDController *pCur = CLEDController::head();
	while(pCur && length < MAX_CLED_CONTROLLERS) {
		if (pCur->getEnabled()) {
			gControllersData[length] = pCur->beginShowLeds(pCur->size());
		} else {
			gControllersData[length] = nullptr;
		}
		length++;
		pCur = pCur->next();
	}

	pCur = CLEDController::head();
	while(pCur && length < MAX_CLED_CONTROLLERS) {
		if (mNFPS < FL_DITHER_ENABLE_MIN_REFRESH_HZ) { pCur->setDither(0); }
		if (pCur->getEnabled()) {
			pCur->showColorInternal(color, scale);
		}
		pCur = pCur->next();
	}

	pCur = CLEDController::head();
	length = 0;  // Reset length to 0 and iterate again.
	while(pCur && length < MAX_CLED_CONTROLLERS) {
		if (pCur->getEnabled()) {
			pCur->endShowLeds(gControllersData[length]);
		}
		length++;
		pCur = pCur->next();
	}
	countFPS();
	onEndFrame();
	onEndShowLeds();
}

void CFastLED::clear(bool writeData) FL_NO_EXCEPT {
	if(writeData) {
		showColor(CRGB(0,0,0), 0);
	}
    clearData();
}

void CFastLED::clearData() FL_NO_EXCEPT {
	CLEDController *pCur = CLEDController::head();
	while(pCur) {
		pCur->clearLedDataInternal();
		pCur = pCur->next();
	}
}

void CFastLED::delay(unsigned long ms) FL_NO_EXCEPT {
	unsigned long start = fl::millis();
        do {
#ifndef FASTLED_ACCURATE_CLOCK
		// make sure to allow at least one ms to pass to ensure the clock moves
		// forward
		fl::delay(1);
#endif
		show();
		fl::yield();
	}
	while((fl::millis()-start) < ms);
}

void CFastLED::setTemperature(const CRGB & temp) FL_NO_EXCEPT {
	CLEDController *pCur = CLEDController::head();
	while(pCur) {
		pCur->setTemperature(temp);
		pCur = pCur->next();
	}
}

void CFastLED::setCorrection(const CRGB & correction) FL_NO_EXCEPT {
	CLEDController *pCur = CLEDController::head();
	while(pCur) {
		pCur->setCorrection(correction);
		pCur = pCur->next();
	}
}

void CFastLED::setDither(fl::u8 ditherMode) FL_NO_EXCEPT {
	CLEDController *pCur = CLEDController::head();
	while(pCur) {
		pCur->setDither(ditherMode);
		pCur = pCur->next();
	}
}

void CFastLED::setHdFieldFloor(fl::u8 min_field) FL_NO_EXCEPT {
	fl::detail::hdFieldFloor() =
		min_field < 1 ? 1 : (min_field > 31 ? 31 : min_field);
}

fl::u8 CFastLED::getHdFieldFloor() const FL_NO_EXCEPT {
	return fl::detail::hdFieldFloor();
}

fl::u32 CFastLED::getEstimatedPowerInMilliWatts(bool apply_limiter) const FL_NO_EXCEPT {
#if FL_COLOR_PIPELINE_SHARED
	if (apply_limiter && mPPowerFunc && fl::activeFramePowerDispatch()) {
		bool managed = false;
		for (CLEDController* p = CLEDController::head(); p; p = p->next()) {
			if (p->getEnabled() && fl::channelColorPipeline(*p)) {
				managed = true;
				break;
			}
		}
		if (managed) {
			const fl::FramePowerPlan plan =
				fl::activeFramePowerDispatch()->calculate(mScale, mNPowerData);
			if (plan.modeled_mW == 0xFFFFFFFFu) return plan.modeled_mW;
			const fl::u32 mcu_mW = plan.mcu_mW;
			return plan.modeled_mW > mcu_mW ? plan.modeled_mW - mcu_mW : 0;
		}
	}
#endif
	fl::u32 fixed_power_mW = 0;
	fl::u32 controllable_power_mW = 0;
	fl::u32 dither_reserve_power_mW = 0;

	// Sum unscaled power from all LED controllers using visitor pattern.
	// The dark-current baseline is kept apart from the part brightness scales,
	// because it is drawn at every brightness including zero (#4156 R4).
	const fl::u32 dark_mW_per_led = get_power_model().dark_mW;
	CLEDController::visitControllers([&](const CLEDController* controller, fl::span<const CRGB> leds) {
		if (!leds.empty()) {
			// The controller's own estimate: its RGBW setting, so an RGBW strip
			// is charged for the diode it actually lights, and for a bound
			// colour profile the solved drives rather than the source (#4344).
			const fl::u32 unscaled_mW = controller_unscaled_power_mW(*controller);
			const fl::u32 dark_mW = dark_mW_per_led * static_cast<fl::u32>(leds.size());
			fixed_power_mW += dark_mW;
			controllable_power_mW += unscaled_mW > dark_mW ? unscaled_mW - dark_mW : 0;
			// What dithering can add on top, at any non-zero brightness (#4342).
			// Not on TINY, where the bound costs more flash than the tier has
			// to spare (#4478); controller_dither_reserve_mW is 0 there.
#if !FL_PLATFORM_HAS_TINY_MEMORY
			dither_reserve_power_mW += controller_dither_reserve_mW(*controller);
#endif
		}
	});

	// Determine effective brightness
	fl::u8 effective_brightness = mScale;

	if (apply_limiter && mPPowerFunc) {
		// Power limiting is enabled and user wants limited power - calculate brightness after limiting
		// This calls calculate_max_brightness_for_power_mW(mScale, mNPowerData)
		effective_brightness = (*mPPowerFunc)(mScale, mNPowerData);
	}

	// Scale only the emitter share by the configured power-brightness response
	// and add the baseline back, so the estimate matches what the limiter now
	// budgets against.
	// Note: MCU power consumption is NOT included - caller should add platform-specific MCU power if needed
	// The dither reserve only at a non-zero brightness: nothing dithers at 0,
	// the same as the limiter, whose answer of 0 needs no reserve either.
	if (effective_brightness != 0) {
		fixed_power_mW += dither_reserve_power_mW;
	}
	return fixed_power_mW +
	       scale_power_for_brightness(controllable_power_mW, effective_brightness);
}

//
// template<int m, int n> void transpose8(unsigned char A[8], unsigned char B[8]) {
// 	uint32_t x, y, t;
//
// 	// Load the array and pack it into x and y.
//   	y = *(unsigned int*)(A);
// 	x = *(unsigned int*)(A+4);
//
// 	// x = (A[0]<<24)   | (A[m]<<16)   | (A[2*m]<<8) | A[3*m];
// 	// y = (A[4*m]<<24) | (A[5*m]<<16) | (A[6*m]<<8) | A[7*m];
//
        // // pre-transform x
        // t = (x ^ (x >> 7)) & 0x00AA00AA;  x = x ^ t ^ (t << 7);
        // t = (x ^ (x >>14)) & 0x0000CCCC;  x = x ^ t ^ (t <<14);
				//
        // // pre-transform y
        // t = (y ^ (y >> 7)) & 0x00AA00AA;  y = y ^ t ^ (t << 7);
        // t = (y ^ (y >>14)) & 0x0000CCCC;  y = y ^ t ^ (t <<14);
				//
        // // final transform
        // t = (x & 0xF0F0F0F0) | ((y >> 4) & 0x0F0F0F0F);
        // y = ((x << 4) & 0xF0F0F0F0) | (y & 0x0F0F0F0F);
        // x = t;
//
// 	B[7*n] = y; y >>= 8;
// 	B[6*n] = y; y >>= 8;
// 	B[5*n] = y; y >>= 8;
// 	B[4*n] = y;
//
//   B[3*n] = x; x >>= 8;
// 	B[2*n] = x; x >>= 8;
// 	B[n] = x; x >>= 8;
// 	B[0] = x;
// 	// B[0]=x>>24;    B[n]=x>>16;    B[2*n]=x>>8;  B[3*n]=x>>0;
// 	// B[4*n]=y>>24;  B[5*n]=y>>16;  B[6*n]=y>>8;  B[7*n]=y>>0;
// }
//
// void transposeLines(Lines & out, Lines & in) {
// 	transpose8<1,2>(in.bytes, out.bytes);
// 	transpose8<1,2>(in.bytes + 8, out.bytes + 1);
// }


/// Unused value
/// @todo Remove?
extern int noise_min;

/// Unused value
/// @todo Remove?
extern int noise_max;

void CFastLED::countFPS(int nFrames) FL_NO_EXCEPT {
	static int br = 0;
#if SKETCH_HAS_LARGE_MEMORY
	typedef fl::u32 frame_ms_t;
#else
	// Wrapping 16-bit millis saves 2 B RAM; nFrames frames must take < 65 s (#4788).
	typedef fl::u16 frame_ms_t;
#endif
	static frame_ms_t lastframe = 0; // fl::millis();

	if(br++ >= nFrames) {
		const frame_ms_t sample = static_cast<frame_ms_t>(fl::millis());
		frame_ms_t now = static_cast<frame_ms_t>(sample - lastframe);
		if(now == 0) {
			now = 1; // prevent division by zero below
		}
		mNFPS = static_cast<fl::u16>((static_cast<fl::u32>(br) * 1000) / now);
		br = 0;
		lastframe = sample;
	}
}

void CFastLED::setMaxRefreshRate(fl::u16 refresh, bool constrain) FL_NO_EXCEPT {
	if(constrain) {
		// When constraining we may only slow things down: keep the lower cap.
		if(refresh > 0 && (mMaxRefreshHz == 0 || refresh < mMaxRefreshHz)) {
			mMaxRefreshHz = refresh;
		}
	} else {
		mMaxRefreshHz = refresh;  // 0 = unlimited
	}
}


fl::u8 get_brightness() FL_NO_EXCEPT {
	return FastLED.getBrightness();
}

// ============================================================================
// Deprecated Power Management Wrapper Functions
// ============================================================================
// These functions wrap the CFastLED singleton methods for backward compatibility.
// They were originally in power_mgt.cpp but have been moved here to avoid
// circular dependencies (power_mgt.cpp should not include FastLED.h).

void set_max_power_in_volts_and_milliamps(fl::u8 volts, fl::u32 milliamps)
FL_NO_EXCEPT {
	FastLED.setMaxPowerInVoltsAndMilliamps(volts, milliamps);
}

void set_max_power_in_milliwatts(fl::u32 powerInmW)
FL_NO_EXCEPT {
	FastLED.setMaxPowerInMilliWatts(powerInmW);
}

void show_at_max_brightness_for_power()
FL_NO_EXCEPT {
	// power management usage is now in FastLED.show, no need for this function
	FastLED.show();
}

void delay_at_max_brightness_for_power(fl::u16 ms)
FL_NO_EXCEPT {
	FastLED.delay(ms);
}

// ============================================================================
// Channel Bus Manager Controls
// ============================================================================

void CFastLED::enableAllDrivers() FL_NO_EXCEPT {
	fl::enableAllDrivers();
}

void CFastLED::setDriverEnabled(const char* name, bool enabled) FL_NO_EXCEPT {
	fl::ChannelManager& manager = fl::channelManager();
	manager.setDriverEnabled(name, enabled);
}

bool CFastLED::setExclusiveDriver(fl::Bus bus, fl::u8 which) FL_NO_EXCEPT {
	fl::ChannelManager& manager = fl::channelManager();
	return manager.setExclusiveDriver(bus, which);
}

bool CFastLED::isDriverEnabled(const char* name) const FL_NO_EXCEPT {
	fl::ChannelManager& manager = fl::channelManager();
	return manager.isDriverEnabled(name);
}

fl::size CFastLED::getDriverCount() const FL_NO_EXCEPT {
	fl::ChannelManager& manager = fl::channelManager();
	return manager.getDriverCount();
}

fl::span<const fl::DriverInfo> CFastLED::getDriverInfos() const FL_NO_EXCEPT {
	fl::ChannelManager& manager = fl::channelManager();
	return manager.getDriverInfos();
}

// ============================================================================
// Wait for channel bus transmissions
// ============================================================================

void CFastLED::wait() FL_NO_EXCEPT {
	// A zero timeout means wait indefinitely. The void API cannot report a
	// timeout, so returning early would violate its completion contract.
	// Dispatch only to consumers already in use; do not construct a manager
	// in legacy-only sketches just to wait for their direct driver.
	fl::detail::waitForDriverCompletion(0);
}

bool CFastLED::wait(fl::u32 timeout_ms) FL_NO_EXCEPT {
	return fl::detail::waitForDriverCompletion(timeout_ms);
}

// Tiered-wait spin-budget shims (#2818). Storage in
// src/fl/channels/detail/wait_spin_budget.cpp.hpp.
void CFastLED::_setWaitSpinBudgetUs(fl::u32 budget_us) FL_NO_EXCEPT {
	fl::detail::setWaitSpinBudgetUs(budget_us);
}

fl::u32 CFastLED::_getWaitSpinBudgetUs() FL_NO_EXCEPT {
	return fl::detail::getWaitSpinBudgetUs();
}

// ============================================================================
// Runtime Channel API Implementation
// ============================================================================

fl::ChannelPtr CFastLED::addWithFactory(const fl::ChannelConfig& config,
                                          fl::ChannelFactory factory) FL_NO_EXCEPT {
    auto channel = factory(config);
    if (channel != nullptr) add(channel);
    return channel;
}

fl::ChannelPtr CFastLED::add(const fl::ChannelConfig& config) FL_NO_EXCEPT {
    // Runtime-selection mode links no driver by itself. Drivers come from
    // FastLED.enable<fl::Bus::X>() bindings (constructed here, on first use),
    // from FastLED.enableAllDrivers() (the catch-all), or from anything else
    // that registered one. A channel no driver can serve gets a warning, not
    // every driver on the platform.
    const fl::Bus bus = config.options.mBus;
    const fl::u8 which = config.options.mBusWhich;
    fl::DriverBindings::instance().bind(bus, which);

    fl::ChannelManager& manager = fl::ChannelManager::registry();
    const bool spi = config.getChipset().is<fl::SpiChipsetConfig>();
    bool served = false;
    if (bus != fl::Bus::AUTO) {
        served = manager.findDriverByName(fl::string::from_literal(
                     fl::busDriverName(bus, which, spi))) != nullptr;
    } else {
        // AUTO needs a registered driver for this chipset family, not just
        // any driver: an SPI-only binding cannot serve a clockless channel.
        for (const fl::DriverInfo& info : manager.getDriverInfos()) {
            auto driver = manager.findDriverByName(info.name);
            if (driver && (spi ? driver->getCapabilities().supportsSpi
                               : driver->getCapabilities().supportsClockless)) {
                served = true;
                break;
            }
        }
    }
#if FL_CHANNEL_DEFAULT_DRIVERS
    if (!served && bus == fl::Bus::AUTO && fl::DriverBindings::instance().empty()) {
        // Legacy (3.10.9) compatibility: the sketch never opted into any
        // driver, so bind the platform default driver for this chipset
        // family, as 3.10.9's add(cfg) did. Only the default clockless and
        // default SPI drivers are referenced here (not every driver), so
        // explicit enable<Bus>() sketches keep most of the link-time saving.
        // Platforms without a DefaultBus specialization bind nothing here.
        const bool bound = spi
            ? fl::detail::bindDefaultDriver<fl::SpiChipsetConfig>()
            : fl::detail::bindDefaultDriver<fl::ClocklessChipset>();
        if (bound) {
            for (const fl::DriverInfo& info : manager.getDriverInfos()) {
                auto driver = manager.findDriverByName(info.name);
                if (driver && (spi ? driver->getCapabilities().supportsSpi
                                   : driver->getCapabilities().supportsClockless)) {
                    served = true;
                    break;
                }
            }
        }
    }
#endif
    if (!served) {
        FL_WARN_EVERY(1000, "FastLED.add(cfg): no channel driver is enabled for bus '"
                      << fl::busName(bus) << "'. Call FastLED.enable<fl::Bus::"
                      << fl::busName(bus) << ">() before add() to link only that "
                      "driver, or FastLED.enableAllDrivers() to link every driver.");
    }
    auto channel = fl::Channel::create(config);
    add(channel);
    return channel;
}

fl::vector<fl::ChannelPtr> CFastLED::add(fl::span<const fl::ChannelConfig> configs) FL_NO_EXCEPT {
    fl::vector<fl::ChannelPtr> channels;
    channels.reserve(configs.size());

    for (const auto& config : configs) {
        channels.push_back(add(config));
    }

    return channels;
}

fl::vector<fl::ChannelPtr> CFastLED::add(fl::initializer_list<fl::ChannelConfig> configs) FL_NO_EXCEPT {
    fl::vector<fl::ChannelPtr> channels;
    channels.reserve(configs.size());

    for (const auto& config : configs) {
        channels.push_back(add(config));
    }

    return channels;
}

fl::vector<fl::ChannelPtr> CFastLED::add(const fl::MultiChannelConfig& multiConfig) FL_NO_EXCEPT {
    fl::vector<fl::ChannelPtr> channels;
    channels.reserve(multiConfig.mChannels.size());

    for (const auto& configPtr : multiConfig.mChannels) {
        if (configPtr) {
            channels.push_back(add(*configPtr));
        }
    }

    return channels;
}

fl::RxChannelPtr CFastLED::addRx(const fl::RxChannelConfig& config) FL_NO_EXCEPT {
    return fl::RxChannel::create(config);
}

// ============================================================================

#ifdef NEED_CXX_BITS
#if defined(FL_IS_ESP32) || defined(FL_IS_ESP8266)
#error FastLED #4994: NEED_CXX_BITS on ESP32/ESP8266 breaks thread-safe local statics with LTO
#endif
namespace __cxxabiv1
{
	#if !defined(FL_IS_ESP8266) && !defined(FL_IS_ESP32) && !defined(ARDUINO)
	extern "C" void __cxa_pure_virtual (void) {}
	#endif

	/* guard variables */

	/* The ABI requires a 64-bit type.  */
	__extension__ typedef int __guard __attribute__((mode(__DI__)));

	extern "C" int __cxa_guard_acquire (__guard *) FL_LINK_WEAK;
	extern "C" void __cxa_guard_release (__guard *) FL_LINK_WEAK;
	extern "C" void __cxa_guard_abort (__guard *) FL_LINK_WEAK;

	extern "C" int __cxa_guard_acquire (__guard *g)
	{
		return !*(char *)(g);
	}

	extern "C" void __cxa_guard_release (__guard *g)
	{
		*(char *)g = 1;
	}

	extern "C" void __cxa_guard_abort (__guard *)
	{

	}
}
#endif


void CFastLED::onBeginFrame() FL_NO_EXCEPT {
	fl::EngineEvents::onBeginFrame();
}


void CFastLED::onEndShowLeds() FL_NO_EXCEPT {
	#if FASTLED_HAS_ENGINE_EVENTS
	fl::EngineEvents::onEndShowLeds();
	#endif
}

fl::ChannelEvents& CFastLED::channelEvents() FL_NO_EXCEPT {
	return fl::ChannelEvents::instance();
}

fl::Watchdog& CFastLED::watchdog() FL_NO_EXCEPT {
	return fl::Watchdog::instance();
}

// ============================================================================
// CFastLED audio method implementations - thin trampolines to AudioManager
// ============================================================================

FL_MAYBE_UNUSED
fl::shared_ptr<fl::audio::Processor> CFastLED::add(const fl::audio::Config& config) FL_NO_EXCEPT {
	return fl::audio::AudioManager::instance().add(config);
}

FL_MAYBE_UNUSED
fl::shared_ptr<fl::audio::Processor> CFastLED::add(fl::shared_ptr<fl::audio::IInput> input) FL_NO_EXCEPT {
	return fl::audio::AudioManager::instance().add(fl::move(input));
}

FL_MAYBE_UNUSED
fl::shared_ptr<fl::audio::Processor> CFastLED::add(fl::UIAudio& uiAudio) FL_NO_EXCEPT {
	return fl::audio::AudioManager::instance().add(uiAudio);
}

FL_MAYBE_UNUSED
void CFastLED::remove(fl::shared_ptr<fl::audio::Processor> processor) FL_NO_EXCEPT {
	fl::audio::AudioManager::instance().remove(fl::move(processor));
}
