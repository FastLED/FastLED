// FL_AGENT_ALLOW_NEW_EXAMPLE
// @filter: (memory is large)

/// @file    FlowRing.ino
/// @brief   Ten slow, flowing colour-wave moods for a 25 ft LED ring, with
///          sound reactivity that swells instead of flashes.
/// @example FlowRing.ino
///
/// A 25 ft strip closed into a ring about 2.4 m across (set RING_FEET and
/// PIXELS_PER_METER below for your rope; 457 pixels at the 60/m default).
/// Pick a mood from the dropdown, or choose "Showcase" to drift through all
/// ten with long crossfades.
///
///   Mic / .wav / simulated song -> fl::audio::Processor
///       -> Swell     : slow-attack envelopes (level, bands, beat bloom,
///                      time drive, warmth) -- see swell.h
///       -> Concept   : one of ten renderers, each on its own clock that
///                      runs faster as the music builds
///       -> crossfade -> ring
///
/// Engines on show: layered sine waves, ring-seamless 3D noise, Animartrix
/// (sampled onto the ring through Fx2dTo1d), the stable-fluids solver, the
/// 2D wave simulation, and plain palette maths.
///
/// Elegance rule: audio never moves anything directly. It brightens,
/// stirs, tints and speeds up time, through envelopes with ~0.45 s attack
/// and ~2.2 s release. Beats become soft "blooms", ink drops and ripples.
///
/// Web compiler:
/// 1. `pip install fastled`
/// 2. `fastled examples/FlowRing`
/// 3. Click the Audio Input control to use your microphone or drop in a
///    .wav. With no audio the sketch plays a built-in simulated song so the
///    sound response is always visible ("Sound Source" -> Auto).

#define FASTLED_ESP32_USE_CLOCKLESS_SPI

// FastLED.h must be included first to trigger precompiled headers for
// FastLED's build system.
#include "FastLED.h"

#if defined(FL_IS_TEENSY)
#include <Audio.h>
#endif

#include "fl/audio/audio_processor.h"
#include "fl/math/math.h"
#include "fl/stl/stdio.h"
#include "fl/ui/ui.h"

#include "concepts.h"
#include "hd.h"
#include "swell.h"

FASTLED_TITLE("FlowRing");

// Ring size. Set these to match your rope; NUM_LEDS follows.
//
// PIXELS_PER_METER is *addressable pixels*, not LEDs. Typical neon rope:
//   5V WS2812B neon, 60 LEDs/m, 1 LED per pixel -> 60 px/m
//                    25 ft = 457 px, 30 ft = 548 px
//   12V WS2811 neon, 60 LEDs/m, 3 LEDs per IC   -> 20 px/m
//                    25 ft = 152 px, 30 ft = 182 px
//   Consumer RGBIC rope (Govee style)           -> ~14 px/m
// Every concept is resolution independent, so any count works.
#ifndef RING_FEET
#define RING_FEET 25
#endif
#ifndef PIXELS_PER_METER
#define PIXELS_PER_METER 60
#endif
#ifndef NUM_LEDS
#define NUM_LEDS static_cast<int>(RING_FEET * 0.3048f * PIXELS_PER_METER)
#endif

#ifndef PIN_DATA
#define PIN_DATA FL_PIN_CLOCKLESS_1
#endif

// Physical layout for the preview, in centimetres.
#define RING_CIRCUMFERENCE_CM (RING_FEET * 30.48f)
#define LED_DIAMETER_CM (100.0f / PIXELS_PER_METER * 0.75f)

// Wire buffer: 8-bit, written once per frame by quantizeFrame().
CRGB leds[NUM_LEDS];
// Render buffers: 8.8 fixed point. Everything upstream of the strip stays
// here so dim, slow gradients keep 256x finer steps (see hd.h).
flowring::CRGB16 gFrame[NUM_LEDS];
flowring::CRGB16 gFadeFrom[NUM_LEDS];
flowring::CRGB16 gFadeTo[NUM_LEDS];

