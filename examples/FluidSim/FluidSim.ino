// @filter: (memory is large)
/// @file    FluidSim.ino
/// @brief   Stable-fluids (Navier-Stokes) solver on a 2D LED matrix
/// @example FluidSim.ino
///
/// A real incompressible fluid solver -- advection, diffusion and a pressure
/// projection step -- following Jos Stam's "Stable Fluids" (SIGGRAPH 1999),
/// backed by fl::FluidSim in src/fl/fx/2d/fluid_sim.h.
///
/// This sketch is fully compatible with the FastLED web compiler:
///   fastled examples/FluidSim --test --test-screenshot frame.png
///
/// Memory is (W+2)*(H+2)*4 bytes per field and the solver keeps 8 float
/// fields:
///
///   | Grid  | Solver state |
///   |-------|--------------|
///   | 32x32 | 36.1 KiB     |
///   | 48x32 | 53.1 KiB     |
///   | 48x48 | 78.1 KiB     |
///   | 64x64 | 136.1 KiB    |
///
/// The default is 64x64 on the web compiler, host builds and PSRAM boards,
/// and 48x32 everywhere else.

#include <FastLED.h>

#include "fl/fx/2d/fluid_sim.h"
#include "fl/math/xymap.h"
#include "fl/ui/ui.h"

// -- Matrix config --
// Override the grid at compile time: -DFLUID_W=.. -DFLUID_H=.., or
// -DFLUID_GRID=N for an NxN square (e.g. -DFLUID_GRID=32 for 36.1 KiB).
#if defined(FLUID_GRID)
#define FLUID_DEFAULT_W FLUID_GRID
#define FLUID_DEFAULT_H FLUID_GRID
#elif defined(FL_IS_WASM) || defined(FL_IS_STUB) || defined(CONFIG_SPIRAM) || \
    defined(BOARD_HAS_PSRAM)
#define FLUID_DEFAULT_W 64  // 136.1 KiB of solver state
#define FLUID_DEFAULT_H 64
#else
#define FLUID_DEFAULT_W 48  // 53.1 KiB: fits internal RAM on ESP32-class parts
#define FLUID_DEFAULT_H 32
#endif
#ifndef FLUID_W
#define FLUID_W FLUID_DEFAULT_W
#endif
#ifndef FLUID_H
#define FLUID_H FLUID_DEFAULT_H
#endif
#define WIDTH FLUID_W
#define HEIGHT FLUID_H
#define NUM_LEDS (WIDTH * HEIGHT)
#ifndef DATA_PIN
#define DATA_PIN FL_PIN_CLOCKLESS_1
#endif
#define BRIGHTNESS 255
#define SERPENTINE true

CRGB leds[NUM_LEDS];
fl::XYMap xyMap(WIDTH, HEIGHT, SERPENTINE);
fl::FluidSim fluidSim(xyMap);

// -- UI controls --
fl::UITitle title("FluidSim");
fl::UIDescription description(
    "Incompressible Navier-Stokes solver (Jos Stam, Stable Fluids 1999) on a "
    "2D LED matrix. Three Gaussian splat injectors with noise-modulated jets. "
    "Concept by Stefan Petrick, solver implementation for FastLED.");
fl::UISlider viscosity("Viscosity", 0.0001f, 0.0f, 0.001f, 0.00001f);
fl::UISlider diffusion("Diffusion", 0.0001f, 0.0f, 0.001f, 0.00001f);
fl::UISlider dissipation("Density Dissipation", 0.995f, 0.90f, 1.0f, 0.001f);
fl::UISlider forceStrength("Force Strength", 12.0f, 0.5f, 40.0f, 0.1f);
fl::UISlider splatRadius("Splat Radius", 2.5f, 0.5f, 12.0f, 0.1f);
fl::UISlider jetSpeed("Jet Angle Speed", 0.35f, 0.0f, 1.0f, 0.01f);
fl::UISlider dyeEnergy("Dye Energy (per second)", 0.9f, 0.0f, 5.0f, 0.05f);
fl::UISlider iterations("Solver Iterations", 12, 4, 40, 1);
fl::UIGroup solverGroup("Solver", viscosity, diffusion, dissipation, iterations);
fl::UIGroup injectorGroup("Injectors", forceStrength, splatRadius, jetSpeed, dyeEnergy);
fl::UIDropdown colorMode("Color Mode", {"Heat", "Ink", "Aurora"});
fl::UIGroup appearanceGroup("Appearance", colorMode);

void setup() {
    Serial.begin(115200);
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS).setScreenMap(xyMap);
    FastLED.setBrightness(BRIGHTNESS);
}

void loop() {
    const uint32_t now = fl::millis();

    fl::FluidSimConfig &cfg = fluidSim.config();
    cfg.viscosity = viscosity.as<float>();
    cfg.diffusion = diffusion.as<float>();
    cfg.dissipation = dissipation.as<float>();
    cfg.forceStrength = forceStrength.as<float>();
    cfg.splatRadius = splatRadius.as<float>();
    cfg.jetSpeed = jetSpeed.as<float>();
    cfg.dyeEnergy = dyeEnergy.as<float>();
    cfg.iterations = static_cast<fl::u16>(iterations.as<int>());
    const int mode = colorMode.as_int();
    if (mode == 0) {
        cfg.colorMode = fl::FluidColorMode::Heat;
    } else if (mode == 1) {
        cfg.colorMode = fl::FluidColorMode::Ink;
    } else {
        cfg.colorMode = fl::FluidColorMode::Aurora;
    }

    fluidSim.draw(fl::Fx::DrawContext(now, fl::span<CRGB>(leds, NUM_LEDS)));
    FastLED.show();

    static uint32_t lastReport = 0;
    if (now - lastReport >= 1000) {
        lastReport = now;
        Serial.print("fluid peak=");
        Serial.println(fluidSim.peakDensity());
    }
}
