# SPI Hardware Manager Implementation Guide

This guide explains how to implement SPI hardware support for a new platform using FastLED's unified hardware manager pattern.

## Table of Contents

- [Overview](#overview)
- [Architecture](#architecture)
- [Step-by-Step Implementation](#step-by-step-implementation)
- [Feature Flags](#feature-flags)
- [Registration Order](#registration-order)
- [Testing](#testing)
- [Common Pitfalls](#common-pitfalls)

## Overview

FastLED uses a **unified hardware manager pattern** for initializing SPI controllers across all platforms. This pattern:

- Centralizes hardware initialization in a single entry point
- Uses feature flags or platform guards for conditional compilation
- Registers multi-lane controllers widest first
- Follows lazy initialization to avoid static constructor issues
- Provides clean separation between platform detection and implementation

**Key Files Per Platform:**
1. **Manager file**: `spi_hw_manager_<platform>.cpp.hpp` - Contains initialization logic
2. **Dispatch header**: `init_spi_hw.h` - Routes to platform manager
3. **Implementation files**: `spi_hw_N_<platform>.cpp.hpp` - Hardware-specific code

## Architecture

### Dispatch Header Chain

```
platforms/init_spi_hw.h (top-level)
    ↓
platforms/<family>/init_spi_hw.h (family-level: esp, arm, stub)
    ↓
platforms/<family>/<platform>/spi_hw_manager_<platform>.cpp.hpp
```

**Example for ESP32:**
```
platforms/init_spi_hw.h
    → platforms/esp/init_spi_hw.h
        → platforms/esp/32/drivers/spi_hw_manager_esp32.cpp.hpp
```

### Lazy Initialization Flow

```cpp
// User code
SpiHw4::getAll()
    ↓
// First access triggers initialization
fl::platforms::initSpiHardware()
    ↓
// Helper functions, widest first
detail::addSpiHw8IfPossible()
detail::addSpiHw4IfPossible()
detail::addSpiHw2IfPossible()
    ↓
// Register instances (no priority argument)
SpiHw4::registerInstance(instance)
```

## Step-by-Step Implementation

### Step 1: Define Capability Macros

If support differs between chips in the family, define one macro per interface in a capabilities header. STM32 does this in `platforms/arm/stm32/stm32_capabilities.h` (abridged):

```cpp
#if defined(FASTLED_STM32_DMA_STREAM_BASED)  // F2/F4/F7/H7/L4
    #define FL_STM32_HAS_SPI_HW_2
    #define FL_STM32_HAS_SPI_HW_4
    #define FL_STM32_HAS_SPI_HW_8
#endif
```

### Step 2: Create Platform Manager File

Create `platforms/<family>/<platform>/spi_hw_manager_<platform>.cpp.hpp`. The `spi_hw_N_<platform>.cpp.hpp` files that define the classes are included by the platform's `_build.cpp.hpp` **before** the manager, so the manager does not include them itself. Never `#include` an implementation file inside a function body.

```cpp
// spi_hw_manager_<platform>.cpp.hpp
#include "platforms/shared/spi_hw_2.h"
#include "platforms/shared/spi_hw_4.h"
#include "fl/log/log.h"

namespace fl {
namespace detail {

static void addSpiHw4IfPossible() {
#if defined(YOUR_PLATFORM_HAS_SPI_HW_4)
    static auto controller0 = fl::make_shared<SpiHw4Your>(0);
    SpiHw4::registerInstance(controller0);
#endif
}

static void addSpiHw2IfPossible() {
#if defined(YOUR_PLATFORM_HAS_SPI_HW_2)
    static auto controller0 = fl::make_shared<SpiHw2Your>(0);
    SpiHw2::registerInstance(controller0);
#endif
}

}  // namespace detail

namespace platforms {

// Called lazily on first access to SpiHwN::getAll(). Must be idempotent.
void initSpiHardware() {
    static bool initialized = false;
    if (initialized) {
        return;
    }
    initialized = true;

    detail::addSpiHw4IfPossible();  // widest first
    detail::addSpiHw2IfPossible();
}

}  // namespace platforms
}  // namespace fl
```

### Step 3: Create Dispatch Header

Create `platforms/<family>/init_spi_hw.h`:

```cpp
#pragma once

/// @file init_spi_hw.h
/// @brief Platform dispatch header for SPI hardware initialization
///
/// This header routes to the appropriate platform manager based on
/// compile-time platform detection.

#include "platforms/<family>/is_<family>.h"  // Platform detection

#if defined(PLATFORM_SPECIFIC_MACRO)
namespace fl {
namespace platforms {
/// @brief Initialize SPI hardware for this platform
/// @note Implemented in spi_hw_manager_<platform>.cpp.hpp
void initSpiHardware();
}  // namespace platforms
}  // namespace fl
#else
// Fallback to shared no-op implementation
#include "platforms/shared/init_spi_hw.h"
#endif
```

### Step 4: Update Top-Level Dispatch Header

Update `platforms/init_spi_hw.h` to include your platform family:

```cpp
#pragma once

#include "platforms/is_platform.h"

#if defined(FASTLED_TESTING) || defined(FASTLED_STUB_IMPL)
    #include "platforms/stub/init_spi_hw.h"
#elif defined(ESP32)
    #include "platforms/esp/init_spi_hw.h"
#elif defined(FL_IS_ARM)
    #include "platforms/arm/init_spi_hw.h"
// Add your platform family here:
#elif defined(YOUR_PLATFORM_FAMILY)
    #include "platforms/<family>/init_spi_hw.h"
#else
    // Fallback to shared implementation
    #include "platforms/shared/init_spi_hw.h"
#endif
```

### Step 5: Update Shared Registry Files

The shared registry files (`platforms/shared/spi_hw_N.cpp.hpp`) already call `platforms::initSpiHardware()` on first access. No changes needed unless adding a new lane count.

## Feature Flags

### Naming Convention

Existing managers gate each interface with a platform macro, for example `FL_STM32_HAS_SPI_HW_2`, `FL_STM32_HAS_SPI_HW_4` and `FL_STM32_HAS_SPI_HW_8` (defined in `platforms/arm/stm32/stm32_capabilities.h` and tested with `defined()` / `#ifdef`). Managers for platforms with one fixed capability set use the platform guard alone.

## Registration Order

`SpiHwN::registerInstance()` takes only the instance. Each lane count has its own registry, and instances appear in `getAll()` in the order they were registered. By convention the manager calls the widest helper first (16, 8, 4, 2, 1). Managers keep `constexpr int PRIORITY_...` constants as documentation; nothing passes them to the registry.

## Testing

### Checklist

After implementing a platform manager, verify:

- [ ] All expected SPI hardware instances are registered
- [ ] Registration order is widest first
- [ ] Platform guards correctly enable/disable hardware
- [ ] Lazy initialization works (no static constructor issues)
- [ ] Debug output shows correct initialization sequence
- [ ] Unit tests pass for all lane counts

### Verification Commands

```bash
# Run C++ unit tests
bash test --cpp

# Run specific SPI tests
bash test spi

# Compile for target platform
bash compile <platform> --examples Blink

# Check debug output for FL_DBG messages showing initialization
```

## Common Pitfalls

### 1. Including an implementation file inside a function

Implementation files open namespaces and define classes, so they cannot be included in a function body. Include them from the platform's `_build.cpp.hpp`, before the manager.

### 2. Creating instances on every call

```cpp
auto ctrl = fl::make_shared<SpiHw4Your>(0);         // wrong: recreated each call
static auto ctrl = fl::make_shared<SpiHw4Your>(0);  // right
```

### 3. Forgetting to register

Creating an instance does nothing until `SpiHwN::registerInstance(ctrl)` is called.

## Reference Implementations

Study these existing implementations for examples:

| Platform | File | What it registers |
|----------|------|-------------------|
| Stub | `platforms/stub/spi_hw_manager_stub.cpp.hpp` | Mock controllers for host tests |
| RP2040/RP2350 | `platforms/arm/rp/rpcommon/spi_hw_manager_rp.cpp.hpp` | `SpiHw2/4/8` over PIO |
| ESP32 | `platforms/esp/32/drivers/spi_hw_manager_esp32.cpp.hpp` | `SpiHw1` only |
| STM32 | `platforms/arm/stm32/drivers/spi_hw_manager_stm32.cpp.hpp` | `SpiHw2/4/8`, guarded by capability macros (`SpiHw4/8` `begin()` not yet implemented) |

## Additional Resources

- **Main Pattern Documentation:** `platforms/readme.md` (SPI Hardware Manager Pattern section)
- **ESP32 Example:** `platforms/esp/32/README.md`
- **STM32 Example:** `platforms/arm/stm32/README.md`
- **Shared Infrastructure:** `platforms/shared/spi_hw_*.cpp.hpp`
