# FastLED Core Library (`src/fl`)

This document introduces the FastLED core library housed under `src/fl/`, first by listing its headers, then by progressively expanding into an educational guide for two audiences:
- First‑time FastLED users who want to understand what lives below `FastLED.h` and how to use common utilities
- Experienced C++ developers exploring the `fl::` API as a cross‑platform, STL‑free foundation

FastLED avoids direct dependencies on the C++ standard library in embedded contexts and offers its own STL‑like building blocks in the `fl::` namespace.

## Table of Contents

- [Overview and Quick Start](#overview-and-quick-start)
- [Header Groups (5 major areas)](#header-groups-5-major-areas)
  - [STL‑like data structures and core utilities](#1-stllike-data-structures-and-core-utilities)
  - [Graphics, geometry, and rendering](#2-graphics-geometry-and-rendering)
  - [Color, math, and signal processing](#3-color-math-and-signal-processing)
  - [Concurrency, async, and functional](#4-concurrency-async-and-functional)
  - [I/O, JSON, and text/formatting](#5-io-json-and-textformatting)
- [Comprehensive Module Breakdown](#comprehensive-module-breakdown)
- [Guidance for New Users](#guidance-for-new-users)
- [Guidance for C++ Developers](#guidance-for-c-developers)

---

## Overview and Quick Start

### What is `fl::`?

`fl::` is FastLED’s cross‑platform foundation layer. It provides containers, algorithms, memory utilities, math, graphics primitives, async/concurrency, I/O, and platform shims designed to work consistently across embedded targets and host builds. It replaces common `std::` facilities with equivalents tailored for embedded constraints and portability.

Key properties:
- Cross‑platform, embedded‑friendly primitives
- Minimal dynamic allocation where possible; clear ownership semantics
- Consistent naming and behavior across compilers/toolchains
- Prefer composable, header‑driven utilities

### Goals and design constraints

- Avoid fragile dependencies on `std::` in embedded builds; prefer `fl::` types
- Emphasize deterministic behavior and low overhead
- Provide familiar concepts (vector, span, optional, variant, function) with embedded‑aware implementations
- Offer safe RAII ownership types and moveable wrappers for resource management
- Keep APIs flexible by preferring non‑owning views (`fl::span`) as function parameters

### Naming and idioms

- Names live in the `fl::` namespace
- Prefer `fl::span<T>` as input parameters over owning containers
- Use `fl::shared_ptr<T>` / `fl::unique_ptr<T>` instead of raw pointers
- Favor explicit ownership and lifetimes; avoid manual `new`/`delete`

### Getting started: common building blocks

Include the top‑level header you need, or just include `FastLED.h` in sketches. When writing platform‑agnostic C++ within this repo, include the specific `fl/` headers you use.

Common types to reach for:
- Containers and views: `fl::vector<T>`, `fl::deque<T>`, `fl::span<T>`, `fl::slice<T>`
- Strings and streams: `fl::string`, `fl::ostream`, `fl::sstream`, `fl::printf`
- Optionals and variants: `fl::optional<T>`, `fl::variant<...>`
- Memory/ownership: `fl::unique_ptr<T>`, `fl::shared_ptr<T>`, `fl::weak_ptr<T>`
- Functional: `fl::function<Signature>` (in `fl/stl/function.h`), `fl::function_list<Signature>` (in `fl/stl/function.h`)
- Concurrency: `fl::thread`, `fl::mutex`, `fl::ThreadLocal<T>`
- Async: `fl::task::Promise<T>`, `fl::task::Handle`
- Math: `fl::sin32`, `fl::fl_random`, `fl::map_range`, `fl::Gradient`
- Graphics: `fl::XYRasterU8Sparse`, `fl::ScreenMap`, `fl::RectangularDrawBuffer`, `fl::downscale`, `fl::Leds`
- Color: `fl::hsv8` (`CHSV`), `fl::HSV16`, color utilities in `fl/gfx/colorutils.h`
- JSON: `fl::json` with safe defaults and ergonomic access

Example: using containers, views, and ownership

```cpp
#include "fl/stl/vector.h"
#include "fl/stl/span.h"
#include "fl/stl/memory.h"   // for fl::make_unique

void process(fl::span<const int> values) {
    // Non-owning view over contiguous data
}

void example() {
    fl::vector<int> data;
    data.push_back(1);
    data.push_back(2);
    data.push_back(3);

    process(fl::span<const int>(data));

    auto ptr = fl::make_unique<int>(42);
    // Exclusive ownership; automatically freed when leaving scope
}
```

Example: JSON with safe default access

```cpp
#include "fl/stl/json.h"

void json_example(const fl::string& jsonStr) {
    fl::json json = fl::json::parse(jsonStr);
    int brightness = json["config"]["brightness"] | 128;  // default if missing
    bool enabled = json["enabled"] | false;
}
```

---

## Header Groups (5 major areas)

### 1) STL‑like data structures and core utilities

Containers, views, algorithms, compile‑time utilities, memory/ownership, portability helpers. Paths are relative to `src/`.

- Containers (`fl/stl/`): `vector.h`, `deque.h`, `queue.h`, `priority_queue.h`, `set.h`, `map.h`, `flat_map.h`, `unordered_map.h`, `unordered_set.h`, `list.h`, `circular_buffer.h`, `array.h`, `bitset.h`, `bitset_dynamic.h`, `detail/rbtree.h` (tree behind the ordered containers)
- Views and ranges (`fl/stl/`): `span.h` (preferred function parameter; also `fl::MatrixSlice`), `range_access.h`, `iterator.h`
- Tuples and algebraic types (`fl/stl/`): `tuple.h`, `pair.h`, `optional.h`, `variant.h`, `expected.h`
- Algorithms and helpers (`fl/stl/`): `algorithm.h`, `comparators.h`, `utility.h`, `move.h`
- SIMD: `fl/math/simd.h` (u8x16, u32x4, f32x4 register operations with platform delegation)
- Types and traits (`fl/stl/`): `int.h`, `stdint.h`, `cstddef.h`, `type_traits.h`, `initializer_list.h`
- Memory/ownership (`fl/stl/`): `unique_ptr.h`, `shared_ptr.h`, `weak_ptr.h`, `scoped_ptr.h`, `allocator.h`, `memory.h`, `new.h` (placement new), `scratch.h`, `singleton.h`
- Portability and diagnostics: `fl/stl/compiler_control.h`, `fl/stl/assert.h`, `fl/stl/bit_cast.h`, `fl/log/log.h` (`FL_DBG`, `FL_WARN`, `FL_ERROR`, category logs), `fl/system/trace.h`, `fl/system/export.h`, `fl/system/dll.h`

### 2) Graphics, geometry, and rendering

Rasterization, coordinate mappings, paths, grids, resampling, draw buffers, and related glue.

- Raster and buffers (`fl/gfx/`): `raster.h`, `raster_sparse.h`, `rectangular_draw_buffer.h`, `canvas.h`, `leds.h` (`fl::Leds`)
- Coordinates and mappings (`fl/math/`): `xmap.h`, `xymap.h`, `screenmap.h` (logical coordinates to LED positions)
- Paths and traversal: `fl/gfx/xypath.h`, `fl/gfx/xypath_impls.h`, `fl/gfx/xypath_renderer.h`, `fl/math/traverse_grid.h`, `fl/math/grid.h`, `fl/math/line_simplification.h`
- Geometry primitives: `fl/math/geometry.h` (points, vectors, rects)
- Resampling/scaling: `fl/gfx/downscale.h`, `fl/gfx/upscale.h`, `fl/math/supersample.h`
- Subpixel and specialized: `fl/gfx/tile2x2.h`, `fl/gfx/corkscrew.h`, `fl/math/wave/wave_simulation.h`, `fl/math/wave/wave_simulation_real.h`

### 3) Color, math, and signal processing

Color models, gradients, gamma, math helpers, random, noise, mapping, and basic DSP.

- Color and palettes (`fl/gfx/`): `colorutils.h`, `colorutils_misc.h`, `hsv.h`, `hsv16.h`, `gradient.h`, `fill.h`, `clear.h`, `splat.h`, `five_bit_hd_gamma.h`, `gamma_lut.h`
- Math and mapping (`fl/math/`): `math.h` (includes `map_range` and `clamp`), `sin32.h`, `random.h`, `lut.h`, `transform.h`, `ease.h`
- Noise and waves: `fl/math/noise/noise_woryley.h` (Worley/cellular noise), `fl/math/wave/`
- DSP and audio: `fl/audio/fft/fft.h`, `fl/audio/audio.h`, `fl/audio/audio_reactive.h`
- Time: `fl/stl/chrono.h` (`fl::millis()`), `fl/math/time_alpha.h`

### 4) Concurrency, async, and functional

Threads, synchronization, async primitives, eventing, and callable utilities.

- Threads and sync (`fl/stl/`): `thread.h`, `mutex.h` (a no-op fake on most embedded platforms), `thread_local.h`
- Async (`fl/task/`): `promise.h`, `promise_result.h`, `task.h`, `executor.h`
- Functional (`fl/stl/`): `function.h` (`fl::function` and the multicast `fl::function_list`), `functional.h`
- Events and engine hooks: `fl/system/engine_events.h`
- Interrupt service routines: `fl/stl/isr.h`

### 5) I/O, JSON, and text/formatting

Streams, strings, formatted output, filesystem, JSON, networking.

- Text and streams (`fl/stl/`): `string.h`, `ostream.h`, `istream.h`, `strstream.h` (`fl::sstream`), `stdio.h` (`fl::printf`, `fl::print`)
- JSON: `fl/stl/json.h` (`fl::json`, with the defaulting operator `|`)
- Filesystem: `fl/system/file_system.h`
- HTTP: `fl/net/http/fetch.h`

## Comprehensive Module Breakdown

This section groups headers by domain, explains their role, and shows minimal usage snippets. Names shown are representative; see the header list above for the full inventory.

### Containers and Views

- Sequence and associative containers (`fl/stl/`): `vector.h`, `deque.h`, `queue.h`, `priority_queue.h`, `set.h`, `map.h`, `unordered_map.h`, `unordered_set.h`
- Non‑owning views (`fl/stl/`): `span.h`, `range_access.h`

Why: Embedded‑aware containers with predictable behavior across platforms. Prefer passing `fl::span<T>` to functions.

```cpp
#include "fl/stl/vector.h"
#include "fl/stl/span.h"

size_t count_nonzero(fl::span<const uint8_t> bytes) {
    size_t count = 0;
    for (uint8_t b : bytes) { if (b != 0) { ++count; } }
    return count;
}
```

### Strings and Streams

- Text types and streaming (`fl/stl/`): `string.h`, `ostream.h`, `istream.h`, `strstream.h`, `stdio.h`

Why: Consistent string/stream facilities without pulling in the standard streams.

```cpp
#include "fl/stl/string.h"
#include "fl/stl/strstream.h"

fl::string greet(const fl::string& name) {
    fl::sstream ss;
    ss << "Hello, " << name << "!";
    return ss.str();
}
```

### Memory and Ownership

- Smart pointers and utilities (`fl/stl/`): `unique_ptr.h`, `shared_ptr.h`, `weak_ptr.h`, `scoped_ptr.h`, `allocator.h`, `memory.h`

Why: RAII ownership with explicit semantics. Prefer `fl::make_shared<T>()`/`fl::make_unique<T>()` patterns where available, or direct constructors provided by these headers.

```cpp
#include "fl/stl/shared_ptr.h"

struct Widget { int value; };

void ownership_example() {
    auto w = fl::make_shared<Widget>();
    w->value = 123;
    auto w2 = w; // shared ownership
}
```

#### Large scratch buffers: `fl::scratch<T>` (`fl/stl/scratch.h`)

Use `fl::scratch<T>` instead of a plain local for a multi-hundred-byte working set (edge tables, accumulators) in code that can run on a small-stack target (`FL_PLATFORM_HAS_SMALL_STACK`). Keep small locals as plain locals.

```cpp
#include "fl/stl/scratch.h"

struct Frame { fl::i32 acc[64]; fl::u8 edges[32]; };  // trivially destructible

void render() {
    fl::scratch<Frame> f;
    if (!f) return;   // side stack exhausted: skip the work
    f->acc[0] = 0;
}
```

- `FL_SCRATCH_STACK_BYTES == 0` (default except ESP8266): `T` is an ordinary member, so this is a stack local with zero overhead and `f` is always true.
- `FL_SCRATCH_STACK_BYTES == N`: `T` comes from one fixed N-byte static "side stack" (LIFO bump allocator). Peak RAM is the deepest nesting of live scratches, not one buffer per template instantiation as with function `static`s. It never grows; when full, `f` is false. `fl::scratch_high_water()` reports the peak. ESP8266 defaults to 4608 B on single-threaded builds (its `loop()` stack is a fixed 4 KB) and to 0 when `FASTLED_MULTITHREADED` is set; other small-stack targets (AVR, LPC804, Teensy LC, nRF51, STM32G03x, low-density STM32F1) default to 0 because their stack and `.bss` share one SRAM, so an arena would only make a transient frame permanent; they opt in with `-DFL_SCRATCH_STACK_BYTES=N` (sizing guide in `fl/stl/scratch.h`). When nothing uses `fl::scratch`, `--gc-sections` drops the arena. The `drawPolygon` kernels lease their working sets this way when they fit the arena (`fl/gfx/poly_scratch.h`), and a large enough arena raises their default tier to 32/64 on small-stack targets.
- Measured on AVR (avr-gcc 7.3 `-Os`, gc-sections), 989 B scratch: +46 B flash and the arena in `.bss`, and the function frame drops from 993 B to 2 B of stack. Unused, the arena costs nothing.
- Scoped use only (not copyable/movable, LIFO release). `T` must be trivially destructible. Not ISR-safe or thread-safe: never use it from an interrupt. A non-zero capacity is a compile error on `FASTLED_MULTITHREADED` builds unless `FL_SCRATCH_ALLOW_MULTITHREADED=1`. Set the capacity build-wide with `-D`, never with a `#define` in one file.
- Shrink or restructure before reaching for `fl::scratch`: on AVR the arena is 0 B by default, so it moves nothing there. To find large frames, run the AVR `-fstack-usage` inventory in `agents/docs/binary-size-reference.md` ("Stack inventory").

### Functional Utilities

- Callables and lists: `fl/stl/function.h`, `fl/stl/functional.h`

Why: Store callbacks and multicast them safely.

```cpp
#include "fl/stl/function.h"

void on_event(int code) { /* ... */ }

void register_handlers() {
    fl::function_list<void(int)> handlers;
    handlers.add(on_event);
    handlers(200); // invoke all
}
```

### Concurrency and Async

- Threads and synchronization: `fl/stl/thread.h`, `fl/stl/mutex.h`, `fl/stl/thread_local.h`
- Async primitives: `fl/task/promise.h`, `fl/task/promise_result.h`, `fl/task/task.h`
- Interrupt service routines: `fl/stl/isr.h`

Why: Lightweight foundations for parallel work or async orchestration where supported.

```cpp
#include "fl/task/promise.h"

fl::task::Promise<int> compute_async(); // returns a moveable wrapper around a future-like result
```

### Interrupt Service Routines (ISR)

- Cross-platform ISR API: `fl/stl/isr.h`

Why: Unified interrupt handling across ESP32, Teensy, AVR, STM32, and other platforms. Provides timer-based and GPIO-based interrupt attachment with consistent configuration and lifecycle management.

**Key features:**
- Timer-based interrupts with configurable frequencies (platform-dependent range)
- GPIO-based external interrupts with edge/level triggering
- Priority control and platform-specific flags
- Enable/disable without detachment
- User data context passing
- Platform capabilities query (frequency ranges, priority levels)

**Platform support** (query `get_max_timer_frequency()` and `get_max_priority()` at runtime):
- ESP32 (Xtensa/RISC-V): hardware timers, 1 Hz - 40 MHz, priorities up to 5 or 7 depending on chip
- Teensy: IntervalTimer, up to 150 kHz
- AVR: Timer1, up to `F_CPU / 64`, no priority levels
- STM32: hardware timers with NVIC priorities
- RP2040/RP2350, nRF52, SAMD: see `src/platforms/arm/*/isr_*.hpp`
- Stub: software simulation for testing

Basic timer interrupt example:

```cpp
#include "fl/stl/isr.h"
#include "fl/log/log.h"  // FL_DBG, FL_WARN

// Counter updated from ISR (use atomic or volatile for shared state)
static volatile uint32_t tick_count = 0;

// ISR handler - must be fast
static void my_timer_isr(void* user_data) {
    tick_count++;
}

void setup() {
    // Configure a 1 kHz (1000 Hz) timer interrupt
    fl::isr::config config;
    config.handler = my_timer_isr;
    config.user_data = nullptr;
    config.frequency_hz = 1000;  // 1 kHz
    config.priority = fl::isr::ISR_PRIORITY_MEDIUM;

    fl::isr::handle handle;
    int result = fl::isr::attach_timer_handler(config, &handle);

    if (result == 0) {
        // ISR is now active
        FL_DBG("Timer ISR attached successfully");
    } else {
        FL_WARN("Failed to attach ISR: " << fl::isr::get_error_string(result));
    }
}
```

Advanced example with user data and enable/disable:

```cpp
#include "fl/stl/isr.h"
#include "fl/log/log.h"  // FL_DBG, FL_WARN

struct ISRContext {
    volatile uint32_t count;
    volatile uint32_t max_count;
};

static void counting_isr(void* user_data) {
    ISRContext* ctx = static_cast<ISRContext*>(user_data);
    if (ctx->count < ctx->max_count) {
        ctx->count++;
    }
}

void example_with_control() {
    ISRContext ctx = { 0, 1000 };

    // Configure 10 kHz timer with user context
    fl::isr::config config;
    config.handler = counting_isr;
    config.user_data = &ctx;
    config.frequency_hz = 10000;  // 10 kHz
    config.priority = fl::isr::ISR_PRIORITY_HIGH;

    fl::isr::handle handle;
    if (fl::isr::attach_timer_handler(config, &handle) == 0) {
        // Run for a while
        delay(100);

        // Temporarily disable ISR
        fl::isr::disable_handler(handle);
        FL_DBG("ISR disabled, count: " << ctx.count);

        delay(100);

        // Re-enable ISR
        fl::isr::enable_handler(handle);
        FL_DBG("ISR re-enabled");

        delay(100);

        // Clean up when done
        fl::isr::detach_handler(handle);
        FL_DBG("Final count: " << ctx.count);
    }
}
```

GPIO interrupt example:

```cpp
#include "fl/stl/isr.h"
#include "fl/log/log.h"  // FL_DBG, FL_WARN

static void button_isr(void* user_data) {
    // Handle button press (keep this fast!)
    FL_DBG("Button pressed!");
}

void setup_gpio_interrupt() {
    fl::isr::config config;
    config.handler = button_isr;
    config.user_data = nullptr;
    config.priority = fl::isr::ISR_PRIORITY_MEDIUM;
    config.flags = fl::isr::ISR_FLAG_EDGE_RISING;  // Trigger on rising edge

    fl::isr::handle handle;
    uint8_t button_pin = 2;  // GPIO pin number

    if (fl::isr::attach_external_handler(button_pin, config, &handle) == 0) {
        FL_DBG("Button ISR attached to pin " << button_pin);
    }
}
```

Platform capability queries:

```cpp
#include "fl/stl/isr.h"
#include "fl/log/log.h"  // FL_DBG, FL_WARN

void print_platform_info() {
    FL_DBG("Platform: " << fl::isr::get_platform_name());
    FL_DBG("Max timer frequency: " << fl::isr::get_max_timer_frequency() << " Hz");
    FL_DBG("Min timer frequency: " << fl::isr::get_min_timer_frequency() << " Hz");
    FL_DBG("Max priority: " << fl::isr::get_max_priority());

    if (fl::isr::requires_assembly_handler(fl::isr::ISR_PRIORITY_MAX)) {
        FL_DBG("Maximum priority requires assembly handler");
    }
}
```

**Important ISR handler requirements:**
- Must execute quickly (typically <10μs)
- No blocking operations (no delay, sleep, or waiting for locks)
- No dynamic memory allocation (malloc/free)
- On ESP32: set `ISR_FLAG_IRAM_SAFE` only if the handler and everything it calls or reads is in RAM (`IRAM_ATTR`, `DRAM_ATTR`); otherwise a flash write during the interrupt crashes
- Use atomic types or proper synchronization for shared state
- Platform-specific restrictions may apply (see `fl/stl/isr/constants.h` for details)

**Priority guidelines:**
- `ISR_PRIORITY_LOW` (1): Non-critical background tasks
- `ISR_PRIORITY_MEDIUM` (2): Normal LED timing operations
- `ISR_PRIORITY_HIGH` (3): Critical timing-sensitive operations (recommended max)
- `ISR_PRIORITY_CRITICAL` (4+): Experimental, may require assembly on some platforms

See `src/fl/stl/isr/handler.h` and `src/fl/stl/isr/constants.h` for complete API documentation and platform-specific configuration flags.

### Category-Based Logging

- Category logging system: `fl/log/log.h`

**What it is:** A compile-time selective logging system that enables detailed diagnostics for specific subsystems (SPI, RMT, PARLIO, audio, interrupts, FlexIO, ObjectFLED) with **zero overhead when disabled**. Unlike `FL_DBG` (general-purpose), category logging enables only the categories you need.

**Key features:**
- **Compile-time control**: Enable/disable categories via preprocessor defines (`-DFASTLED_LOG_<CATEGORY>_ENABLED`; `FL_LOG_<CATEGORY>_ENABLED` also works)
- **Zero overhead disabled**: Disabled categories compile to nothing (~0 bytes, ~0 cycles)
- **Stream formatting**: Same syntax as `FL_WARN`: `FL_LOG_SPI("msg: " << value)`
- **No runtime state**: Clean, stateless implementation with zero memory overhead
- **Platform-aware**: Uses `FL_WARN` internally, respects platform constraints and memory limits

**Available categories:**

Hardware interfaces:
- `FL_LOG_SPI` - Serial Peripheral Interface operations
- `FL_LOG_RMT` - ESP32 RMT peripheral
- `FL_LOG_PARLIO` - ESP32-P4 parallel I/O
- `FL_LOG_FLEXIO` - Teensy 4.x FlexIO peripheral
- `FL_LOG_OBJECTFLED` - Teensy 4.x ObjectFLED DMA

Other:
- `FL_LOG_AUDIO` - Audio pipeline
- `FL_LOG_INTERRUPT` - Interrupt handling

**Comparison with alternatives:**

| Feature | `FL_DBG` | `FL_WARN` | `FL_LOG_*` |
|---------|----------|-----------|-----------|
| Purpose | General debug | Critical warnings | Category diagnostics |
| Selective enable | No (all-or-nothing) | No | Yes (per-category) |
| Default state | Memory-dependent | Memory-dependent | Disabled |
| Memory | ~5KB | Variable | 0 bytes |
| Control mechanism | Compile-time | N/A | Compile-time only |

**How to enable logging:**

Add to your build flags:

```ini
# Enable SPI logging code
build_flags = -DFASTLED_LOG_SPI_ENABLED

# Enable multiple categories
build_flags =
    -DFASTLED_LOG_SPI_ENABLED
    -DFASTLED_LOG_RMT_ENABLED
    -DFASTLED_LOG_AUDIO_ENABLED
```

**Logging in your code:**

```cpp
#include "fl/log/log.h"

void myCustomDriver::initialize(uint32_t freq_hz) {
    FL_LOG_SPI("SPI initialized");
    FL_LOG_SPI("  Frequency: " << freq_hz << " Hz");
    FL_LOG_SPI("  Buffer size: " << mBufferSize << " bytes");
}

void myCustomDriver::transmit(fl::span<const uint8_t> data) {
    FL_LOG_SPI("Transmitting " << data.size() << " bytes");
}
```

**Implementation details:**
- Pure compile-time control via preprocessor
- Zero-overhead disabled logs: arguments are not emitted; the optimizer removes the statement
- Enabled logs: Direct output to `FL_WARN`
- No runtime state, no memory overhead, no performance cost
- Users can implement their own runtime control if needed via wrapper functions

### Math, Random, and DSP

- Core math and helpers: `fl/math/math.h`, `fl/math/sin32.h`, `fl/math/random.h`
- Color math: `fl/gfx/gradient.h`, `colorutils.h`, `colorutils_misc.h`, `hsv.h`, `hsv16.h`, `fill.h`
- FFT and analysis: `fl/audio/fft/fft.h`

Why: Efficient numeric operations for LED effects, audio reactivity, and transforms.

```cpp
#include "fl/gfx/colorutils.h"

uint8_t apply_gamma(uint8_t v) {
    return fl::applyGamma_video(v, 2.2f);
}
```

### Geometry and Grids

- Basic geometry: `fl/math/geometry.h`
- Grid traversal and simplification: `fl/math/grid.h`, `fl/math/traverse_grid.h`, `fl/math/line_simplification.h`

Why: Building blocks for 2D/3D layouts and path operations.

### Graphics, Rasterization, and Resampling

- Raster and buffers: `fl/gfx/raster.h`, `raster_sparse.h`, `rectangular_draw_buffer.h`
- Screen mapping and tiling: `fl/math/screenmap.h`, `fl/gfx/tile2x2.h`, `fl/math/xmap.h`, `fl/math/xymap.h`
- Paths and renderers: `fl/gfx/xypath.h`, `xypath_impls.h`, `xypath_renderer.h`, `fl/math/traverse_grid.h`
- Resampling and effects: `fl/gfx/downscale.h`, `fl/gfx/upscale.h`, `fl/math/supersample.h`

Why: Efficient frame manipulation for LED matrices and coordinate spaces.

```cpp
#include "fl/gfx/downscale.h"

// fl::downscale(src, srcXY, dst, dstXY);  // CRGB buffers plus their XYMaps
```

#### Graphics Deep Dive

This section explains how the major graphics utilities fit together and how to use them effectively for high‑quality, high‑performance rendering on LED strips, matrices, and complex shapes.

- **Wave simulation (1D/2D)**
  - Headers: `fl/math/wave/wave_simulation.h`, `wave_simulation_real.h`
  - Concepts:
    - Super‑sampling for quality: choose `SuperSample` factors to run an internal high‑resolution simulation and downsample for display.
    - Consistent speed at higher quality: call `setExtraFrames(u8)` to update the simulation multiple times per frame to maintain perceived speed when super‑sampling.
    - Output accessors: `getf`, `geti16`, `getu8` return float/fixed/byte values; 2D version offers cylindrical wrapping via `setXCylindrical(true)`.
  - Tips for “faster” updates:
    - Use `setExtraFrames()` to advance multiple internal steps per visual frame without changing your outer timing.
    - Prefer `getu8(...)` when feeding color functions or gradients on constrained devices.

- **fl::Leds – array and mapped matrix**
  - Header: `fl/gfx/leds.h`; mapping: `fl/math/xymap.h`
  - `fl::Leds` wraps a `CRGB*` so you can treat it as:
    - A plain `CRGB*` via implicit conversion for classic FastLED APIs.
    - A 2D surface via `operator()(x, y)` that respects an `XYMap` (serpentine, line‑by‑line, LUT, or custom function).
  - Construction:
    - `Leds(CRGB* leds, u16 width, u16 height)` for quick serpentine/rectangular usage.
    - `Leds(CRGB* leds, const XYMap& xymap)` for full control (serpentine, rectangular, user function, or LUT).
  - Access and safety:
    - `at(x, y)`/`operator()(x, y)` map to the correct LED index; out‑of‑bounds is safe and returns a sentinel.
    - `operator[]` exposes row‑major access when the map is serpentine or line‑by‑line.

- **Matrix mapping (XYMap)**
  - Header: `fl/math/xymap.h`
  - Create maps for common layouts:
    - `XYMap::constructSerpentine(w, h)` for typical pre‑wired panels.
    - `XYMap::constructRectangularGrid(w, h)` for row‑major matrices.
    - `XYMap::constructWithUserFunction(w, h, XYFunction)` for custom wiring.
    - `XYMap::constructWithLookUpTable(...)` for arbitrary wiring via LUT.
  - Utilities:
    - `mapToIndex(x, y)` maps coordinates to strip index.
    - `has(x, y)` tests bounds; `toScreenMap()` converts to a float UI mapping.

- **XY paths and path rendering (xypath)**
  - Headers: `fl/gfx/xypath.h`, `xypath_impls.h`, `xypath_renderer.h`, helpers in `fl/gfx/tile2x2.h`, `fl/math/transform.h`.
  - Purpose: parameterized paths in 
    \([0,1] \to (x,y)\) for drawing lines/curves/shapes with subpixel precision.
  - Ready‑made paths: point, line, circle, heart, Archimedean spiral, rose curves, phyllotaxis, Gielis superformula, and Catmull‑Rom splines with editable control points.
  - Rendering:
    - Subpixel sampling via `Tile2x2_u8` enables high quality on low‑res matrices.
    - Use `XYPath::drawColor` or `drawGradient` to rasterize into an `fl::Leds` surface.
    - `XYPath::rasterize` writes into a sparse raster for advanced composition.
  - Transforms and bounds:
    - `setDrawBounds(w, h)` and `setTransform(TransformFloat)` control framing and animation transforms.

- **Subpixel “splat” rendering (Tile2x2)**
  - Header: `fl/gfx/tile2x2.h`
  - Concept: represent a subpixel footprint as a 2×2 tile of coverage values (u8 alphas). When a subpixel position moves between LEDs, neighboring LEDs get proportional contributions.
  - Use cases:
    - `Tile2x2_u8::draw(color, xymap, out)` to composite with color per‑pixel.
    - Custom blending: `tile.draw(xymap, visitor)` to apply your own alpha/compositing.
    - Wrapped tiles: `Tile2x2_u8_wrap` supports cylindrical wrap with interpolation for continuous effects.

- **Downscale**
  - Header: `fl/gfx/downscale.h`
  - Purpose: resample from a higher‑resolution buffer to a smaller target, preserving features.
  - APIs:
    - `downscale(src, srcXY, dst, dstXY)` general case.
    - `downscaleHalf(...)` optimized 2× reduction (square or mapped) used automatically when sizes match.

- **Upscale**
  - Header: `fl/gfx/upscale.h`
  - Purpose: bilinear upsampling from a low‑res buffer to a larger target.
  - APIs:
    - `upscale(input, output, inW, inH, xyMap)` auto‑selects optimized paths.
    - `upscaleRectangular` and `upscaleRectangularPowerOf2` bypass XY mapping for straight row‑major layouts.
    - Float reference versions exist for validation.

- **Corkscrew (cylindrical projection)**
  - Header: `fl/gfx/corkscrew.h`
  - Goal: draw into a rectangular buffer and project onto a tightly wrapped helical/cylindrical LED layout.
  - Construction:
    - `fl::Corkscrew(totalTurns, numLeds, invert = false, gap = fl::Gap())` owns its pixel buffer.
    - `fl::Corkscrew(totalTurns, fl::span<CRGB> dstPixels, ...)` writes into your LED array. The array must outlive the `Corkscrew`.
    - `cylinderWidth()` / `cylinderHeight()` give the rectangle dimensions.
  - Mapping and iteration:
    - `at_exact(i)` returns the position for LED i; `at_wrap(float)` returns a wrapped `Tile2x2_u8_wrap` footprint for subpixel‑accurate sampling.
    - `toScreenMap(diameter)` produces a `ScreenMap` for UI overlays or browser visualization.
  - Rectangular buffer integration:
    - `surface()` returns the lazily created `fl::Grid<CRGB>` to draw on; `fillInputSurface(color)` and `clear()` manage it.
    - `draw(use_multi_sampling = true)` projects the surface onto the LED pixels; `data()` / `rawData()` expose them.

  - Examples

    1) Manual per‑frame draw (push every frame)

    ```cpp
    #include <FastLED.h>
    #include "fl/gfx/corkscrew.h"
    #include "fl/math/grid.h"

    // Your physical LED buffer
    constexpr uint16_t NUM_LEDS = 144;
    CRGB leds[NUM_LEDS];

    // 19 turns; projects straight into `leds`
    fl::Corkscrew cork(19.0f, fl::span<CRGB>(leds, NUM_LEDS));

    void draw_pattern(uint32_t t_ms) {
        // Time-animated gradient on the unwrapped cylinder
        fl::Grid<CRGB>& rect = cork.surface();
        const uint16_t W = cork.cylinderWidth();
        const uint16_t H = cork.cylinderHeight();
        for (uint16_t y = 0; y < H; ++y) {
            for (uint16_t x = 0; x < W; ++x) {
                uint8_t hue = uint8_t((x * 255u) / (W ? W : 1)) + uint8_t((t_ms / 10) & 0xFF);
                rect(x, y) = CHSV(hue, 255, 255);
            }
        }
    }

    void setup() {
        FastLED.addLeds<WS2812B, 5, GRB>(leds, NUM_LEDS);
    }

    void loop() {
        draw_pattern(fl::millis());
        cork.draw();  // surface -> leds
        FastLED.show();
    }
    ```

    2) Automate with `fl::task::before_frame` (draw right before render)

    Replace `loop()` above with a per-frame task; no direct EngineEvents binding is needed.

    ```cpp
    #include "fl/task/task.h"

    void setup() {
        FastLED.addLeds<WS2812B, 5, GRB>(leds, NUM_LEDS);

        // Runs immediately before each render
        fl::task::before_frame().then([]() {
            draw_pattern(fl::millis());
            cork.draw();
        });
    }

    void loop() {
        FastLED.show();
    }
    ```

    - The manual approach gives explicit control each frame.
    - `fl::task::before_frame()` schedules recurring work just‑in‑time before rendering. Use `fl::task::after_frame()` for recurring post‑render work; keep the returned handle and call `.cancel()` to stop either task.

- **High‑definition HSV16**
  - Headers: `fl/gfx/hsv16.h`, implementation in `hsv16.cpp.hpp`
  - `fl::HSV16` stores 16‑bit H/S/V for high‑precision conversion to `CRGB` without banding; construct from `CRGB` or manually, and convert via `ToRGB()` or implicit cast.
  - Color boost:
    - `HSV16::colorBoost(EaseType saturation_function, EaseType luminance_function)` applies a saturation‑space boost similar to gamma, tuned separately for saturation and luminance to counter LED gamut/compression (e.g., WS2812).

- **Easing functions (accurate 8/16‑bit)**
  - Header: `fl/math/ease.h`
  - Accurate ease‑in/out functions with 8‑ and 16‑bit variants for quad/cubic/sine families, plus dispatchers: `ease8(type, ...)`, `ease16(type, ...)`.
  - Use to shape animation curves, palette traversal, or time alpha outputs.

- **Time alpha**
  - Header: `fl/math/time_alpha.h`
  - Helpers for time‑based interpolation: `time_alpha8/16/f` compute progress in a window `[start, end]`.
  - Stateful helpers:
    - `TimeRamp(rise, latch, fall)` for a full rise‑hold‑fall cycle.
    - `TimeClampedTransition(duration)` for a clamped one‑shot.
  - Use cases: envelope control for brightness, effect blending, or gating simulation energy over time.

### JSON Utilities

- Safe JSON access: `fl/stl/json.h`

Why: Ergonomic, crash‑resistant access with defaulting operator (`|`). Prefer the `fl::json` API for new code.

```cpp
fl::json cfg = fl::json::parse("{\"enabled\":true}");
bool enabled = cfg["enabled"] | false;
```

### I/O and Filesystem

- Basic I/O and streams: `fl/stl/ostream.h`, `istream.h`, `strstream.h`, `stdio.h`
- Filesystem adapters: `fl/system/file_system.h`

Why: Cross‑platform text formatting, buffered I/O, and optional file access on host builds.

### Algorithms and Utilities

- Algorithms (`fl/stl/`): `algorithm.h`, `range_access.h`
- Compile‑time utilities (`fl/stl/`): `type_traits.h`, `tuple.h`, `variant.h`, `optional.h`, `utility.h`, `initializer_list.h`, `int.h`, `stdint.h`
- Platform shims and control: `fl/stl/compiler_control.h`, `fl/stl/assert.h`, `fl/system/trace.h`, `fl/system/export.h`, `fl/system/dll.h`

Why: Familiar patterns with embedded‑appropriate implementations and compiler‑portable controls.

### UI System (JSON UI)

FastLED includes a JSON‑driven UI layer that can expose controls (sliders, buttons, checkboxes, number fields, dropdowns, titles, descriptions, help, audio visualizers) for interactive demos and remote control.

- **Availability by platform**
  - **AVR and other low‑memory chipsets**: disabled by default. The UI is not compiled in on constrained targets.
  - **WASM build**: enabled. The web UI is available and connects to the running sketch. The host stub build also enables it.
  - **Other platforms**: can be enabled if the platform supplies a bridge. See `platforms/ui_defs.h` for the compile‑time gate and platform includes.

- **Key headers and switches**
  - `platforms/ui_defs.h`: controls `FASTLED_USE_JSON_UI` (defaults to 1 on WASM and the host stub, 0 elsewhere).
  - `fl/ui/ui.h`: C++ UI element classes (UISlider, UIButton, UICheckbox, UINumberField, UIDropdown, UITitle, UIDescription, UIHelp, UIAudio, UIGroup).
  - `platforms/shared/ui/json/ui_manager.h`: platform‑agnostic JSON UI manager that integrates with `EngineEvents`.
  - `platforms/shared/ui/json/readme.md`: implementation guide and JSON protocol.

- **Lifecycle and data flow**
  - The UI system uses an update manager (`JsonUiManager`) and is integrated with `EngineEvents`:
    - On frame lifecycle events, new UI elements are exported as JSON; inbound updates are processed after frames.
    - This enables remote control: UI state can be driven locally (browser) or by remote senders issuing JSON updates.
  - Send (sketch → UI): when components are added or changed, `JsonUiManager` emits JSON to the platform bridge.
  - Receive (UI → sketch): the platform calls `JsonUiManager::updateUiComponents(const char*)` with a JSON object; changes are applied on `onEndFrame()`.

- **Registering handlers to send/receive JSON**
  - Platform bridge constructs the manager with a function that forwards JSON to the UI:
    - `JsonUiManager(Callback updateJs)` where `updateJs(const char*)` transports JSON to the front‑end (WASM example uses JS bindings in `src/platforms/wasm/ui.cpp.hpp`).
  - To receive UI updates from the front‑end, call `updateUiComponents(json_str)` on your manager to queue changes; `onEndFrame()` applies them.

- **Sketch‑side usage examples**

  Basic setup with controls and groups:

  ```cpp
  #include <FastLED.h>
  #include "fl/ui/ui.h"

  UISlider brightness("Brightness", 128, 0, 255);
  UICheckbox enabled("Enabled", true);
  UIButton reset("Reset");
  UIDropdown mode("Mode", {fl::string("Rainbow"), fl::string("Waves"), fl::string("Solid")});
  UITitle title("Demo Controls");
  UIDescription desc("Adjust parameters in real time");
  UIHelp help("# Help\nUse the controls to tweak the effect.");

  void setup() {
      // Group controls visually in the UI
      UIGroup group("Main", title, desc, brightness, enabled, mode, reset, help);

      // Callbacks are pumped via EngineEvents; they trigger when values change
      brightness.onChanged([](UISlider& s){ FastLED.setBrightness((uint8_t)s); });
      enabled.onChanged([](UICheckbox& c){ /* toggle effect */ });
      mode.onChanged([](UIDropdown& d){ /* change program by d.as_int() */ });
      reset.onClicked([](){ /* reset animation state */ });
  }
  ```

  Help component (see `examples/UITest/UITest.ino`):
  ```cpp
  UIHelp helpMarkdown(
      R"(# FastLED UI\nThis area supports markdown, code blocks, and links.)");
  helpMarkdown.setGroup("Documentation");
  ```

  Audio input UI (WASM‑enabled platforms):
  ```cpp
  UIAudio audio("Mic");
  void loop() {
      while (audio.hasNext()) {
          auto sample = audio.next();
          // Use sample data for visualizations
      }
      FastLED.show();
  }
  ```

- **Platform bridge: sending and receiving JSON**
  - Sending from sketch to UI: `JsonUiManager` invokes the `updateJs(const char*)` callback with JSON representing either:
    - A JSON array of element definitions (on first export)
    - A JSON object of state updates (on changes)
  - Receiving from UI to sketch: the platform calls
    - `JsonUiManager::updateUiComponents(const char* jsonStr)` where `jsonStr` is a JSON object like:
      `{ "id_123": {"value": 200}, "id_456": {"pressed": true } }`
  - The manager defers application until the end of the current frame via `onEndFrame()` to ensure consistency.

- **WASM specifics**
  - WASM builds provide the web UI and JS glue (see `src/platforms/wasm/ui.cpp.hpp`).
  - Element definitions may be routed directly to the browser UI manager to avoid feedback loops; updates are logged to an inspector, and inbound messages drive `updateUiComponents`.

- **Enabling on other platforms**
  - Call `fl::setJsonUiHandlers(updateJs)` (`platforms/shared/ui/json/ui.h`) with your transport function. The shared code already implements `addJsonUiComponent` / `removeJsonUiComponent`.
  - It returns a function; pass incoming UI JSON from your platform to it.
  - Ensure `EngineEvents` are active so UI updates are exported and applied on frame boundaries.

- Audio adapters and analysis: `fl/audio/audio.h`, `fl/audio/audio_reactive.h`
- Engine hooks: `fl/system/engine_events.h`

Why: Build effects that respond to input signals.

### Miscellaneous and Specialized

- Wave simulation: `fl/math/wave/wave_simulation.h`, `wave_simulation_real.h`
- Screen and LED glue: `fl/gfx/leds.h`, `fl/math/screenmap.h`
- Path/visual experimentation: `fl/gfx/corkscrew.h`

---

## Guidance for New Users

- If you are writing sketches: include `FastLED.h` and follow examples in `examples/`. The `fl::` headers power those features under the hood.
- If you are extending FastLED internals or building advanced effects: prefer `fl::` containers and `fl::span` over STL equivalents to maintain portability.
- Favor smart pointers and moveable wrappers for resource management. Avoid raw pointers and manual `delete`.
- Use `fl::json` for robust JSON handling with safe defaults.

## Guidance for C++ Developers

- Treat `fl::` as an embedded‑friendly STL. Many concepts mirror the standard library but are tuned for constrained targets and consistent compiler support.
- When designing APIs, prefer non‑owning views (`fl::span<T>`) for input parameters and explicit ownership types for storage.
- Use `fl/stl/compiler_control.h` macros for warning control and portability instead of raw pragmas.

---

This README will evolve alongside the codebase. If you are exploring a specific subsystem, start from the relevant headers listed above and follow includes to supporting modules.