fl::ScreenMap makeDisplayMap() {
    const float radius = RING_CIRCUMFERENCE_CM / 6.28318530718f;
    return fl::ScreenMap(NUM_LEDS, LED_DIAMETER_CM, [=](int i, fl::vec2f &pt) {
        const float a = 6.28318530718f * i / NUM_LEDS;
        pt.x = radius + fl::cos(a) * radius;
        pt.y = radius + fl::sin(a) * radius;
    });
}

// ---------------------------------------------------------------- UI

fl::UIDescription description(
    "Ten slow colour-wave moods for a 25 ft LED ring. Sound swells the ring "
    "instead of flashing it: slow attack, long release, beats become blooms. "
    "Click Audio Input for your mic, or let the built-in song play.");

fl::UIDropdown mood("Mood", {"1 Tidepool (serene)",
                             "2 Aurora Veil (wonder)",
                             "3 Molten Glass (sensual)",
                             "4 Polar Drift (contemplative)",
                             "5 Moonlit Water (melancholy)",
                             "6 Ink in Water (mysterious)",
                             "7 Nebula Current (dreamy)",
                             "8 Heartbeat Ripples (romantic)",
                             "9 Twin Currents (balance)",
                             "10 Spectral Halo (joy)",
                             "Showcase (auto-cycle all ten)"});
fl::UISlider showcaseSeconds("Showcase Seconds Per Mood", 40, 10, 180, 5);
fl::UISlider crossfadeSeconds("Crossfade Seconds", 3.5f, 0.5f, 10.0f, 0.5f);
fl::UISlider flowSpeed("Flow Speed", 1.0f, 0.1f, 3.0f, 0.05f);
fl::UISlider brightness("Brightness", 160, 0, 255, 1);
fl::UICheckbox dither("Dither 8.8 -> 8-bit", true);
fl::UIGroup lookGroup("Look", mood, showcaseSeconds, crossfadeSeconds,
                      flowSpeed, brightness, dither);

fl::UIAudio audio("Audio Input");
fl::UIDropdown soundSource("Sound Source",
                           {"Auto (live audio, else simulated song)",
                            "Live (mic / file)", "Simulated song", "Off"});
fl::UISlider reactivity("Reactivity", 0.8f, 0.0f, 1.0f, 0.05f);
fl::UISlider attackMs("Swell Attack (ms)", 450, 50, 2000, 25);
fl::UISlider releaseMs("Swell Release (ms)", 2200, 300, 6000, 50);
fl::UICheckbox printSound("Debug: Print Sound", false);
fl::UIGroup soundGroup("Sound", soundSource, reactivity, attackMs, releaseMs,
                       printSound);

// ---------------------------------------------------------------- state

fl::shared_ptr<fl::audio::Processor> gProcessor;
fl::shared_ptr<flowring::Swell> gSwell;
bool gAutoPump = false;

int gCurrent = 0;       // concept on screen
int gPrevious = -1;     // concept fading out, -1 when not fading
fl::u32 gFadeStartMs = 0;
fl::u32 gShowcaseStartMs = 0;
fl::u32 gLastMs = 0;

static const int kShowcaseIndex = 10;

void setup() {
    Serial.begin(115200);
    // Brightness and colour correction are applied in 8.8 inside
    // quantizeFrame() (TypicalLEDStrip below). Letting FastLED scale the
    // 8-bit output again would re-quantize it to fewer levels, and its own
    // temporal dither would beat against ours, so both are neutral here.
    FastLED.addLeds<WS2812, PIN_DATA>(leds, NUM_LEDS)
        .setCorrection(UncorrectedColor)
        .setScreenMap(makeDisplayMap());
    FastLED.setBrightness(255);
    FastLED.setDither(DISABLE_DITHER);

    flowring::buildConcepts(NUM_LEDS);

    // Prefer FastLED's auto-pumped audio; fall back to pumping by hand.
    auto input = audio.audioInput();
    if (input) {
        gProcessor = FastLED.add(input);
        gAutoPump = static_cast<bool>(gProcessor);
    }
    if (!gProcessor) {
        gProcessor = fl::make_shared<fl::audio::Processor>();
        gAutoPump = false;
    }
    gSwell = fl::make_shared<flowring::Swell>(gProcessor);
    gSwell->begin();

    fl::printf("FlowRing: %d LEDs, %d moods, audio %s\n", NUM_LEDS,
               flowring::conceptCount(), gAutoPump ? "auto-pump" : "manual");
}

