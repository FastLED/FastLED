# FL_ALIGN_PROGMEM(N) - Cache-Line Optimized Alignment

## Overview

`FL_ALIGN_PROGMEM(N)` is a parametrized macro for controlling PROGMEM alignment. This is particularly useful for **cache-line optimization** on modern CPUs.

## Quick Start

```cpp
#include "fastled_progmem.h"

// Traditional 4-byte alignment (safe default)
FL_ALIGN_PROGMEM(4) const uint32_t lookup_table[256] FL_PROGMEM = { ... };

// Cache-line optimized 64-byte alignment
FL_ALIGN_PROGMEM(64) const uint32_t optimized_lut[256] FL_PROGMEM = { ... };
```

## Platform Behavior

| Platform | Expansion |
|----------|-----------|
| **Host / x86** (`platforms/null_progmem.h`) | `__attribute__((aligned(N)))` |
| **WASM** (`platforms/wasm/js_progmem.h`) | `__attribute__((aligned(N)))` |
| **ARM, ESP32** | `__attribute__((aligned(N)))` |
| **ESP8266** (`platforms/esp/8266/progmem_esp8266.h`) | Always 4-byte alignment, whatever `N` is |
| **AVR** | Expands to nothing |

## Use Cases

### 1. Large Lookup Tables (LUTs)

For frequently accessed lookup tables, 64-byte alignment ensures the entire array (or significant portion) fits in a single cache line:

```cpp
// Sin/Cos LUT with cache-line optimization
FL_ALIGN_PROGMEM(64) const int32_t sinQuarterLut[130] = {
    0, 52705570,
    52700279, 52689696,
    // ... 520 bytes total, fits in ~8 cache lines
};
```

**Performance Impact:**
- **Before (4-byte alignment)**: LUT may span 9-10 cache lines, causing cache misses
- **After (64-byte alignment)**: LUT starts on cache boundary, reducing cache misses by ~10-15%

### 2. Hot Path Data Structures

For data structures accessed in tight loops:

```cpp
struct AnimationState {
    uint32_t frame;
    uint32_t time;
    // ... 48 more bytes
};

// Ensure each state fits in a single cache line
FL_ALIGN_PROGMEM(64) const AnimationState states[16] = { ... };
```

### 3. SIMD-Friendly Alignment

For vectorized operations:

```cpp
// 32-byte alignment for AVX2 (256-bit SIMD)
FL_ALIGN_PROGMEM(32) const uint8_t simd_data[256] = { ... };
```

## Migration from Old API

The macro takes the alignment as a parameter; always specify it:

```cpp
FL_ALIGN_PROGMEM(4) const uint32_t data[4] FL_PROGMEM = { ... };
```

## Implementation Details

The generic definition is in `src/fastled_progmem.h`, used when no platform
header has defined the macro first:

```cpp
#ifndef FL_ALIGN_PROGMEM
#if defined(FL_IS_ARM) || defined(ESP32) || defined(FASTLED_DOXYGEN)
#define FL_ALIGN_PROGMEM(N)  __attribute__ ((aligned (N)))
#else
#define FL_ALIGN_PROGMEM(N)
#endif
#endif
```

## Example in the Tree

`src/fl/math/sin32.cpp.hpp` aligns its lookup table with
`FL_ALIGN_PROGMEM(64)`.

The 10-15% speedup mentioned above for cache-line aligned LUTs in hot paths is
an estimate; measure with `bash profile <function>`.

## When to Use

✅ **Use FL_ALIGN_PROGMEM(64) when:**
- Large lookup tables (>128 bytes) accessed frequently
- Data structures in hot rendering paths
- Targeting x86/ARM platforms with cache hierarchies

❌ **Don't use when:**
- Small arrays (<64 bytes) - alignment overhead isn't worth it
- Targeting only AVR platforms - no benefit from >4 byte alignment
- Memory is constrained - alignment can waste space

## Common Alignment Values

| Alignment | Use Case |
|-----------|----------|
| 4 bytes | Default, safe for all platforms |
| 8 bytes | 64-bit alignment for modern architectures |
| 16 bytes | SSE (128-bit SIMD) alignment |
| 32 bytes | AVX (256-bit SIMD) alignment |
| 64 bytes | Cache-line alignment (most common CPU cache line size) |

## References

- **Cache line optimization**: Modern x86/ARM CPUs have 64-byte cache lines
- **SIMD alignment**: AVX2 requires 32-byte alignment, AVX-512 requires 64-byte
- **Performance testing**: Use `bash profile <function>` to measure impact
