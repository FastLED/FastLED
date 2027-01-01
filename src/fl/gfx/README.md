# fl/gfx — 2D Graphics for LED Matrices

Antialiased lines, circles, rings, and polygons on rectangular pixel
buffers. One header, five functions, any pixel type.

```cpp
#include "fl/gfx/gfx.h"
```

---

## 1. Hello Canvas

A **canvas** wraps a pixel buffer you already have. It doesn't allocate.

```cpp
CRGB leds[256];                              // your buffer
fl::CanvasRGB canvas(leds, 16, 16);          // 16 wide, 16 tall

canvas.drawDisc(CRGB::Red, 8.0f, 8.0f, 4.0f);  // red circle at center
```

That's it. The pixels are written directly into `leds[]`.

---

## 2. Drawing Shapes

Every function takes **color first, then coordinates**. Coordinates can be
`float`, `int`, or fixed-point — see [Section 5](#5-coordinate-types).

### drawLine — thin line

```cpp
canvas.drawLine(CRGB::White, x0, y0, x1, y1);
```

Wu-style antialiased line. Diagonal lines get smooth subpixel blending.
Axis-aligned lines with integer coords produce crisp 1px strokes.

```cpp
// crisp horizontal line
canvas.drawLine(CRGB::White, 0, 8, 15, 8);

// smooth diagonal with subpixel positioning
canvas.drawLine(CRGB::White, 0.0f, 0.0f, 15.0f, 8.3f);
```

### drawDisc — filled circle

```cpp
canvas.drawDisc(color, cx, cy, radius);
```

Solid disc with a soft 1px antialiased edge. Pixels fully inside the
radius get full color. Pixels at the boundary get partial brightness.

```cpp
canvas.drawDisc(CRGB::Red, 8.0f, 8.0f, 4.5f);
```

### drawRing — hollow circle

```cpp
canvas.drawRing(color, cx, cy, innerRadius, thickness);
```

An annulus (donut). The band runs from `innerRadius` to
`innerRadius + thickness`. Both edges are antialiased. Pixels inside
`innerRadius` are not touched — the "hole" stays transparent.

```cpp
// ring centered at (8,8), inner radius 4, 2px wide band
canvas.drawRing(CRGB::Blue, 8.0f, 8.0f, 4.0f, 2.0f);
```

### drawStrokeLine — thick line

```cpp
canvas.drawStrokeLine(color, x0, y0, x1, y1, thickness);
canvas.drawStrokeLine(color, x0, y0, x1, y1, thickness, cap);
```

A line with width. The `thickness` is the full width (a thickness of 3
means 1.5px on each side of the centerline). Edges use distance-based
falloff for smooth antialiasing.

```cpp
// 3px wide line, default flat caps
canvas.drawStrokeLine(CRGB::Green, 2.0f, 8.0f, 14.0f, 8.0f, 3.0f);

// same line with round end caps
canvas.drawStrokeLine(CRGB::Green, 2.0f, 8.0f, 14.0f, 8.0f, 3.0f,
                      fl::LineCap::ROUND);
```

**End cap styles:**

| Style | What it does |
|-------|-------------|
| `FLAT` | Ends exactly at the endpoints (default) |
| `ROUND` | Semicircle caps extending past each endpoint |
| `SQUARE` | Rectangle caps extending half-thickness past each endpoint |

### drawPolygon — filled polygon

```cpp
canvas.drawPolygon(color, points);          // points: PolyPoint<Coord> array
canvas.drawPolygon(color, points, mode);    // e.g. fl::DrawMode::DRAW_MODE_OVERWRITE
```

An arbitrary polygon filled with the **even-odd rule** — self-intersecting
outlines (bowties, stars) work too. Every edge is antialiased with exact
sub-pixel coverage.

```cpp
// four float vertices
fl::PolyPoint<float> quad[4] = {
    {3.0f, 4.0f}, {12.0f, 2.5f}, {10.0f, 11.0f}, {2.0f, 9.5f}
};
canvas.drawPolygon(CRGB::Cyan, quad);

// any coordinate type works, same rules as the other primitives
fl::PolyPoint<int> tri[3] = {{5, 5}, {20, 8}, {10, 22}};
canvas.drawPolygon(CRGB::Yellow, tri);
```

- **3 to MAXN vertices.** Fewer than 3 draws nothing; more than MAXN is
  truncated to the first MAXN. The default MAXN is 32 wherever the
  32-vertex working set (~4.2 KB) has a home, and 8 elsewhere. It has a
  home on any target without `FL_PLATFORM_HAS_SMALL_STACK` (AVR, Teensy
  LC, LPC804, ... have small stacks; STM32F103C8, Teensy 3.x and Uno R4
  do not), or in an `fl::scratch` side-stack arena
  (`FL_SCRATCH_STACK_BYTES`, see `fl/stl/scratch.h`) of at least
  `FL_GFX_POLYGON_LARGE_TIER_ARENA_BYTES` (4215 B). ESP8266 ships a
  4608 B arena (single-threaded builds; 0 under `FASTLED_MULTITHREADED`),
  so it gets 32 even though its `loop()` stack is only 4 KB. A working
  set that fits the arena is leased from it; if the arena
  is exhausted at run time (other `fl::scratch` users hold it), the draw
  is skipped. On ESP8266 the default 32/64 Exact lease takes up to
  4215 B, so every *other* lease live during that draw shares the
  remaining 393 B (a smaller explicit tier leaves more); see the budget
  in `fl/stl/scratch.h`. Other small-stack targets have no
  arena by default (their stack and `.bss` share one SRAM, so an arena
  frees nothing); a sketch opts in with `-DFL_SCRATCH_STACK_BYTES=N`, see
  `fl/stl/scratch.h` for sizing. A working set that does not fit stays
  on the stack. Pass MAXN explicitly for more vertices:
  `canvas.drawPolygon<int, 12>(color, span)`.
- **2 KB AVR parts (Uno, Nano).** Exact at the default 8/16 tier needs
  ~1.2 KB of stack; the reference build (a 16x16 CRGB canvas, FastLED,
  Serial, no other globals) leaves ~950 B, so the draw overflows the
  stack. Use `PolyFill::ABuffer` (~0.6 KB, ~0.8 KB with callees) or a
  canvas of at most 16x8 for Exact. Every extra global shrinks the
  margin, so check your sketch's free stack before choosing a backend.
  `fl::scratch` does not help there (same SRAM).
  See the tier notes in `fl/gfx/canvas.h`.
- **Fill rule** — even-odd: a point is inside if a ray crosses an odd
  number of edges. No holes or subpaths.
- **Vertex coordinates** clamp to ±8191 px, so out-of-range values can't
  overflow.
- Degenerate input (duplicate or collinear vertices, fully off-canvas
  polygons) is safe — it just draws nothing.
- **Fill backend** — the fourth template argument picks it:
  `fl::gfx::PolyFill::Exact` (the default; exact per-pixel area, 256
  levels) or `fl::gfx::PolyFill::ABuffer` (8x4 subpixel samples, 32
  levels; faster on dense fills, smaller working set, ignores CHUNK):
  `canvas.drawPolygon<fl::s16x16, 8, 16, fl::gfx::PolyFill::ABuffer>(color, span)`.

See `examples/Polygon/Polygon.ino` for both backends, float and `s16x16`
vertices, even-odd self-intersection, additive vs overwrite drawing and an
explicit MAXN.

---

## 3. Working with the Canvas

### Creating

```cpp
// Most common — raw array
CRGB leds[256];
fl::CanvasRGB canvas(leds, 16, 16);

// Explicit span
fl::span<CRGB> buf(leds, 256);
fl::CanvasRGB canvas(buf, 16, 16);
```

`CanvasRGB` is the convenience class for `Canvas<CRGB>` (it is not a type alias, so it does not convert to `Canvas<CRGB>&`). For other pixel
types, use `Canvas<T>` directly (see [Section 7](#7-custom-pixel-types)).

### Reading and writing pixels

```cpp
canvas.at(3, 7) = CRGB::Red;       // set pixel at x=3, y=7
CRGB c = canvas.at(3, 7);          // read it back
```

### Bounds checking

```cpp
if (canvas.has(x, y)) { ... }      // true if 0<=x<width and 0<=y<height
int n = canvas.size();              // width * height
```

### Clearing between frames

Drawing is **additive** — each draw call adds to what's already there.
To start a fresh frame, zero the buffer yourself:

```cpp
memset(leds, 0, sizeof(leds));      // clear to black
canvas.drawDisc(CRGB::Red, ...);    // draw on clean slate
```

This is intentional. Each draw function also takes an optional trailing
`fl::DrawMode` (`DRAW_MODE_BLEND` is the default, `DRAW_MODE_OVERWRITE`
replaces pixels instead of adding). Additive blending lets you layer shapes naturally:

```cpp
memset(leds, 0, sizeof(leds));
canvas.drawDisc(CRGB(255, 0, 0), 6.0f, 8.0f, 3.0f);   // red circle
canvas.drawDisc(CRGB(0, 0, 255), 10.0f, 8.0f, 3.0f);   // blue circle
// overlap region becomes purple
```

---

## 4. Putting It Together

A typical animation loop:

```cpp
CRGB leds[256];
fl::CanvasRGB canvas(leds, 16, 16);

void loop() {
    memset(leds, 0, sizeof(leds));

    float t = millis() / 1000.0f;

    // bouncing disc
    float cx = 8.0f + 5.0f * sin(t);
    float cy = 8.0f + 5.0f * cos(t * 0.7f);
    canvas.drawDisc(CRGB::Red, cx, cy, 3.0f);

    // crosshair
    canvas.drawLine(CRGB(0, 80, 0), cx - 4.0f, cy, cx + 4.0f, cy);
    canvas.drawLine(CRGB(0, 80, 0), cx, cy - 4.0f, cx, cy + 4.0f);

    // pulsing ring
    float r = 2.0f + sin(t * 3.0f);
    canvas.drawRing(CRGB::Blue, 8.0f, 8.0f, r, 1.5f);

    FastLED.show();
}
```

---

## 5. Coordinate Types

All draw functions are templated on coordinate type. Use whatever fits:

| Type | When to use | Example |
|------|------------|---------|
| `float` | General purpose, smooth animation | `8.0f, 8.3f` |
| `int` | Pixel-aligned geometry, no AA needed | `0, 8, 15, 8` |
| `fl::s16x16` | No FPU, high precision (16-bit fraction) | `fl::s16x16(8.5f)` |
| `fl::s8x8` | No FPU, minimal RAM (8-bit fraction) | `fl::s8x8(8.5f)` |

```cpp
// These all draw the same circle:

// float
canvas.drawDisc(CRGB::Red, 8.0f, 8.0f, 4.5f);

// int (snaps to pixel grid — no fractional positioning)
canvas.drawDisc(CRGB::Red, 8, 8, 4);

// fixed-point
fl::s16x16 cx(8.0f), cy(8.0f), r(4.5f);
canvas.drawDisc(CRGB::Red, cx, cy, r);
```

All coordinates in a single call must be the same type — you can't mix
`float` and `int` in one call.

---

## 6. Fixed-Point Coordinates (`s16x16`, `s8x8`)

On 8-bit MCUs (AVR, ATtiny) there is no FPU — every `float` operation
compiles to a slow software routine. `fl::s16x16` is a signed 16.16
fixed-point type that does all math with integer shifts and multiplies,
giving deterministic, FPU-free rendering at full subpixel precision.

*Blazing fast fixed integer drawing - Courtesy of https://www.reddit.com/user/sutaburosu/*

[Reddit Video https://www.reddit.com/r/FastLED/comments/1rlzrob/antialiased_subpixel_positioned_2d_graphics](https://www.reddit.com/r/FastLED/comments/1rlzrob/antialiased_subpixel_positioned_2d_graphics)

<img width="1107" height="1062" alt="image" src="https://github.com/user-attachments/assets/0cc67dad-d47e-428c-8c93-ab465823ac85" />

### Quick start

```cpp
#include "fl/gfx/gfx.h"
#include "fl/math/fixed_point/s16x16.h"

using fl::s16x16;

CRGB leds[256];
fl::CanvasRGB canvas(leds, 16, 16);

s16x16 cx(8.0f), cy(8.0f), r(4.5f);
canvas.drawDisc(CRGB::Red, cx, cy, r);
```

All draw functions accept `s16x16` coordinates anywhere you would use
`float`. The only rule: **every coordinate in a single call must be the
same type** — don't mix `float` and `s16x16`.

### Creating values

```cpp
// From a float literal (converted at construction time)
s16x16 a(3.25f);

// From an integer (no fractional part)
s16x16 b(10);          // integer constructor

// From raw fixed-point representation (advanced)
s16x16 c = s16x16::from_raw(0x00048000);  // 4.5 in 16.16
```

The constructors are `explicit`, so implicit conversions such as
`s16x16 x = 3.25f;` won't compile. Write `s16x16 x(3.25f);`, and prefer
float literals (`3.25f`) over `double` ones.

### Arithmetic

`s16x16` supports the standard operators. All intermediate math stays
in fixed-point — no float conversions in the hot path.

```cpp
s16x16 a(2.5f), b(1.5f);

s16x16 sum  = a + b;        // 4.0
s16x16 diff = a - b;        // 1.0
s16x16 prod = a * b;        // 3.75
s16x16 quot = a / b;        // 1.666...
s16x16 neg  = -a;           // -2.5

bool eq = (a == b);          // false
bool lt = (a < b);           // false
```

### Converting back

```cpp
s16x16 v(7.25f);

int   i = v.to_int();       // 7  (truncates fractional part)
float f = v.to_float();     // 7.25
fl::i32 raw = v.raw();           // underlying 16.16 representation
```

### Drawing with fixed-point

Every canvas draw function works identically with `s16x16`:

```cpp
s16x16 x0(1.0f), y0(2.0f), x1(14.0f), y1(12.5f);
s16x16 cx(8.0f), cy(8.0f), r(5.0f), thick(2.0f);

canvas.drawLine(CRGB::White, x0, y0, x1, y1);
canvas.drawDisc(CRGB::Red, cx, cy, r);
canvas.drawRing(CRGB::Blue, cx, cy, r, thick);
canvas.drawStrokeLine(CRGB::Green, x0, y0, x1, y1, thick);
canvas.drawStrokeLine(CRGB::Green, x0, y0, x1, y1, thick,
                      fl::LineCap::ROUND);
```

Antialiasing, distance calculations, and bounding-box iteration all run
in pure integer arithmetic internally — the graphics engine has
specialized code paths for `s16x16` (e.g. `coordToU8`, `fromInt`,
`fromFrac`) that avoid any float conversion.

### `s8x8` — compact fixed-point

`fl::s8x8` is a signed 8.8 fixed-point type stored in a 16-bit integer.
It has half the range and precision of `s16x16` but uses half the RAM
per value — useful on the most memory-constrained targets.

```cpp
#include "fl/gfx/gfx.h"
#include "fl/math/fixed_point/s8x8.h"

using fl::s8x8;

s8x8 cx(8.0f), cy(8.0f), r(4.5f);
canvas.drawDisc(CRGB::Red, cx, cy, r);
```

The API is identical to `s16x16` — same constructor, same operators,
same `to_int()` / `to_float()` / `raw()` / `from_raw()` accessors.

**Limits:** integer part is -128..127, fractional resolution is 1/256.
Coordinates or radii beyond ±127 will overflow. For larger canvases,
use `s16x16` instead.

### When to use each type

| | `float` | `s16x16` | `s8x8` |
|---|---------|----------|--------|
| **Best for** | ARM Cortex-M4+, ESP32, desktop | AVR/ATtiny, high precision | AVR/ATtiny, tight RAM |
| **Storage** | 4 bytes | 4 bytes | 2 bytes |
| **Integer range** | ±3.4×10³⁸ | ±32767 | ±127 |
| **Fractional bits** | ~23 (mantissa) | 16 | 8 |
| **Speed (no FPU)** | Slow (software emulation) | Fast (native integer ops) | Fast (native integer ops) |
| **Speed (with FPU)** | Fast (hardware) | Comparable or slightly slower | Comparable or slightly slower |
| **Determinism** | Platform-dependent rounding | Bit-exact across platforms | Bit-exact across platforms |

**Rule of thumb:** if your target has a hardware FPU, use `float`. On
FPU-less MCUs, use `s16x16` for general use or `s8x8` when RAM is
critical and your canvas fits within ±127 pixels.

---

## 7. Custom Pixel Types

`Canvas<T>` works with any pixel type that satisfies this contract:

```cpp
struct MyPixel {
    typedef SomeType fp;                        // channel precision type

    MyPixel& nscale8(fl::u8 scale);             // dim by scale/256
    MyPixel& operator+=(const MyPixel& rhs);    // saturating add
    // must be copyable: MyPixel c = other;
};
```

**What each method does:**

- **`nscale8(scale)`** — multiply all channels by `scale/256`. Called
  for antialiased edges to blend partial-brightness pixels.
- **`operator+=`** — add another pixel's color, clamping to max. Called
  by every draw operation to write into the buffer (additive blending).
- **`fp`** — the underlying channel type. `u8` for CRGB, `u8x8` for
  CRGB16. Used by higher-level code to choose precision-appropriate
  scaling.

### CRGB16 — 16-bit color

`CRGB16` uses `u8x8` (8.8 unsigned fixed-point) channels instead of
`u8`. That's 256x finer brightness steps per channel — useful when you
need smooth fades, HDR accumulation, or antialiased compositing without
banding.

```cpp
#include "fl/gfx/gfx.h"
#include "fl/gfx/crgb16.h"

using fl::CRGB16;
using fl::u8x8;

CRGB16 buffer[256];
fl::Canvas<CRGB16> canvas(fl::span<CRGB16>(buffer, 256), 16, 16);

CRGB16 red(u8x8(255.0f), u8x8(0.0f), u8x8(0.0f));

canvas.drawDisc(red, 8.0f, 8.0f, 4.5f);
canvas.drawLine(red, 0.0f, 0.0f, 15.0f, 8.0f);
canvas.drawRing(red, 8.0f, 8.0f, 5.0f, 2.0f);
canvas.drawStrokeLine(red, 2.0f, 8.0f, 14.0f, 8.0f, 3.0f);
```

CRGB16 also has `nscale(u8x8)` for full-precision scaling without
truncating to 8 bits.

---

## 8. Edge Cases

All primitives are safe with degenerate inputs — no crashes, no
out-of-bounds writes:

| Input | Behavior |
|-------|----------|
| `drawDisc` with zero radius, `drawStrokeLine` with zero thickness | Draws nothing |
| `drawRing` with zero thickness | Still draws a soft antialiased circle |
| Zero-length `drawStrokeLine` | Draws nothing |
| Zero-length `drawLine` | Still draws the point |
| Fewer than 3 polygon vertices, or all collinear | Draws nothing |
| More than MAXN polygon vertices | Truncated to the first MAXN (default 32, or 8 on small-stack targets without a large enough `fl::scratch` arena) |
| Center off-screen | Clips to canvas bounds |
| Shape partially off-screen | Only visible pixels are written |
| Negative coordinates | Clipped — no wrap-around |

---

## 9. How It Works

**Buffer layout.** Pixels are stored row-major: `buffer[y * width + x]`.
This gives sequential memory access when iterating rows — optimal for
cache performance on LED matrices.

**Antialiasing.** All primitives use distance-based antialiasing with a
half-pixel soft zone:

- `drawLine` — Wu's algorithm: each pixel along the line is split across
  two adjacent rows/columns based on fractional position.
- `drawDisc` — pixels within `radius ± 0.5` get brightness proportional
  to `(r_outer² - d²) / (r_outer² - r_inner²)`.
- `drawRing` — same AA math applied to both inner and outer edges.
- `drawStrokeLine` — perpendicular distance from centerline, with a
  precomputed 256-entry LUT for sqrt-based falloff.
- `drawPolygon` — exact even-odd scanline fill: each row's edge crossings
  are paired into spans and the sub-pixel area of every span is integrated
  in integer arithmetic, so edges get true per-pixel coverage instead of
  a distance falloff.

**Performance.** The primitives iterate only the bounding box of each
shape (not the entire canvas). On a 32x32 canvas, 100 draw calls
complete in under 100ms — roughly 10,000 calls/sec in release mode.

---

## Files

| File | What's in it |
|------|-------------|
| `gfx.h` | Main include — brings in everything below except `crgb16.h` |
| `canvas.h` | `Canvas<T>` struct and method declarations |
| `primitives.h` | Drawing algorithm implementations |
| `crgb16.h` | `CRGB16` pixel type with `u8x8` channels |
| `draw_mode.h` | `fl::DrawMode` |