static void selectConcept(int next, fl::u32 now) {
    if (next == gCurrent)
        return;
    gPrevious = gCurrent;
    gCurrent = next;
    gFadeStartMs = now;
    fl::printf("FlowRing: -> %s\n", flowring::conceptAt(gCurrent)->name());
}

static void chooseConcept(fl::u32 now) {
    const int pick = mood.as_int();
    if (pick != kShowcaseIndex) {
        gShowcaseStartMs = now;
        selectConcept(pick, now);
        return;
    }
    const fl::u32 period =
        static_cast<fl::u32>(showcaseSeconds.value() * 1000.0f);
    if (now - gShowcaseStartMs >= period) {
        gShowcaseStartMs = now;
        selectConcept((gCurrent + 1) % flowring::conceptCount(), now);
    }
}

static void printSwell(const flowring::SwellState &s) {
    fl::printf("sound %s lvl=%.2f b/m/t=%.2f/%.2f/%.2f bloom=%.2f drive=%.2f "
               "warm=%.2f\n",
               s.live ? "live" : "sim ", s.level, s.bass, s.mid, s.treble,
               s.bloom, s.drive, s.warmth);
}

void loop() {
    const fl::u32 now = millis();
    float dtMs = (gLastMs == 0) ? 16.0f : static_cast<float>(now - gLastMs);
    if (dtMs > 100.0f)
        dtMs = 100.0f; // a stall plays out as one slow frame, not a jump
    gLastMs = now;

    if (!gAutoPump) {
        fl::audio::Sample sample = audio.next();
        if (sample.isValid())
            gProcessor->update(sample);
    }

    flowring::SwellTuning &tune = gSwell->tuning;
    tune.source = static_cast<flowring::SoundSource>(soundSource.as_int());
    tune.reactivity = reactivity.value();
    tune.attackMs = attackMs.value();
    tune.releaseMs = releaseMs.value();
    gSwell->update(now, dtMs);
    const flowring::SwellState &sound = gSwell->state();

    chooseConcept(now);

    flowring::FrameInfo frame{dtMs, flowSpeed.value(), &sound};
    fl::span<flowring::CRGB16> out(gFrame, NUM_LEDS);

    const float fadeMs = crossfadeSeconds.value() * 1000.0f;
    const float fadeT =
        (gPrevious < 0) ? 1.0f : static_cast<float>(now - gFadeStartMs) / fadeMs;
    if (fadeT >= 1.0f) {
        gPrevious = -1;
        flowring::conceptAt(gCurrent)->render(frame, out);
    } else {
        // Both moods keep moving during the fade; ease in and out.
        flowring::conceptAt(gPrevious)
            ->render(frame, fl::span<flowring::CRGB16>(gFadeFrom, NUM_LEDS));
        flowring::conceptAt(gCurrent)
            ->render(frame, fl::span<flowring::CRGB16>(gFadeTo, NUM_LEDS));
        const float e = fadeT * fadeT * (3.0f - 2.0f * fadeT);
        for (int i = 0; i < NUM_LEDS; ++i)
            gFrame[i] = flowring::hdLerp(gFadeFrom[i], gFadeTo[i], e);
    }

    // The one and only 8.8 -> 8-bit conversion.
    static fl::u8 sFrame = 0;
    flowring::quantizeFrame(fl::span<const flowring::CRGB16>(gFrame, NUM_LEDS),
                            leds, brightness.value() / 255.0f,
                            CRGB(TypicalLEDStrip), dither.value(), sFrame++);

    if (printSound.value()) {
        static fl::u32 sLastPrint = 0;
        if (now - sLastPrint > 500) {
            sLastPrint = now;
            printSwell(sound);
        }
    }

    FastLED.show();
}
