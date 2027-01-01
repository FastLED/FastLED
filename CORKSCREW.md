# Corkscrew Pipeline: computeTile and multiSample Integration

## Overview

The FastLED corkscrew allows the user to write to a regular rectangular buffer and have it displayed on a dense corkscrew of LEDs.

Dense 144LED @ 3.28 are cheap and readily available. They are cheap, have high density.

## Pipeline Components

### 1. User Paints to XY Grid

Users create patterns on a 2D rectangular grid (`fl::Grid<CRGB>`) using standard XY coordinates.

```cpp
#include <FastLED.h>
#include "fl/gfx/corkscrew.h"
#include "fl/math/grid.h"

CRGB leds[144];
// 19 turns. Pass the LED buffer so that draw() has somewhere to write.
fl::Corkscrew corkscrew(19.0f, fl::span<CRGB>(leds, 144));

void setup() {
    FastLED.addLeds<WS2812, 3, GRB>(leds, 144);
}

void loop() {
    fl::Grid<CRGB>& surface = corkscrew.surface();  // cylinderWidth() x cylinderHeight()
    surface.at(0, 0) = CRGB::Red;                   // paint in XY coordinates
    corkscrew.draw();                               // map the surface onto leds
    FastLED.show();
}
```

### 2. LED Projection: Corkscrew → XY Grid

Each LED in the corkscrew has a corresponding floating-point position on the XY grid:

```cpp
// Simplified from calculateLedPositionExtended() in corkscrew.cpp.hpp (no-gap case)
vec2f calculateLedPosition(uint16_t ledIndex, uint16_t numLeds, uint16_t width) {
    const float ledProgress = static_cast<float>(ledIndex) / static_cast<float>(numLeds - 1);
    const uint16_t row = ledIndex / width;  // Which turn (vertical position)
    const uint16_t remainder = ledIndex % width;  // Position within turn
    const float alpha = static_cast<float>(remainder) / static_cast<float>(width);
    
    const float width_pos = ledProgress * numLeds;
    const float height_pos = static_cast<float>(row) + alpha;
    
    return vec2f(width_pos, height_pos);
}
```

### 3. computeTile: Splat Pixel Rendering

The `splat` function implements the "computeTile" concept by converting floating-point positions to `Tile2x2_u8` structures representing neighbor intensities:

```cpp
// Simplified from splat.cpp.hpp
Tile2x2_u8 splat(vec2f xy) {
    // 1) Get integer cell indices
    int16_t cx = static_cast<int16_t>(floorf(xy.x));
    int16_t cy = static_cast<int16_t>(floorf(xy.y));
    
    // 2) Calculate fractional offsets [0..1)
    float fx = xy.x - cx;
    float fy = xy.y - cy;
    
    // 3) Compute bilinear weights for 4 neighbors
    float w_ll = (1 - fx) * (1 - fy); // lower-left
    float w_lr = fx * (1 - fy);       // lower-right  
    float w_ul = (1 - fx) * fy;       // upper-left
    float w_ur = fx * fy;             // upper-right
    
    // 4) Build Tile2x2_u8 with weights as intensities [0..255]
    Tile2x2_u8 out(vec2<uint16_t>(cx, cy));
    out.lower_left()  = to_uint8(w_ll);
    out.lower_right() = to_uint8(w_lr);
    out.upper_left()  = to_uint8(w_ul);
    out.upper_right() = to_uint8(w_ur);
    
    return out;
}
```

### 4. Tile2x2_u8: Neighbor Intensity Representation

The `Tile2x2_u8` structure represents the sampling strength from the four nearest neighbors:

```cpp
class Tile2x2_u8 {
    uint8_t mTile[2][2];        // 4 neighbor intensities [0..255]
    vec2<uint16_t> mOrigin;     // Base grid coordinate (cx, cy)
    
    // Access methods for the 4 neighbors:
    uint8_t& lower_left();   // (0,0) - weight for pixel at (cx, cy)
    uint8_t& lower_right();  // (1,0) - weight for pixel at (cx+1, cy)  
    uint8_t& upper_left();   // (0,1) - weight for pixel at (cx, cy+1)
    uint8_t& upper_right();  // (1,1) - weight for pixel at (cx+1, cy+1)
};
```

