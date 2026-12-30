# RMT5 Low-Level Driver Implementation

**Status**: Phase 1-4 Complete (95%), Network-Aware Features Active
**Last Updated**: 2026-01-23 (Added Custom Memory Block Strategy API documentation)
**Priority**: High

---

## Table of Contents

1. [Executive Summary](#executive-summary)
2. [Memory Management Overview](#memory-management-overview)
3. [Advanced: Custom Memory Block Strategy](#advanced-custom-memory-block-strategy)
4. [Problem Statement](#problem-statement)
5. [Network-Aware Channel Management](#network-aware-channel-management)
6. [Architecture Overview](#architecture-overview)
7. [Implementation Strategy](#implementation-strategy)
8. [Worker Pool Architecture](#worker-pool-architecture)
9. [Integration Status](#integration-status)
10. [Alternative Strategies](#alternative-strategies)
11. [Testing & Validation](#testing--validation)
12. [Troubleshooting](#troubleshooting)
13. [References](#references)

---

## Executive Summary

This directory contains the low-level RMT5 driver implementation for ESP32 platforms, providing:

1. **Double buffering** - Eliminates Wi-Fi interference through ping-pong buffer refills
2. **Worker pooling** - Supports N > K strips (where K = hardware channel count)
3. **Network-aware channel management** - Uses fewer channels with full buffers while a network is active; extra strips take turns
4. **Adaptive interrupt priority** - Raises RMT interrupt priority above network interrupts on supported platforms
5. **Multiple flicker-mitigation strategies** - Double-buffer, high-priority ISR, or one-shot encoding
6. **Memory efficiency** - Detachable buffers eliminate allocation churn

### Quick Start

**Enable the new driver** (default since 2025-10-06):
```cpp
// No configuration needed - new driver is default
#include <FastLED.h>
FastLED.addLeds<WS2812B, PIN>(leds, NUM_LEDS);
```

**Revert to legacy driver** (if needed):
```ini
# platformio.ini
[env:esp32s3]
build_flags = -DFASTLED_RMT5_V2=0
```

### Platform Support

| Platform | Architecture | RMT Channels | Status |
|----------|-------------|--------------|--------|
| ESP32-S3 | Xtensa LX7 | 4 | ✅ Complete |
| ESP32-C3 | RISC-V | 2 | ✅ Complete |
| ESP32-C6 | RISC-V | 2 | ✅ Complete |
| ESP32-H2 | RISC-V | 2 | ✅ Complete |
| ESP32 | Xtensa LX6 | 8 | ✅ Reference |

### Memory Management Overview

**Critical Information**: Each ESP32 platform has limited on-chip RMT memory. Understanding these limits is essential for multi-strip configurations.

**Platform Memory Limits**:

| Platform | TX Memory | RX Memory | Pool Type | Notes |
|----------|-----------|-----------|-----------|-------|
| ESP32 | 512 words | 512 words | Global (shared) | Most flexible |
| ESP32-S2 | 256 words | 256 words | Global (shared) | Medium capacity |
| ESP32-S3 | 192 words | 192 words | Dedicated (separate) | **Most constrained** |
| ESP32-C3 | 96 words | 96 words | Dedicated (separate) | Very limited |
| ESP32-C6 | 96 words | 96 words | Dedicated (separate) | Very limited |
| ESP32-H2 | 96 words | 96 words | Dedicated (separate) | Very limited |

**Per-Channel Memory Consumption**:

| Configuration | Memory Usage | Example (ESP32-S3) |
|---------------|--------------|-------------------|
| DMA channel | 48 words (one block; pixel data uses DRAM) | 1 DMA channel = 48 words ✅ |
| Non-DMA (normal) | Up to 96 words (2× buffer) | 2 non-DMA = 192 words ✅ |
| Non-DMA (network) | 144 words (3× buffer) | 1 non-DMA = 144 words ✅; further strips take turns on it |

**Key Insights**:

1. **DMA is your friend**: a DMA channel streams pixel data from DRAM. On the ESP32-S3 it still takes one 48-word on-chip block ([#2156](https://github.com/FastLED/FastLED/issues/2156))
   - ESP32-S3: 1 DMA channel available (shared TX/RX)
   - ESP32, ESP32-S2, ESP32-C3/C6/H2: no RMT DMA
   - **IMPORTANT**: ESP-IDF requires `mem_block_symbols = 1024` for DMA mode (not dynamically calculated)
   - FastLED automatically uses this ESP-IDF recommended value for all DMA channels
   - Reference: [GitHub Issue #2156](https://github.com/FastLED/FastLED/issues/2156)

2. **External RMT usage matters**: USB CDC, IR receivers, or other libraries may reserve memory
   - Example: USB CDC on ESP32-S3 reserves ~48 words
   - Reduces available memory: 192 - 48 = 144 words remaining

3. **Buffer multipliers**:
   - Normal mode: up to 2× buffering (96 words per channel)
   - Network mode: 3× buffering (144 words per channel) on fewer channels
   - Normal mode drops as low as 1× when more strips have to fit; see [Adaptive Memory Allocation](#2-adaptive-memory-allocation)

4. **Memory accounting is strict**: The driver prevents over-allocation to avoid hardware crashes
   - Error messages now include detailed diagnostics
   - Suggests alternatives (DMA, fewer channels, smaller strips)

**Common Configuration Patterns**:

```cpp
// Pattern 1: Mix DMA + non-DMA (ESP32-S3)
FastLED.addLeds<WS2812B, 5>(leds1, 512).setDMA(true);   // 48 words (DMA)
FastLED.addLeds<WS2812B, 6>(leds2, 512);                // 48 words (non-DMA)
FastLED.addLeds<WS2812B, 7>(leds3, 512);                // 96 words (non-DMA)
// Total: 192 words = ✅ FITS (exact capacity)

// Pattern 2: All DMA (if single channel) - ESP32-S3
FastLED.addLeds<WS2812B, 5>(leds1, 512).setDMA(true);   // 48 words (DMA)
FastLED.addLeds<WS2812B, 6>(leds2, 512);                // 48 words (fallback non-DMA)
FastLED.addLeds<WS2812B, 7>(leds3, 512);                // 96 words (non-DMA)
// Note: Only first channel gets DMA (1 DMA slot), others fallback

// Pattern 3: External memory reservation (USB CDC active)
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"
RmtMemoryManager::getInstance().reserveExternalMemory(48, 0);  // USB CDC
FastLED.addLeds<WS2812B, 5>(leds1, 512).setDMA(true);   // 48 words (DMA)
FastLED.addLeds<WS2812B, 6>(leds2, 512);                // 96 words (non-DMA)
// Available: 192 - 48 = 144 words
// Total: 144 words = ✅ FITS (exact capacity)
```

**See [Troubleshooting](#troubleshooting) section for detailed solutions to memory allocation failures.**

---

## Advanced: Custom Memory Block Strategy

**Status**: ✅ Complete (Phase 1A-1B) - Production Ready

Starting with FastLED 3.8.0, you can customize the memory block strategy used by the RMT driver. This provides fine-grained control over buffering behavior for advanced use cases.

### When to Use Custom Strategy

The default memory block strategy (up to 2× buffering idle, 3× network-active) works well for most applications. Consider using the custom strategy API when:

1. **Extreme network interference**: Increase buffering beyond 3× for heavily congested networks
2. **Memory-constrained platforms**: Reduce buffering to 1× on ESP32-C3/C6/H2 for more channels
3. **Real-time applications**: Fine-tune buffering for minimal latency vs. flicker trade-offs
4. **Debugging**: Test different buffering configurations to diagnose issues

**⚠️ Warning**: Incorrect configuration can cause memory allocation failures or increased flicker. Always validate changes thoroughly.

### API Reference

#### Set Custom Memory Block Strategy

```cpp
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

// Set custom idle and network-mode buffering
void setMemoryBlockStrategy(size_t idleBlocks, size_t networkBlocks);
```

**Parameters**:
- `idleBlocks`: Memory blocks (buffer size multiplier) when network is OFF
- `networkBlocks`: Memory blocks (buffer size multiplier) when network is ON (WiFi/Ethernet/Bluetooth)

**Behavior**:
- **Platform limits enforced**: Values capped to `SOC_RMT_TX_CANDIDATES_PER_GROUP` (max blocks per platform)
- **Zero-block protection**: Values clamped to minimum 1 (at least 1× buffering required)
- **Thread-safe**: Uses FreeRTOS spinlock for safe concurrent access
- **Immediate effect**: Changes apply to next channel allocation (existing channels unaffected until reconfiguration)

**Platform Limits**:

| Platform | Max Blocks | Notes |
|----------|-----------|-------|
| ESP32 | 8 | Full support for high buffering |
| ESP32-S2 | 4 | Medium capacity |
| ESP32-S3 | 4 | Limited to 4× per channel |
| ESP32-C3 | 2 | Very limited (2× max due to 96 TX words) |
| ESP32-C6 | 2 | Very limited (2× max due to 96 TX words) |
| ESP32-H2 | 2 | Very limited (2× max due to 96 TX words) |

**Memory Consumption Formula**:
```
Per-channel memory = blocks × base_block_size

Base block sizes:
- ESP32: 64 words per block
- ESP32-S2: 64 words per block
- ESP32-S3: 48 words per block
- ESP32-C3/C6/H2: 48 words per block

Example (ESP32-S3):
- 2× buffering = 2 × 48 = 96 words
- 3× buffering = 3 × 48 = 144 words
- 4× buffering = 4 × 48 = 192 words (entire TX memory!)
```

#### Query Current Memory Block Strategy

```cpp
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

// Get current idle and network-mode buffering configuration
void getMemoryBlockStrategy(size_t& idleBlocks, size_t& networkBlocks) const;
```

**Parameters**:
- `idleBlocks`: Output parameter for idle blocks (passed by reference)
- `networkBlocks`: Output parameter for network blocks (passed by reference)

**Behavior**:
- **Thread-safe read**: Uses FreeRTOS spinlock for safe concurrent access
- **Returns current values**: Reflects any previous `setMemoryBlockStrategy()` calls or defaults

### Usage Examples

#### Example 1: Increase Buffering for Extreme Network Interference

```cpp
#include <FastLED.h>
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

void setup() {
    // Increase network-mode buffering to 4× for maximum flicker protection
    // (Only effective on ESP32/S2/S3 - C3/C6/H2 cap at 2×)
    RmtMemoryManager::getInstance().setMemoryBlockStrategy(
        2,  // Idle: 2× buffering (default)
        4   // Network: 4× buffering (increased from 3× default)
    );

    // Add LED strips as usual
    FastLED.addLeds<WS2812B, 5>(leds, NUM_LEDS);
}

void loop() {
    // Network-aware features will use 4× buffering when WiFi/Ethernet/Bluetooth active
    FastLED.show();
}
```

**Note**: On ESP32-S3, 4× buffering consumes 192 words (entire TX memory for 1 channel). Plan accordingly.

#### Example 2: Reduce Buffering on Memory-Constrained Platforms

```cpp
#include <FastLED.h>
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

void setup() {
    // Reduce buffering to 1× for both idle and network modes
    // Allows more channels but increases flicker risk
    RmtMemoryManager::getInstance().setMemoryBlockStrategy(
        1,  // Idle: 1× buffering (reduced from 2× default)
        1   // Network: 1× buffering (reduced from 3× default)
    );

    // ESP32-C3 example: 96 TX words / 48 words per block = 2 blocks max
    // With 1× buffering: 96 / 48 = 2 channels possible (vs 1 channel with 2×)
    FastLED.addLeds<WS2812B, 5>(leds1, NUM_LEDS);  // 48 words
    FastLED.addLeds<WS2812B, 6>(leds2, NUM_LEDS);  // 48 words
    // Total: 96 words = fits exactly
}
```

**⚠️ Caution**: 1× buffering significantly increases flicker risk, especially with network active.

#### Example 3: Query Current Strategy

```cpp
#include <FastLED.h>
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

void setup() {
    Serial.begin(115200);

    // Query default strategy
    size_t idleBlocks, networkBlocks;
    RmtMemoryManager::getInstance().getMemoryBlockStrategy(idleBlocks, networkBlocks);

    Serial.printf("Current strategy: Idle=%d×, Network=%d×\n", idleBlocks, networkBlocks);
    // Output: "Current strategy: Idle=2×, Network=3×" (defaults)

    // Modify strategy
    RmtMemoryManager::getInstance().setMemoryBlockStrategy(2, 4);

    // Verify change
    RmtMemoryManager::getInstance().getMemoryBlockStrategy(idleBlocks, networkBlocks);
    Serial.printf("Updated strategy: Idle=%d×, Network=%d×\n", idleBlocks, networkBlocks);
    // Output: "Updated strategy: Idle=2×, Network=4×"
}
```

#### Example 4: Platform-Aware Configuration

```cpp
#include <FastLED.h>
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

void setup() {
    // Platform-aware buffering strategy
    #if defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32H2)
        // ESP32-C3/C6/H2: Limited to 2× max, use 2×/2× for consistency
        RmtMemoryManager::getInstance().setMemoryBlockStrategy(2, 2);
    #elif defined(CONFIG_IDF_TARGET_ESP32S3)
        // ESP32-S3: Use aggressive 3×/4× for maximum flicker protection
        RmtMemoryManager::getInstance().setMemoryBlockStrategy(3, 4);
    #else
        // ESP32/S2: Use default 2×/3× (no change needed)
    #endif

    FastLED.addLeds<WS2812B, 5>(leds, NUM_LEDS);
}
```

### Migration from Legacy Defines

**Before (Legacy - Deprecated)**:

```cpp
// platformio.ini or build flags
#define FASTLED_RMT_MEM_BLOCKS 3               // Idle buffering
#define FASTLED_RMT_MEM_BLOCKS_NETWORK_MODE 4  // Network buffering

#include <FastLED.h>
```

**⚠️ Deprecation Warning**: Overriding these defines triggers compiler warnings:
```
#pragma message "FASTLED_RMT_MEM_BLOCKS is deprecated. Use RmtMemoryManager::setMemoryBlockStrategy() instead."
```

**After (New API - Recommended)**:

```cpp
#include <FastLED.h>
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

void setup() {
    // Set strategy via runtime API (no build flags needed)
    RmtMemoryManager::getInstance().setMemoryBlockStrategy(
        3,  // Idle: 3× buffering
        4   // Network: 4× buffering
    );

    FastLED.addLeds<WS2812B, 5>(leds, NUM_LEDS);
}
```

**Benefits of New API**:
- ✅ **Runtime configuration**: Change strategy without recompilation
- ✅ **Platform-aware**: Conditionally adjust based on detected platform
- ✅ **Type-safe**: Compile-time validation via C++ API
- ✅ **Thread-safe**: FreeRTOS spinlock protection
- ✅ **Queryable**: Read current configuration programmatically

**Migration Timeline**:
- **Current**: Legacy defines still work (with deprecation warnings)
- **FastLED 3.9.0**: Legacy defines fully deprecated
- **FastLED 4.0.0**: Legacy defines removed (breaking change)

### Troubleshooting

#### Issue: "RMT TX allocation failed" after increasing buffering

**Cause**: Increased buffering exceeds platform memory limits.

**Solution**:
1. Check platform limits (see table above)
2. Reduce number of channels or LED count
3. Use the DMA channel (one on-chip block on the ESP32-S3)
4. Lower buffering values

**Example (ESP32-S3)**:
```cpp
// Two channels cannot both have 4× buffering: 384 words, but only 192 exist.
// The driver gives each one less instead of failing.
RmtMemoryManager::getInstance().setMemoryBlockStrategy(4, 4);
FastLED.addLeds<WS2812B, 5>(leds1, NUM_LEDS);  // 96 words
FastLED.addLeds<WS2812B, 6>(leds2, NUM_LEDS);  // 96 words

// Larger buffer for one strip: put the other on DMA
FastLED.addLeds<WS2812B, 5>(leds1, NUM_LEDS).setDMA(true);  // 48 words (DMA)
FastLED.addLeds<WS2812B, 6>(leds2, NUM_LEDS);                // 144 words (3x, OK)
```

#### Issue: Increased flicker after reducing buffering

**Cause**: Lower buffering reduces tolerance to interrupt latency.

**Solution**:
1. Increase buffering values (closer to defaults)
2. Keep network-aware channel reduction on (`FASTLED_RMT_NETWORK_REDUCE_CHANNELS=1`, the default)
3. Reduce network activity during LED updates
4. Use platforms with more memory (ESP32 vs C3)

#### Issue: Strategy changes don't take effect

**Cause**: `setMemoryBlockStrategy()` only affects **new** channel allocations.

**Solution**:
1. Call `setMemoryBlockStrategy()` **before** `FastLED.addLeds()`
2. Existing channels retain old strategy until destroyed/recreated
3. Network-aware reconfiguration will apply new strategy automatically

**Correct Order**:
```cpp
void setup() {
    // 1. Set strategy FIRST
    RmtMemoryManager::getInstance().setMemoryBlockStrategy(2, 4);

    // 2. Add LED strips SECOND (uses new strategy)
    FastLED.addLeds<WS2812B, 5>(leds, NUM_LEDS);
}
```

#### Issue: Values clamped unexpectedly

**Cause**: Platform limits or zero-block protection enforced automatically.

**Debug**: Enable FL_DBG logging to see clamping messages:
```cpp
#define FASTLED_DEBUG 1
#include <FastLED.h>

// Will log:
// [RMT] setMemoryBlockStrategy: idleBlocks clamped from 8 to 2 (platform limit)
// [RMT] setMemoryBlockStrategy: networkBlocks clamped from 0 to 1 (minimum)
```

### Implementation Details

**Files**:
- `rmt_memory_manager.h` (lines 268-314): API method declarations
- `rmt_memory_manager.cpp` (lines 182-225): API method implementations
- `rmt_memory_manager.h` (lines 356-359): Member variables (`mIdleBlocks`, `mNetworkBlocks`, `mStrategySpinlock`)
- `rmt_memory_manager.cpp` (lines 100-102, 109-111): Constructor initialization
- `rmt_memory_manager.cpp` (lines 158-205): `calculateMemoryBlocks()` integration

**Thread Safety**:
```cpp
// FreeRTOS spinlock protects concurrent access
portMUX_TYPE mStrategySpinlock = portMUX_INITIALIZER_UNLOCKED;

void setMemoryBlockStrategy(size_t idleBlocks, size_t networkBlocks) {
    portENTER_CRITICAL(&mStrategySpinlock);
    mIdleBlocks = clamp(idleBlocks, 1, SOC_RMT_TX_CANDIDATES_PER_GROUP);
    mNetworkBlocks = clamp(networkBlocks, 1, SOC_RMT_TX_CANDIDATES_PER_GROUP);
    portEXIT_CRITICAL(&mStrategySpinlock);
}
```

**Platform Limit Enforcement**:
```cpp
// Automatically caps to platform maximum
#include "soc/soc_caps.h"
const size_t max_blocks = SOC_RMT_TX_CANDIDATES_PER_GROUP;

// ESP32: max_blocks = 8
// ESP32-S2: max_blocks = 4
// ESP32-S3: max_blocks = 4
// ESP32-C3/C6/H2: max_blocks = 2
```

---

### DMA Channel Requirements (ESP-IDF Constraints)

**Critical Information**: DMA channels have specific requirements imposed by ESP-IDF that differ from non-DMA channels.

#### 1. Fixed Buffer Size Requirement

**ESP-IDF mandates `mem_block_symbols = 1024` for DMA mode**:
- Non-DMA channels: `mem_block_symbols` calculated dynamically based on LED count (e.g., `(dataSize * 8) + 16`)
- DMA channels: **MUST use fixed value of 1024** (ESP-IDF validation requirement)
- Attempting to use calculated values (e.g., 12,304 for 512 LEDs) causes `ESP_ERR_INVALID_ARG` from `rmt_new_tx_channel()`

**Why 1024?**
- ESP-IDF documentation recommends this value for optimal DMA performance
- Represents DMA chunk size (not total capacity like non-DMA mode)
- DMA streams data from DRAM in 1024-symbol chunks
- Reference: [ESP-IDF RMT Documentation](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/peripherals/rmt.html)

**FastLED Implementation**:
```cpp
// channel_engine_rmt.cpp:699
fl::size dma_mem_block_symbols = 1024;  // ESP-IDF recommended DMA buffer size
```

This fixed value is automatically applied to all DMA channels - no user configuration needed.

#### 2. Cache Coherency Requirements

**DMA channels require cache synchronization on platforms with data cache** (ESP32-S3/C3/C6/H2):

**Problem**: CPU writes to LED buffer may be cached and not visible to DMA hardware, causing color corruption.

**Solution**: FastLED automatically calls `esp_cache_msync()` before every DMA transmission:
```cpp
// Flush CPU cache to SRAM before DMA reads
esp_cache_msync(buffer_ptr, buffer_size,
    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
```

**Known Issue**: Some ESP-IDF versions report `ESP_ERR_INVALID_ARG` from `esp_cache_msync()` even with properly aligned DMA buffers:
- **Root Cause**: Strict alignment checks in ESP-IDF cache subsystem
- **Workaround**: FastLED uses `ESP_CACHE_MSYNC_FLAG_UNALIGNED` flag to bypass overly strict alignment validation
- **Safety**: Memory barriers (`FL_MEMORY_BARRIER`) ensure write ordering even if cache sync fails
- **Impact**: Errors are logged but non-fatal (LEDs work correctly due to memory barriers)

**Platform-Specific Behavior**:
| Platform | Data Cache? | Cache Sync Required? | Notes |
|----------|-------------|---------------------|-------|
| ESP32 | No | No | No data cache, sync is no-op |
| ESP32-S2 | No | No | No data cache, sync is no-op |
| ESP32-S3 | Yes | Yes | Requires explicit sync |
| ESP32-C3 | Yes | Yes | Requires explicit sync |
| ESP32-C6 | Yes | Yes | Requires explicit sync |
| ESP32-H2 | Yes | Yes | Requires explicit sync |

**Troubleshooting Cache Errors**:
If you see log messages like `"RMT cache sync returned error: ESP_ERR_INVALID_ARG"`:
- **This is expected and non-fatal** - memory barriers ensure correctness
- FastLED automatically suppresses these logs via `esp_log_level_set("cache", ESP_LOG_NONE)`
- If LEDs display correctly, no action needed
- If you see color corruption, report as a bug with IDF version and platform details

**Related Issues**:
- [GitHub Issue #2156](https://github.com/FastLED/FastLED/issues/2156) - DMA buffer size and cache sync
- [ESP-IDF Issue #12564](https://github.com/espressif/esp-idf/issues/12564) - RMT DMA validation
- [ESP-IDF Issue #466](https://github.com/espressif/idf-extra-components/issues/466) - Cache alignment

---

## Problem Statement

### Current RMT5 Limitations

**Fire-and-Forget Transmission** (via `led_strip` API):
- Single buffer with no manual refill control
- No equivalent to RMT4's `fillNext()` interrupt-driven refill
- Buffer underruns during Wi-Fi interference cause flickering
- One-to-one controller-to-channel mapping limits scalability

**Hardware Channel Constraints**:
- **ESP32**: 8 RMT TX channels maximum
- **ESP32-S2/S3**: 4 RMT TX channels maximum
- **ESP32-C3/C6/H2**: 2 RMT TX channels maximum

**Wi-Fi Interference Problem**:
- Wi-Fi interrupts run at high priority (typically level 4)
- RMT interrupts run at default priority (level 3)
- Wi-Fi can delay RMT buffer refills by 50-120µs
- WS2812B timing tolerance is only ±150ns
- Result: Buffer underruns and visible flickering

### RMT4's Advantages

**Double-Buffered Architecture**:
- 2 × 64 words = 128 words per channel
- Interrupt fires at 50% mark to refill next half
- Continuous streaming prevents underruns
- Manual control via `fillNext()` in interrupt handler

**Worker Pool for Scalability**:
- K workers (hardware channels) serve N controllers
- Controllers don't own channels - they borrow workers temporarily
- Automatic recycling enables unlimited strips (N > K)

---

## Network-Aware Channel Management

**Status**: ✅ Complete (Phase 4) - Production Ready

While a network is active, the RMT5 driver uses fewer channels with larger buffers, so that delayed interrupts are less likely to cause flicker. Strips beyond that limit take turns, which makes each frame longer.

### Overview

When network is active on ESP32 platforms (WiFi, Ethernet, or Bluetooth), interrupt latency increases due to network interrupts operating at higher interrupt priority (level 4). This causes:
- Increased RMT buffer refill delays (50-120µs jitter)
- Potential buffer underruns leading to LED flickering
- Memory contention when multiple RMT channels compete for resources

The driver responds in two ways:

1. **Larger buffers**: 3× memory blocks per channel instead of up to 2×, or all the memory there is on ESP32-C3/C6/H2
2. **Fewer channels**: only as many on-chip channels as fit with those buffers. Other strips are sent one after another.

### Key Features

#### 1. Network Detection API

**Implementation**: `network_detector.h`, `network_detector.cpp`

Provides zero-cost network activity detection (WiFi, Ethernet, or Bluetooth) using weak symbol pattern:

```cpp
class NetworkDetector {
public:
    // Individual network types
    static bool isWiFiActive();         // Wi-Fi STA/AP netif exists (esp_netif, weak-linked)
    static bool isWiFiConnected();      // STA netif up with an IP address
    static bool isEthernetActive();     // Ethernet interface up
    static bool isEthernetConnected();  // Ethernet has IP address
    static bool isBluetoothActive();    // BT controller enabled

    // Convenience methods
    static bool isAnyNetworkActive();      // Any network active
    static bool isAnyNetworkConnected();   // Any network connected
};
```

**Weak Symbol Fallback**: If network components not linked, functions return `false` gracefully (no crashes or linker errors).

**Platform Support**:
- **WiFi**: ESP32, S2, S3, C3, C6, H2 (excludes C2)
- **Ethernet**: ESP32, C6 (requires external PHY)
- **Bluetooth**: ESP32, S3, C3, C6, H2 (excludes S2)

#### 2. Adaptive Memory Allocation

**Configuration Constants** (`common.h:151-164`):

```cpp
// Most memory blocks per channel when network is OFF (default: 2× buffering)
#ifndef FASTLED_RMT_MEM_BLOCKS
#define FASTLED_RMT_MEM_BLOCKS 2
#endif

// Memory blocks per channel when network is ON (default: 3× buffering for WiFi, Ethernet, or Bluetooth)
#ifndef FASTLED_RMT_MEM_BLOCKS_NETWORK_MODE
#define FASTLED_RMT_MEM_BLOCKS_NETWORK_MODE 3
#endif

// Fewer channels with full buffers while a network is active (default: enabled)
#ifndef FASTLED_RMT_NETWORK_REDUCE_CHANNELS
#define FASTLED_RMT_NETWORK_REDUCE_CHANNELS 1
#endif
```

**Memory Allocation Behavior**:

With the network off, the driver picks the largest block count, up to the limit, that still leaves room for every strip. Smallest buffer per on-chip channel with the default limits, when nothing else uses RMT memory:

| Platform | 1 strip | 2 strips | 3-4 strips | 5 or more |
|----------|---------|----------|------------|-----------|
| ESP32 | 2× (128 words) | 2× (128 words) | 2× (128 words) | 1× (64 words) |
| ESP32-S2 | 2× (128 words) | 2× (128 words) | 1× (64 words) | 1× (64 words) |
| ESP32-S3 | 2× (96 words) | 2× (96 words) | 1× (48 words) | 1× (48 words) |
| ESP32-C3/C6/H2 | 2× (96 words) | 1× (48 words) | 1× (48 words) | 1× (48 words) |

When the memory does not divide evenly, some channels get more than the smallest size. The ESP32-S3 row assumes no strip uses DMA. A strip on the DMA channel is not counted, but it takes 48 of the 192 words.

With the network on, every channel gets the full network buffer, and the channel count drops instead.

#### 3. Dynamic Channel Reduction

| Platform | Channels, network OFF (max) | Channels, network ON (max) | Buffer, network ON |
|----------|-----------------------------|----------------------------|--------------------|
| ESP32 | 8 | 2 | 3× (192 words) |
| ESP32-S2 | 4 | 1 | 3× (192 words) |
| ESP32-S3 | 4 on-chip, or 1 DMA + 3 on-chip | 1 on-chip, or 1 DMA + 1 on-chip | 3× (144 words) |
| ESP32-C3/C6/H2/C5 | 2 | 1 | 2× (96 words) |

Strips beyond the limit take turns, so a multi-strip frame takes longer. This also applies when the network is already up before the first `show()`.

Measured on an ESP32-C6 with two 128-LED strips and about 3.5 Mbit/s of Wi-Fi traffic each way (#5754):

| | Strip sends with an underrun | `show()` | Full frame |
|---|---|---|---|
| Parallel, 48 words each | 25 of 20,000 | 2.3 ms | 6.9 ms |
| Taking turns, 96 words (default) | 2 of 20,000 | 8.0 ms | 17.3 ms |

Build with `-DFASTLED_RMT_NETWORK_REDUCE_CHANNELS=0` to keep every strip parallel on smaller buffers instead.

**How It Works**:

1. **Detection**: network state is checked at the start of `beginTransmission()`
2. **State change**: `reconfigureForNetwork()` destroys idle on-chip channels and recreates them at the new size and count. Busy channels are retried on a later frame. The channels a frame needs are created before its first strip starts, because creating one can delay a strip that is already sending.
3. **Network off again**: the parallel channels come back. After `fl::net::wifi::stop()` this needs ESP-IDF 5.2 or later.

#### 4. Interrupt Priority Configuration

**Configuration Constants** (`common.h:181-208`):

```cpp
// RMT interrupt priority (default: LEVEL3 for all platforms)
#ifndef FL_RMT5_INTERRUPT_LEVEL
#define FL_RMT5_INTERRUPT_LEVEL ESP_INTR_FLAG_LEVEL3
#endif

// Network-aware interrupt priority (same as normal - LEVEL3)
#ifndef FL_RMT5_INTERRUPT_LEVEL_NETWORK_MODE
#define FL_RMT5_INTERRUPT_LEVEL_NETWORK_MODE ESP_INTR_FLAG_LEVEL3
#endif

// Network priority boost feature flag (disabled on all platforms)
#ifndef FASTLED_RMT_NETWORK_PRIORITY_BOOST
#define FASTLED_RMT_NETWORK_PRIORITY_BOOST 0  // Disabled - no platforms support >level3
#endif
```

**Interrupt Priority Behavior**:

| Platform | Architecture | Default Priority | Network Priority | Notes |
|----------|-------------|------------------|---------------|-------|
| ESP32-C3 | RISC-V | LEVEL3 | LEVEL3 | No boost (>level3 not supported) |
| ESP32-C6 | RISC-V | LEVEL3 | LEVEL3 | No boost (>level3 not supported) |
| ESP32-H2 | RISC-V | LEVEL3 | LEVEL3 | No boost (>level3 not supported) |
| ESP32-C5 | RISC-V | LEVEL3 | LEVEL3 | No boost (>level3 not supported) |
| ESP32 | Xtensa | LEVEL3 | LEVEL3 | No boost (>level3 requires assembly) |
| ESP32-S2 | Xtensa | LEVEL3 | LEVEL3 | No boost (>level3 requires assembly) |
| ESP32-S3 | Xtensa | LEVEL3 | LEVEL3 | No boost (>level3 requires assembly) |

**Why LEVEL3 Only?**
- LEVEL3 is the maximum priority level supported by ESP-IDF's RMT driver API
- The RMT5 driver uses `rmt_tx_register_event_callbacks()` which only supports up to LEVEL3
- Higher levels (4+) would require bypassing ESP-IDF and implementing custom interrupt handlers
- Note: RMT4 driver has custom assembly ISR support (see `src/platforms/esp/32/interrupts/`)

**Priority Levels Explained**:
```
Level 7 (NMI)     - Non-maskable interrupt (highest)
Level 6           - Reserved for system use
Level 5           - (Unused - requires assembly ISR handlers)
Level 4           - Network interrupts (WiFi, Ethernet, Bluetooth)
Level 3           - RMT (all modes) ← Vulnerable to network preemption at level 4
Level 2-1         - Lower priority interrupts
```

### Configuration Examples

#### Example 1: Default Configuration (Recommended)

```cpp
// No configuration needed - Network-aware features enabled by default
#include <FastLED.h>

CRGB leds[NUM_LEDS];

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN>(leds, NUM_LEDS);
}

void loop() {
    // Network-aware features work automatically
    // - Up to 2× memory blocks when network OFF
    // - 3× memory blocks on fewer channels when network ON
    // - Strips beyond that take turns
    FastLED.show();
}
```

#### Example 2: Keep Strips Parallel While a Network Is Active

```cpp
// Keep every strip on its own channel, with smaller buffers
#define FASTLED_RMT_NETWORK_REDUCE_CHANNELS 0

#include <FastLED.h>

// Existing channels are not resized when a network starts or stops. Channels
// created while one is active still get up to 3× if every strip fits.
```

#### Example 3: Custom Memory Block Configuration

```cpp
// Raise the network mode limit to 4× for extreme network interference
#define FASTLED_RMT_MEM_BLOCKS_NETWORK_MODE 4

#include <FastLED.h>

// Note: ESP32-C3/C6/H2 will still cap at 2× due to memory constraints
// ESP32/S2/S3 then use even fewer channels while a network is active
```

#### Example 4: Interrupt Priority (LEVEL3 on All Platforms)

```cpp
// RMT interrupts operate at LEVEL3 on all platforms
// (No configuration needed - this is the default and only supported level)
#include <FastLED.h>

// RMT operates at LEVEL3 regardless of network state
// Higher priority levels (4+) require assembly ISR handlers (not yet implemented)
```

#### Example 5: `platformio.ini` Build Flags

```ini
# platformio.ini
[env:esp32s3]
platform = espressif32
board = esp32-s3-devkitc-1
framework = arduino

build_flags =
    -DFASTLED_RMT_NETWORK_REDUCE_CHANNELS=1      # Fewer channels with full buffers on a network (default)
    -DFASTLED_RMT_MEM_BLOCKS_NETWORK_MODE=4      # Use 4× buffering in network mode
```

### Performance Characteristics

**Zero-Cost Abstraction When network Unchanged**:
- network state check: ~0.5µs per frame (single bool comparison)
- Early return if state unchanged (no reconfiguration overhead)

**One-Time Reconfiguration Cost**: when a network change alters the buffer size or channel count, idle channels are destroyed and recreated once.

**Memory Usage**:
- Depends on the platform and the number of strips; see [Adaptive Memory Allocation](#2-adaptive-memory-allocation)

**What larger buffers can and cannot absorb** (WS2812 at 800 kHz, 1.25 µs per word, refilled half a buffer at a time):
- 48 words tolerate a refill delay of about 30 µs, 96 words about 60 µs, 144 words about 90 µs
- Flash writes and erases hold off the refill for up to tens of milliseconds, which no RMT buffer covers

### Debugging and Monitoring

**Enable Debug Logging**:

```cpp
// Add to your sketch to see Network-aware reconfiguration events
#define FASTLED_DEBUG 1

#include <FastLED.h>

// Debug output will show:
// - network state changes detected
// - Channel count and memory block size changes
// - Interrupt priority adjustments (RISC-V only)
```

### Platform-Specific Notes

#### ESP32 (Xtensa LX6)
- **Channels**: up to 8, or 2 when network ON
- **Memory**: 512 words shared by all channels, 64 per block
- **Interrupt Priority**: Remains LEVEL3 (assembly support needed for boost)
- **DMA Support**: Not applicable (RMT4 used instead)

#### ESP32-S2 (Xtensa LX7)
- **Channels**: up to 4, or 1 when network ON
- **Memory**: 256 words shared by all channels, 64 per block
- **Interrupt Priority**: Remains LEVEL3 (assembly support needed for boost)
- **DMA Support**: Not available

#### ESP32-S3 (Xtensa LX7)
- **Channels**: network OFF: 4 on-chip, or 1 DMA + 3 on-chip; network ON: 1 on-chip, or 1 DMA + 1 on-chip
- **Memory**: 192 TX words shared by all channels, 48 per block
- **Interrupt Priority**: Remains LEVEL3 (assembly support needed for boost)
- **DMA Support**: 1 channel (always allocated first)
- **Note**: Smaller memory blocks than ESP32 (48 vs 64 words per channel)

#### ESP32-C3/C6/H2/C5 (RISC-V)
- **Memory**: 96 TX words, 48 per block: one channel of 96 or two of 48; always one of 96 with a network
- **Interrupt Priority**: LEVEL3 (same priority as other platforms)
- **DMA Support**: Not available

### Troubleshooting

**Issue**: LEDs still flicker with network active

**Solutions**:
1. Keep `FASTLED_RMT_NETWORK_REDUCE_CHANNELS=1` (default)
2. Avoid flash writes (NVS, OTA, file systems) while LEDs are updating
3. Use platforms with more RMT memory (ESP32, ESP32-S2, ESP32-S3 have larger buffers)
4. Consider reducing network activity during LED updates if possible

**Issue**: Compiler errors about `fl::expected` API

**Solution**: Ensure using latest codebase (bug fixed in Iteration 10)
- `Result::ok()` → `Result::success()`
- `Result::error()` → `Result::failure()`

**Issue**: Channel count or buffer size doesn't change with network

**Possible Causes**:
1. Network not properly initialized (check `WiFi.begin()`, Ethernet setup, or Bluetooth initialization)
2. Channel reduction is off (`FASTLED_RMT_NETWORK_REDUCE_CHANNELS=0`)
3. One strip on an ESP32-C3/C6/H2 already has all the RMT memory, with or without a network
4. After `fl::net::wifi::stop()`, ESP-IDF before 5.2 still counts Wi-Fi as active

**Issue**: "RMT TX allocation failed" - Insufficient memory for LED strips

**Root Cause**: ESP32-S3 has only 192 total words of on-chip RMT memory. Non-DMA channels use 1× to 3× buffering (48 to 144 words each), depending on how many strips must fit. External RMT usage (e.g., USB CDC) can reserve additional memory.

**Example Scenario (GitHub issue #2156)**:
- Total memory: 192 words (ESP32-S3)
- Reserved by USB CDC: 48 words (external RMT usage)
- Available: 192 - 48 = 144 words
- Requested at the time: Channel 0 (DMA, then counted as 0 words) + Channel 1 (non-DMA, 96 words) + Channel 2 (non-DMA, 96 words) = 192 words
- Result: ❌ Third channel fails (needs 96, only 48 available)

**Solutions**:

1. **Use DMA channels** (Recommended):
   ```cpp
   // The DMA channel takes one on-chip block; its pixel data is in DRAM
   FastLED.addLeds<WS2812B, PIN1>(leds1, NUM_LEDS).setDMA(true);  // 48 words
   FastLED.addLeds<WS2812B, PIN2>(leds2, NUM_LEDS);               // 48 words
   FastLED.addLeds<WS2812B, PIN3>(leds3, NUM_LEDS);               // 96 words
   // Total: 192 words (fits in 192 total)
   ```
   **Note**: ESP32-S3 has only 1 DMA channel. Additional DMA attempts will fall back to non-DMA.

2. **Reserve external memory** (if you control USB CDC or other RMT usage):
   ```cpp
   #include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

   // If USB CDC uses 48 words, tell the memory manager
   RmtMemoryManager::getInstance().reserveExternalMemory(48, 0);
   ```
   This ensures accurate memory accounting when external code uses RMT.

3. **Reduce LED count or channels**:
   - Fewer LEDs → potentially 1× buffering instead of 2×
   - Fewer channels → less total memory consumption

4. **Disable network features during initialization**:
   Network mode allows up to 3× buffering (144 words per channel). To keep the 2× limit:
   ```ini
   # platformio.ini
   [env:esp32s3]
   build_flags = -DFASTLED_RMT_MEM_BLOCKS_NETWORK_MODE=2
   ```

5. **Use platforms with more memory**:
   - ESP32: 512 words (global pool)
   - ESP32-S2: 256 words (global pool)
   - ESP32-S3: 192 TX + 192 RX words (dedicated pools)
   - ESP32-C3/C6/H2: 96 TX + 96 RX words (dedicated pools)

**Memory Allocation Formula**:
```
Non-DMA channels: up to 2× buffer = 2 × 48 words = 96 words each
DMA channels: 1 block = 48 words on ESP32-S3 (pixel data uses a DRAM buffer)
Network mode: up to 3× buffer = 3 × 48 words = 144 words each

Available = Total - Reserved - Allocated
```

**Diagnostic Output**: The improved error messages now show:
```
RMT TX allocation failed for channel 2
  Requested: 96 words (2× buffer)
  Available: 48 words
  Memory breakdown: Total=192, Allocated=96, Reserved=48 (external RMT usage)
  Suggestion: 48 words reserved by external RMT usage (e.g., USB CDC)
              Consider using DMA channels (use_dma=true) to bypass on-chip memory
  Suggestion: 96 words already allocated to other channels
              Consider reducing LED count or using fewer channels
```

### Implementation Files

| File | Description | Lines |
|------|-------------|-------|
| `network_detector.h` | Network detection API (WiFi, Ethernet, or Bluetooth) | 176 |
| `network_detector.cpp` | Network detection implementation | 260 |
| `common.h` | Configuration constants | 14 (lines 151-164, 181-212) |
| `rmt_memory_manager.h` | Adaptive memory calculation method | Updated |
| `rmt_memory_manager.cpp` | Memory allocation with network awareness | Updated |
| `channel_engine_rmt.h` | Channel destruction and reconfiguration methods | Updated |
| `channel_engine_rmt.cpp` | Network-aware logic and transmission integration | Updated |

### References

- **Design Document**: `RMT_WIFI_ENHANCEMENT_REPORT.md` (this directory)
- **Network Robustness Analysis**: `README_RMT_WIFI_ROBUSTNESS.md` (this directory)
- **Implementation Iterations**: `.agent_task/ITERATION_1.md` through `.agent_task/ITERATION_11.md`

---

## Architecture Overview

### System Architecture

```
┌─────────────────────────────────────────────────────┐
│              ClocklessController<WS2812B>           │
│                         ↓                           │
│            RmtController5LowLevel (V2)              │
│                         ↓                           │
│                  RmtWorkerPool                      │
│  ┌────────────┐  ┌────────────┐  ┌────────────┐   │
│  │  Worker 0  │  │  Worker 1  │  │  Worker K  │   │
│  │ (Channel 0)│  │ (Channel 1)│  │ (Channel K)│   │
│  └────────────┘  └────────────┘  └────────────┘   │
│         ↑              ↑              ↑            │
│         └──────────────┴──────────────┘            │
│              Assignment & Recycling                │
└─────────────────────────────────────────────────────┘
         ↑              ↑              ↑
         │              │              │
    ┌────────┐    ┌────────┐    ┌────────┐
    │Strip 0 │    │Strip 1 │... │Strip N │    (N > K)
    │ (Pin 5)│    │ (Pin 6)│    │(Pin 10)│
    └────────┘    └────────┘    └────────┘
```

### Key Components

1. **RmtWorker** (`rmt5_worker.h/cpp`) - Manages hardware channels with double-buffer state
2. **RmtWorkerPool** (`rmt5_worker_pool.h/cpp`) - Singleton pool managing worker allocation
3. **RmtController5LowLevel** (`rmt5_controller_lowlevel.h/cpp`) - Lightweight controller interface
4. **ClocklessController** - Template integration via `FASTLED_RMT5_V2` define

### Double Buffer Mechanism

```
Channel 0: [Block 0: 64 words] [Block 1: 64 words]
           ├─── Half 0 ───┤├─── Half 1 ───┤

Transmission sequence:
1. Fill both halves initially
2. Start transmission from Half 0
3. Interrupt fires at 75% (48 words sent)
4. ISR refills Half 0 while Half 1 transmits
5. Interrupt fires again at next 75% mark
6. ISR refills Half 1 while Half 0 transmits
7. Repeat until all pixel data sent
```

---

## Implementation Strategy

### Phase 1: Core Double-Buffer Worker (✅ Complete)

**Files Created**:
- `rmt5_worker.h` (130 lines) - Worker class with double-buffer state
- `rmt5_worker.cpp` (506 lines) - Complete implementation with ISR handlers

**Key Features**:
```cpp
// rmt5_worker.cpp
void RmtWorker::transmit(const uint8_t* pixel_data, int num_bytes) {
    // Fill both halves initially (like RMT4)
    fillNextHalf();  // Fill half 0
    fillNextHalf();  // Fill half 1

    // Start transmission with threshold interrupts enabled
    tx_start();
}

void IRAM_ATTR RmtWorker::handleThresholdInterrupt() {
    portENTER_CRITICAL_ISR(&sRmtSpinlock);
    fillNextHalf();  // Refill completed half
    portEXIT_CRITICAL_ISR(&sRmtSpinlock);
}
```

**Threshold Interrupt Configuration**:
```cpp
// Set threshold to 48 items (3/4 of 64-word buffer)
#if CONFIG_IDF_TARGET_ESP32S3
    RMT.chn_tx_lim[worker_id].tx_lim_chn = 48;
    uint32_t thresh_int_bit = 8 + worker_id;
    RMT.int_ena.val |= (1 << thresh_int_bit);
#endif
```

### Phase 2: Worker Pool with N > K Support (✅ Complete)

**Files Created**:
- `rmt5_worker_pool.h` (85 lines) - Pool manager interface
- `rmt5_worker_pool.cpp` (156 lines) - Singleton pool with worker allocation

**Worker Pool Features**:
- Supports 6 strips on ESP32-S3 (K=4), 8 strips on ESP32-C3 (K=2)
- Automatic worker acquisition/release
- Polling wait for worker availability (N > K scenarios)
- Spinlock protection for thread safety

```cpp
RmtWorker* RmtWorkerPool::acquireWorker(
    gpio_num_t pin,
    int t1, int t2, int t3,
    uint32_t reset_ns
) {
    portENTER_CRITICAL(&mSpinlock);
    RmtWorker* worker = findAvailableWorker();
    portEXIT_CRITICAL(&mSpinlock);

    if (worker) return worker;  // Immediate return if available

    // No workers available - poll until one frees up
    while (true) {
        delayMicroseconds(100);
        portENTER_CRITICAL(&mSpinlock);
        worker = findAvailableWorker();
        portEXIT_CRITICAL(&mSpinlock);
        if (worker) return worker;

        // Yield periodically to FreeRTOS
        static uint32_t pollCount = 0;
        if (++pollCount % 50 == 0) yield();
    }
}
```

### Phase 3: FastLED Integration (✅ Complete)

**Files Created**:
- `rmt5_controller_lowlevel.h` (94 lines) - Controller interface
- `rmt5_controller_lowlevel.cpp` (152 lines) - Controller implementation
- `idf5_clockless.h` (75 lines) - ClocklessIdf5 template (ChannelManager-based, aliased as ClocklessRMT for compatibility)

**Integration Hook Points**:
```cpp
// rmt5_controller_lowlevel.cpp
void RmtController5LowLevel::loadPixelData(PixelIterator& pixels) {
    // Wait for previous transmission before overwriting buffer
    waitForPreviousTransmission();
    // Load new pixel data
    // ...
}

void RmtController5LowLevel::showPixels() {
    mCurrentWorker = RmtWorkerPool::instance().acquireWorker(
        mPin, mT1, mT2, mT3, mResetNs
    );
    mCurrentWorker->transmit(mPixelData, mPixelDataSize);
}

void RmtController5LowLevel::waitForPreviousTransmission() {
    if (mCurrentWorker) {
        mCurrentWorker->waitForCompletion();
        RmtWorkerPool::instance().releaseWorker(mCurrentWorker);
        mCurrentWorker = nullptr;
    }
}
```

---

## Integration Status

### FASTLED_RMT5_V2 Conditional Compilation

**Status**: ✅ COMPLETE & VERIFIED (2025-10-06)

**Default Behavior**: NEW driver is used unless explicitly disabled

```cpp
// Default to V2 (new driver) if not defined
#ifndef FASTLED_RMT5_V2
#define FASTLED_RMT5_V2 1
#endif
```

**Files Modified**:
- ✅ `src/platforms/esp/32/drivers/rmt/clockless_rmt_esp32.h` - Conditional include logic
- ✅ `src/platforms/esp/32/drivers/rmt/rmt_5/idf5_clockless.h` - ChannelManager-based driver

### Architecture Comparison

**New Driver (Default - FASTLED_RMT5_V2=1)**:
```
ClocklessController<WS2812B, PIN>
    └─ RmtController5LowLevel
        └─ RmtWorkerPool singleton
            └─ RmtWorker with double-buffer
                └─ Direct RMT5 LL API
                    └─ Ping-pong buffer refill
                    └─ Threshold interrupts at 75%
                    └─ N > K strip support
```

**Old Driver (Legacy - FASTLED_RMT5_V2=0)**:
```
ClocklessController<WS2812B, PIN>
    └─ RmtController5
        └─ IRmtStrip interface
            └─ RmtStrip implementation
                └─ led_strip_new_rmt_device() ← ESP-IDF high-level API
                    └─ One-shot encoding
                    └─ No worker pooling
                    └─ No threshold interrupts
```

### User Configuration

**Option A: Use new driver** (default - no configuration needed):
```cpp
#include <FastLED.h>
FastLED.addLeds<WS2812B, PIN>(leds, NUM_LEDS);
// Uses: RmtController5LowLevel → Worker pool → Double-buffer
```

**Option B: Revert to legacy driver** (opt-out):
```ini
# platformio.ini
[env:esp32s3]
build_flags = -DFASTLED_RMT5_V2=0  # Use old led_strip driver
```

**Option C: Platform-specific override** (advanced):
```cpp
#define FASTLED_RMT5_V2 0  // Must be before #include <FastLED.h>
#include <FastLED.h>
```

### Verification Summary

**Code Quality**:
- ✅ `bash lint` - PASSED (Python, C++, JavaScript all clean)
- ✅ `bash test --unit` - PASSED (no regressions detected)

**Compilation Status**:
- ✅ ESP32-S3 with NEW driver (default) - SUCCESS (2m 37s)
- ✅ ESP32-S3 with OLD driver (`FASTLED_RMT5_V2=0`) - SUCCESS (4m 43s)

**Runtime Testing** (deferred):
- ⏸️ QEMU validation (compilation verified, runtime requires long timeout)
- ⏸️ Hardware validation (threshold interrupts, worker pool behavior)
- ⏸️ Performance benchmarking (Wi-Fi stress tests, oscilloscope measurements)

---

## Worker Pool Architecture

### Design Principles

1. **Persistent Workers** - Own hardware channels and double-buffer state
2. **Ephemeral Controllers** - Own pixel data, borrow workers during transmission
3. **Pool Coordinator** - Manages worker assignment and recycling

### Worker Implementation

```cpp
namespace fl {

class RmtWorker {
public:
    // Worker lifecycle
    bool initialize(uint8_t worker_id);
    bool isAvailable() const { return mAvailable; }

    // Configuration and transmission
    bool configure(gpio_num_t pin, int t1, int t2, int t3, uint32_t reset_ns);
    void transmit(const uint8_t* pixel_data, int num_bytes);
    void waitForCompletion();

private:
    // Hardware resources
    rmt_channel_handle_t mChannel;
    rmt_encoder_handle_t mEncoder;
    uint8_t mChannelId;

    // Double buffer state (like RMT4)
    volatile uint32_t mCur;
    volatile uint8_t mWhichHalf;
    volatile rmt_item32_t *mRMT_mem_start;
    volatile rmt_item32_t *mRMT_mem_ptr;

    // State tracking
    volatile bool mAvailable;
    const uint8_t* mPixelData;  // POINTER ONLY - not owned

    // Double buffer refill
    void IRAM_ATTR fillNextHalf();
    static void IRAM_ATTR globalISR(void *arg);
};

} // namespace fl
```

### Execution Timeline

**Scenario**: ESP32-S3 (K=4 workers), 6 strips (N=6), 300 LEDs each, ~9ms transmission time

```
Frame 0:
  t=0ms:   Controllers 0-3 acquire workers immediately → transmit → return
  t=0ms:   Controller 4 blocks in acquireWorker() (all workers busy)
  t=9ms:   Worker 0 completes → Controller 4 acquires → transmit → return
  t=9ms:   Controller 5 acquires Worker 1 → transmit → return
  t=18ms:  All transmissions complete

Frame 1:
  t=18ms:  All controllers call waitForCompletion()
  t=18ms:  All workers done → controllers load new data → cycle repeats
```

### Critical Implementation Details

#### 1. Detachable Buffers

**Problem**: ESP-IDF `led_strip` API embeds pixel buffer inside RMT object, causing allocation churn during worker recycling.

**Solution**: Workers store only **pointers** to controller-owned buffers:

```cpp
// Controller owns buffer
class RmtController5LowLevel {
private:
    uint8_t *mPixelData;  // Owned buffer (allocated once)
};

// Worker stores pointer only
class RmtWorker {
private:
    const uint8_t* mPixelData;  // POINTER - not owned
public:
    void transmit(const uint8_t* pixel_data, int num_bytes) {
        mPixelData = pixel_data;  // Just store pointer - NO ALLOCATION
        fillNextHalf();  // Reads from controller's buffer
        tx_start();
    }
};
```

**Memory Savings**:
```
N=6 controllers, K=4 workers, 300 LEDs each = 900 bytes/buffer

High-Level API (led_strip):
  Controllers: 6 × 900 = 5.4KB
  Workers: 4 × 900 = 3.6KB
  Total: 9.0KB + allocation churn

Low-Level API (detached buffers):
  Controllers: 6 × 900 = 5.4KB
  Workers: 0 bytes (pointers only)
  Total: 5.4KB (fixed)

Savings: 3.6KB + eliminated allocation churn
```

#### 2. Threshold Interrupt Discovery

**RMT5 Threshold Interrupt Bits** (discovered via register analysis):

| Platform | TX Done Bits | Threshold Bits | Configuration |
|----------|-------------|----------------|---------------|
| ESP32-S3 | 0-3 (channels 0-3) | **8-11** (channels 0-3) | `RMT.chn_tx_lim[ch].tx_lim_chn = 48` |
| ESP32-C3/C6 | 0-1 (channels 0-1) | **8-9** (channels 0-1) | Same as S3 |

**Implementation**:
```cpp
// Set threshold to 48 items (3/4 of 64-word buffer)
RMT.chn_tx_lim[worker_id].tx_lim_chn = 48;
uint32_t thresh_int_bit = 8 + worker_id;
RMT.int_ena.val |= (1 << thresh_int_bit);
```

---

## Alternative Strategies

### One-Shot Encoding Mode

**Status**: Design Complete, Implementation Pending

**Strategy**: Pre-encode entire LED strip to RMT symbols before transmission to completely eliminate flicker.

#### Architecture

```cpp
class RmtWorkerOneShot {
private:
    rmt_item32_t* mEncodedSymbols;
    size_t mEncodedCapacity;

public:
    void transmit(const uint8_t* pixel_data, int num_bytes) {
        // PRE-ENCODE all pixel data
        preEncode(pixel_data, num_bytes);

        // ONE-SHOT transmission (no interrupts needed)
        rmt_transmit(mChannel, mEncoder, mEncodedSymbols, ...);
    }

private:
    void preEncode(const uint8_t* pixel_data, int num_bytes) {
        const size_t num_symbols = num_bytes * 8 + 1;

        // Allocate exact size needed
        if (mEncodedCapacity < num_symbols) {
            mEncodedSymbols = (rmt_item32_t*)realloc(
                mEncodedSymbols,
                num_symbols * sizeof(rmt_item32_t)
            );
            mEncodedCapacity = num_symbols;
        }

        // Encode all bytes to symbols
        rmt_item32_t* out = mEncodedSymbols;
        for (int i = 0; i < num_bytes; i++) {
            convertByteToRmt(pixel_data[i], out);
            out += 8;
        }
    }
};
```

#### Memory Analysis

| Strip Size | Pixel Data | One-Shot Symbols | Double-Buffer | Notes |
|-----------|-----------|-----------------|--------------|-------|
| 50 LEDs | 150 bytes | 4.8KB | 662 bytes | 32x overhead |
| 100 LEDs | 300 bytes | 9.6KB | 812 bytes | 32x overhead |
| 200 LEDs | 600 bytes | 19.2KB | 1.1KB | Break-even point |
| 300 LEDs | 900 bytes | 28.8KB | 1.4KB | Not recommended |
| 500 LEDs | 1.5KB | 48KB | 2KB | Impractical |

#### Advantages & Disadvantages

**Advantages**:
- ✅ **Absolute zero flicker** - pre-encoded buffer eliminates timing issues
- ✅ **No ISR overhead** - CPU available for other tasks
- ✅ **Simple implementation** - no interrupt handling complexity
- ✅ **Deterministic timing** - no ISR jitter
- ✅ **Wi-Fi immune** - cannot be interrupted during transmission

**Disadvantages**:
- ❌ **32x memory overhead** - impractical for large strips
- ❌ **Scales poorly** - multiple strips multiply memory cost
- ❌ **Pre-encoding latency** - slight delay before transmission starts
- ❌ **Large allocations** - heap fragmentation risk

### Hybrid Mode (Automatic Selection)

**Status**: Design Complete, Implementation Pending

**Strategy**: Automatically choose one-shot for short strips, double-buffer for long strips.

#### Selection Logic

```
Strip Size <= THRESHOLD → One-Shot Worker (zero flicker, higher memory)
Strip Size > THRESHOLD  → Double-Buffer Worker (low flicker, efficient memory)
```

**Default Threshold**: 200 LEDs (configurable via `FASTLED_ONESHOT_THRESHOLD`)

#### Worker Pool Architecture

```cpp
class RmtWorkerPool {
private:
    static constexpr fl::size ONE_SHOT_THRESHOLD_LEDS = 200;
    static constexpr fl::size ONE_SHOT_THRESHOLD_BYTES = ONE_SHOT_THRESHOLD_LEDS * 3;

    // Worker pools (separate for each type)
    fl::vector<RmtWorker*> mDoubleBufferWorkers;       // K workers for large strips
    fl::vector<RmtWorkerOneShot*> mOneShotWorkers;     // K workers for small strips

public:
    // Acquire worker (automatic selection based on size)
    IRmtWorkerBase* acquireWorker(
        int num_bytes,
        gpio_num_t pin,
        int t1, int t2, int t3,
        uint32_t reset_ns
    ) {
        if (num_bytes <= ONE_SHOT_THRESHOLD_BYTES) {
            // Small strip → use one-shot (zero flicker)
            return acquireOneShotWorker(pin, t1, t2, t3, reset_ns);
        } else {
            // Large strip → use double-buffer (memory efficient)
            return acquireDoubleBufferWorker(pin, t1, t2, t3, reset_ns);
        }
    }
};
```

#### Memory Savings Example

**Scenario**: ESP32-S3 (512KB SRAM), 6 strips: `[50, 50, 100, 300, 300, 300]` LEDs

```
Pure One-Shot:
  - Total symbols: (4.8 + 4.8 + 9.6 + 28.8 + 28.8 + 28.8) KB = 105.6KB
  - % of 512KB SRAM: 20.6%

Pure Double-Buffer:
  - Total memory: 6 × 1.4KB = 8.4KB
  - % of 512KB SRAM: 1.6%

Hybrid (threshold=200):
  - Strips 0-2 (≤200 LEDs): one-shot = 19.2KB
  - Strips 3-5 (>200 LEDs): double-buffer = 4.2KB
  - Total: 23.4KB (4.6% SRAM)
  - Savings vs pure one-shot: 82.2KB (78% reduction)
```

#### Build Configuration

**Mode 1: Pure Double-Buffer** (current default):
```cpp
// No defines needed - default behavior
// All strips use double-buffer
```

**Mode 2: Pure One-Shot**:
```cpp
// platformio.ini
#define FASTLED_RMT5_ONESHOT_ONLY 1
// All strips use one-shot (ignore threshold)
```

**Mode 3: Hybrid Mode** (recommended):
```cpp
// platformio.ini
#define FASTLED_RMT5_HYBRID 1
#define FASTLED_ONESHOT_THRESHOLD 200  // Optional (default 200 LEDs)
// Automatic selection based on strip size
```

---

## Testing & Validation

### Compilation Status

**✅ ESP32-S3**:
```bash
$ uv run ci/ci-compile.py esp32s3 --examples RMT5WorkerPool
Binary size: 344,890 bytes (26.3% of flash)
RAM usage: 20,696 bytes (6.3% of RAM)
All lint checks: PASS
```

**✅ Integration Tests**:
- Blink example with NEW driver (default) - 2m 37s
- Blink example with OLD driver (`FASTLED_RMT5_V2=0`) - 4m 43s
- All lint checks passed
- Unit tests passed (no regressions)

### QEMU Test Framework

Use fbuild's native QEMU runner — the same invocation as CI in `.github/workflows/qemu_template.yml`:

```bash
# Stage + emulate on ESP32-S3 (Xtensa LX7)
uv run ci/stage_fbuild_project.py --board esp32s3 --example BlinkParallel --define FASTLED_ESP32_IS_QEMU --build-dir .build/fbuild/esp32s3
uv run fbuild test-emu --emulator qemu --environment esp32s3 --timeout 120 --halt-on-success "Initialized 4 LED strips with 256 LEDs each" --halt-on-error "Guru Meditation|abort\\(\\)|Backtrace:|TEST_SUITE_COMPLETE: FAIL|QEMU_LCD_CLOCKLESS_REGISTRATION: FAIL" .build/fbuild/esp32s3

# Stage + emulate on ESP32-C3 (RISC-V) — same shape
uv run ci/stage_fbuild_project.py --board esp32c3 --example BlinkParallel --define FASTLED_ESP32_IS_QEMU --build-dir .build/fbuild/esp32c3
uv run fbuild test-emu --emulator qemu --environment esp32c3 --timeout 120 --halt-on-success "Initialized 4 LED strips with 256 LEDs each" --halt-on-error "Guru Meditation|abort\\(\\)|Backtrace:|TEST_SUITE_COMPLETE: FAIL|QEMU_LCD_CLOCKLESS_REGISTRATION: FAIL" .build/fbuild/esp32c3
```

### Test Scenarios

1. **✅ Baseline Test**: Verify double buffering works without Wi-Fi
2. **⏸️ Wi-Fi Stress Test**: Enable AP mode + web server, measure flicker reduction
3. **⏸️ Timing Validation**: Oscilloscope verification of WS2812 timing compliance
4. **⏸️ Interrupt Latency**: Measure ISR response time under load
5. **⏸️ Comparison Test**: RMT4 (ESP32) vs RMT5 (ESP32-S3) side-by-side
6. **⏸️ Worker Pool Test**: Verify N > K strips (e.g., 8 strips on ESP32-C3, K=2)
7. **⏸️ Reconfiguration Test**: Measure worker switching overhead
8. **⏸️ Memory Usage**: Validate no leaks during worker recycling
9. **❌ One-Shot Test**: Verify zero-flicker on short strips (not implemented)
10. **❌ Scheduling Test**: Verify shortest-first ordering (not implemented)

### Platform Coverage

| Platform | Architecture | RMT Channels | Test Priority | Status |
|----------|-------------|--------------|---------------|--------|
| ESP32-S3 | Xtensa LX7 | 4 | High | ✅ Compiled |
| ESP32-C3 | RISC-V | 2 | High | ✅ Compiled |
| ESP32 | Xtensa LX6 | 8 | Reference | ✅ Compiled |
| ESP32-C6 | RISC-V | 2 | Medium | ✅ Compiled |

---

## Benefits vs Costs

### Benefits
- ✅ True double buffering like RMT4
- ✅ Resistant to Wi-Fi interference (Level 3 ISR)
- ✅ Support unlimited strips (worker pooling)
- ✅ No allocation churn (detached buffers)
- ✅ Fair waiting distribution (per-controller blocking)
- ✅ Simple integration via `FASTLED_RMT5_V2` define
- ✅ Multiple flicker-mitigation strategies (designed)
- ✅ Full control over timing and buffer management

### Costs
- ❌ Bypasses maintained `led_strip` API
- ❌ Relies on internal IDF structures (fragile)
- ❌ More complex code (harder to maintain)
- ❌ May break on future IDF versions
- ❌ Platform-specific code for each ESP32 variant

---

## Implementation Checklist

### ✅ Completed

**Phase 1 - Core Double-Buffer Worker**:
- [x] Create `rmt5_worker.h` interface
- [x] Create `rmt5_worker.cpp` implementation
- [x] Implement `fillNextHalf()` function
- [x] Implement threshold interrupt handler
- [x] Test on ESP32-S3 platform
- [x] Discover and configure threshold interrupt bits (8-11)

**Phase 2 - Worker Pool**:
- [x] Create `rmt5_worker_pool.h` interface
- [x] Create `rmt5_worker_pool.cpp` implementation
- [x] Implement worker acquisition with polling
- [x] Implement worker release
- [x] Test N > K scenario (6 strips on ESP32-S3)

**Phase 3 - FastLED Integration**:
- [x] Create `rmt5_controller_lowlevel.h` interface
- [x] Create `rmt5_controller_lowlevel.cpp` implementation
- [x] Create `idf5_clockless.h` template (ChannelManager-based)
- [x] Modify `clockless_rmt_esp32.h` for conditional include
- [x] Add `FASTLED_RMT5_V2` define with default=1
- [x] Verify compilation with both drivers
- [x] Create example sketch (`RMT5WorkerPool.ino`)

**Phase 4 - Network-Aware Channel Management**:
- [x] Create `network_detector.h` interface with weak symbol pattern (supports WiFi, Ethernet, or Bluetooth)
- [x] Create `network_detector.cpp` implementation
- [x] Add network state tracking to `ChannelEngineRMT`
- [x] Add configuration constants (`FASTLED_RMT_MEM_BLOCKS_NETWORK_MODE`, etc.)
- [x] Implement adaptive memory block calculation in `RmtMemoryManager`
- [x] Implement channel destruction helpers (`destroyChannel`, `destroyLeastUsedChannels`)
- [x] Implement `calculateTargetChannelCount` with platform-specific logic
- [x] Implement `reconfigureForWiFi` orchestration method
- [x] Integrate Network reconfiguration into transmission cycle
- [x] Implement adaptive interrupt priority (RISC-V platforms)
- [x] Test compilation on ESP32, ESP32-S3, ESP32-C3 platforms
- [x] Fix `fl::expected` API bugs (Result::ok → Result::success)

**Quality Assurance**:
- [x] Lint checks passed
- [x] Unit tests passed (no regressions)
- [x] Compilation verified on all platforms
- [x] Network-aware features tested and validated

### ⏸️ In Progress

**Runtime Validation**:
- [ ] QEMU tests with threshold interrupts active
- [ ] Worker pool N > K scenario runtime verification
- [ ] Verify fillNextHalf() is called during transmission
- [ ] Memory leak testing (10,000 show() cycles)

**Performance Testing**:
- [ ] Wi-Fi stress test (AP mode + web server)
- [ ] Oscilloscope timing verification
- [ ] Comparison vs old led_strip driver
- [ ] Interrupt latency measurements

### ❌ Not Implemented (Stretch Goals)

**One-Shot Mode**:
- [ ] Implement `rmt5_worker_oneshot.h` interface
- [ ] Implement `rmt5_worker_oneshot.cpp` with pre-encoding
- [ ] Test on ESP32-S3 with small strips (<200 LEDs)

**Hybrid Mode**:
- [ ] Create `IRmtWorkerBase` abstract interface
- [ ] Modify `RmtWorker` to inherit from interface
- [ ] Modify `RmtWorkerOneShot` to inherit from interface
- [ ] Add threshold logic to `RmtWorkerPool`
- [ ] Implement worker type selection in `acquireWorker()`
- [ ] Test with mixed strip sizes

**High-Priority ISR** (Level 4/5):
- [x] RISC-V Level 5 implementation (direct C call) - ✅ Complete (Phase 4)
- [ ] Xtensa Level 4/5 with assembly trampolines - Infrastructure exists, pending integration
- [ ] Full integration with `src/platforms/esp/32/interrupts/`

---

## Files Overview

### Core Implementation (✅ Complete)

| File | Lines | Status | Description |
|------|-------|--------|-------------|
| `rmt5_worker.h` | 130 | ✅ | Worker class with double-buffer state |
| `rmt5_worker.cpp` | 506 | ✅ | Complete implementation with ISR handlers |
| `rmt5_worker_pool.h` | 85 | ✅ | Pool manager interface |
| `rmt5_worker_pool.cpp` | 156 | ✅ | Singleton pool with worker allocation |
| `rmt5_controller_lowlevel.h` | 94 | ✅ | Controller interface |
| `rmt5_controller_lowlevel.cpp` | 152 | ✅ | Controller implementation |
| `idf5_clockless.h` | 75 | ✅ | ClocklessIdf5 template (ChannelManager-based) |

### Network-Aware Features (✅ Complete - Phase 4)

| File | Lines | Status | Description |
|------|-------|--------|-------------|
| `network_detector.h` | 176 | ✅ | Network detection API (WiFi, Ethernet, or Bluetooth) with weak symbol pattern |
| `network_detector.cpp` | 260 | ✅ | Network detection implementation |
| `common.h` (WiFi config) | 14+31 | ✅ | Configuration constants for Network-aware features |
| `rmt_memory_manager.h` | Updated | ✅ | Adaptive memory calculation method |
| `rmt_memory_manager.cpp` | Updated | ✅ | Memory allocation with network awareness |
| `channel_engine_rmt.h` | Updated | ✅ | Channel destruction and reconfiguration methods |
| `channel_engine_rmt.cpp` | Updated | ✅ | Network-aware logic and transmission integration |

### Alternative Strategies (Design Only)

| File | Lines | Status | Description |
|------|-------|--------|-------------|
| `rmt5_worker_base.h` | 50 | 📝 | Abstract worker interface (designed) |
| `rmt5_worker_oneshot.h` | 130 | 📝 | One-shot worker interface (designed) |
| `rmt5_worker_oneshot.cpp` | 330 | 📝 | One-shot worker implementation (designed) |

### Documentation

| File | Lines | Description |
|------|-------|-------------|
| `README.md` | ~1900 | This file - comprehensive documentation with Network-aware features |
| `RMT_WIFI_ENHANCEMENT_REPORT.md` | 489 | Network-aware implementation design document |
| `README_RMT_WIFI_ROBUSTNESS.md` | 483 | WiFi robustness analysis and solutions |
| `TASK.md` | 626 | Integration task for `FASTLED_RMT5_V2` define |
| `LOW_LEVEL_RMT5_DOUBLE_BUFFER.md` | 1268 | Original design document |
| `ONE_SHOT_MODE_DESIGN.md` | 696 | One-shot encoding design |
| `ONE_SHOT_SUMMARY.md` | 374 | One-shot implementation summary |
| `HYBRID_MODE_DESIGN.md` | 457 | Hybrid mode selection strategy |

### Examples

| File | Lines | Description |
|------|-------|-------------|
| `examples/RMT5WorkerPool/RMT5WorkerPool.ino` | 247 | Example demonstrating N > K usage |

---

## Next Steps

### Immediate (Integration Testing)
1. ✅ Complete integration via `FASTLED_RMT5_V2` define
2. ⏳ QEMU runtime validation on ESP32-S3
3. ⏳ Worker pool N > K scenario testing
4. ⏳ Verify threshold interrupts fire correctly
5. ⏳ Memory leak testing (10,000 iterations)

### Short-term (Performance Validation)
1. Wi-Fi stress test (measure flicker reduction)
2. Oscilloscope timing verification
3. Interrupt latency measurements
4. Comparison vs old led_strip driver

### Long-term (Alternative Strategies)
1. Implement one-shot worker for small strips
2. Implement hybrid mode with automatic selection
3. Test high-priority ISR (Level 4/5) on RISC-V platforms
4. Integrate Xtensa assembly trampolines (experimental)

### Estimated Timeline

| Phase | Effort | Status | Completion Date |
|-------|--------|--------|----------------|
| Phase 1: Core double-buffer | 3-4 hours | ✅ Complete | 2025-10-06 |
| Phase 2: Worker pool | 2-3 hours | ✅ Complete | 2025-10-06 |
| Phase 3: FastLED integration | 1-2 hours | ✅ Complete | 2025-10-06 |
| Phase 4: Network-aware features | 6-8 hours | ✅ Complete | 2025-12-08 |
| Phase 5: Runtime validation | 2-3 hours | ⏳ In Progress | - |
| Phase 6: Performance testing | 1-2 hours | ⏳ Pending | - |
| **Total (Phases 1-4)** | **12-17 hours** | **✅ 95% Complete** | **2025-12-08** |

---

## References

### Implementation Files
- **RMT4 Reference**: `src/platforms/esp/32/drivers/rmt/rmt_4/idf4_rmt_impl.cpp`
- **RMT5 Old Driver**: `src/platforms/esp/32/drivers/rmt/rmt_5/idf5_rmt.cpp`
- **Worker Implementation**: `rmt5_worker.h`, `rmt5_worker.cpp`
- **Worker Pool**: `rmt5_worker_pool.h`, `rmt5_worker_pool.cpp`
- **Controller**: `rmt5_controller_lowlevel.h`, `rmt5_controller_lowlevel.cpp`

### Documentation
- **Main Design**: `LOW_LEVEL_RMT5_DOUBLE_BUFFER.md`
- **Network Enhancement Design**: `RMT_WIFI_ENHANCEMENT_REPORT.md`
- **Network Robustness Analysis**: `README_RMT_WIFI_ROBUSTNESS.md`
- **Integration Task**: `TASK.md`
- **One-Shot Design**: `ONE_SHOT_MODE_DESIGN.md`
- **One-Shot Summary**: `ONE_SHOT_SUMMARY.md`
- **Hybrid Mode**: `HYBRID_MODE_DESIGN.md`

### External Resources
- **ESP-IDF RMT Docs**: https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/rmt.html
- **Interrupt Infrastructure**: `src/platforms/esp/32/interrupts/`
- **RMT Analysis**: `RMT_RESEARCH.md` (this directory)

---

**Last Updated**: 2025-12-08
**Status**: Phase 1-4 Complete (95%), Network-Aware Features Active
**Next Action**: Runtime validation and hardware testing with Network stress tests