### 5. Cylindrical Wrapping with Tile2x2_u8_wrap

For corkscrew mapping, the tile needs cylindrical wrapping:

```cpp
// From corkscrew.cpp.hpp - calculateTileAtWrap(), which at_wrap() calls or caches
Tile2x2_u8_wrap Corkscrew::calculateTileAtWrap(float i) const {
    Tile2x2_u8 tile = at_splat_extrapolate(i);  // Get base tile
    Tile2x2_u8_wrap::Entry data[2][2];
    vec2<u16> origin = tile.origin();

    for (fl::u8 x = 0; x < 2; x++) {
        for (fl::u8 y = 0; y < 2; y++) {
            vec2<u16> pos = origin + vec2<u16>(x, y);
            // Apply cylindrical wrapping to x-coordinate
            pos.x = fl::fmodf(pos.x, static_cast<float>(mWidth));
            data[x][y] = {pos, tile.at(x, y)};  // {position, intensity}
        }
    }
    return Tile2x2_u8_wrap(data);
}
```

### 6. multiSample: Weighted Color Sampling

`draw()` (multi-sampling is on by default) implements the "multiSample" concept by using tile intensities to determine sampling strength:

```cpp
// Per-LED core of Corkscrew::draw()
Tile2x2_u8_wrap tile = at_wrap(static_cast<float>(led_idx));

fl::u32 r_accum = 0, g_accum = 0, b_accum = 0;
fl::u32 total_weight = 0;

// Sample from each of the 4 neighbors
for (fl::u8 x = 0; x < 2; x++) {
    for (fl::u8 y = 0; y < 2; y++) {
        const auto& entry = tile.at(x, y);
        vec2<u16> pos = entry.first;    // Grid position
        fl::u8 weight = entry.second;   // Sampling intensity [0..255]

        if (pos.x < source_surface->width() && pos.y < source_surface->height()) {
            CRGB sample_color = source_surface->at(pos.x, pos.y);
            r_accum += static_cast<fl::u32>(sample_color.r) * weight;
            g_accum += static_cast<fl::u32>(sample_color.g) * weight;
            b_accum += static_cast<fl::u32>(sample_color.b) * weight;
            total_weight += weight;
        }
    }
}

// The weighted average is the LED color
```

## Complete Pipeline Flow

```
1. User draws → XY Grid (CRGB values at integer coordinates)
                    ↓
2. LED projection → vec2f position on grid (floating-point)
                    ↓  
3. computeTile    → Tile2x2_u8 (4 neighbor intensities)
   (splat)           ↓
4. Wrap for       → Tile2x2_u8_wrap (cylindrical coordinates + intensities)
   cylinder          ↓
5. multiSample    → Weighted sampling from 4 neighbors
   (draw)            ↓
6. Final LED color → CRGB value for corkscrew LED
```

## Key Insights

### Sub-Pixel Accuracy
The system achieves sub-pixel accuracy by:
- Using floating-point LED positions on the grid
- Converting to bilinear weights for 4 nearest neighbors
- Performing weighted color sampling instead of nearest-neighbor

### Cylindrical Mapping
- X-coordinates wrap around the cylinder circumference
- Y-coordinates represent vertical position along the helix
- Width = LEDs per turn, Height = total vertical segments

### Anti-Aliasing
The weighted sampling naturally provides anti-aliasing:
- Sharp grid patterns become smoothly interpolated on the corkscrew
- Reduces visual artifacts from the discrete→continuous→discrete mapping

## Performance Characteristics

- **Memory**: O(W×H) for grid (O(N) for corkscrew LEDs where O(N) <= O(WxH) == O(WxW))
- **Computation**: O(N) with 4 samples per LED (constant factor)
- **Quality**: Sub-pixel accurate with built-in anti-aliasing


## Solder Gaps

Often LED strips are soldered together. This leaves a gap between the LEDs at
each joint. The `fl::Gap` constructor argument is meant to compensate for it,
but the current implementation is a simplification: once the gap triggers, it
places LEDs one full turn apart and does not use the gap size.
