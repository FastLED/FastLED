# RMT5 Driver (ESP-IDF 5 and newer)

`ChannelEngineRMT` drives clockless LED strips through the ESP-IDF RMT TX driver.
It is compiled when `FASTLED_RMT5` is 1 (the default on ESP-IDF 5 and newer for
chips with RMT).

---

## Table of Contents

1. [Executive Summary](#executive-summary)
2. [Memory Management Overview](#memory-management-overview)
3. [Advanced: Custom Memory Block Strategy](#advanced-custom-memory-block-strategy)
4. [Network-Aware Channel Management](#network-aware-channel-management)
5. [Troubleshooting](#troubleshooting)
6. [Files](#files)

---

## Executive Summary

The driver provides:

1. **Streaming refill** - The ESP-IDF RMT encoder refills channel memory while a strip is sent
2. **More strips than channels** - Strips beyond the available RMT channels take turns
3. **Network-aware channel management** - Uses fewer channels with larger buffers while a network is active
4. **Automatic DMA** - On the ESP32-S3, one long strip uses the DMA channel

Interrupts run at priority level 3. There is no priority boost.

### Quick Start

```cpp
// No configuration needed: RMT is the default driver on ESP32, S2, S3 and C3
#include <FastLED.h>
FastLED.addLeds<WS2812B, PIN, GRB>(leds, NUM_LEDS);
```

On ESP32-P4/C6/H2/C5 the default is PARLIO; name `fl::Bus::RMT` to use this
driver: `FastLED.addLeds<WS2812B, PIN, GRB, fl::Bus::RMT>(leds, NUM_LEDS);`.

### Platform Support

| Platform | Architecture | RMT TX Channels |
|----------|-------------|-----------------|
| ESP32 | Xtensa LX6 | 8 |
| ESP32-S2 | Xtensa LX7 | 4 |
| ESP32-S3 | Xtensa LX7 | 4 |
| ESP32-C3 | RISC-V | 2 |
| ESP32-C6 | RISC-V | 2 |
| ESP32-H2 | RISC-V | 2 |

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

**DMA is chosen automatically**: there is no per-strip DMA setting. With
`FL_RMT5_DMA_AUTO=1` (default) the DMA channel goes to a strip whose encoded
frame is longer than `FL_RMT5_DMA_MIN_SYMBOLS` (default 1024, about 42 WS2812
RGB LEDs). `FL_RMT5_USE_DMA=0` turns DMA off (see `config.h`).

If other code uses RMT memory, tell the manager:

```cpp
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

fl::RmtMemoryManager::instance().reserveExternalMemory(48, 0);  // TX words, RX words
```

**See [Troubleshooting](#troubleshooting) section for detailed solutions to memory allocation failures.**

---

## Advanced: Custom Memory Block Strategy

You can customize the memory block strategy used by the RMT driver. This provides fine-grained control over buffering behavior for advanced use cases.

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
- **Platform limits enforced**: Values capped to the number of TX channels per group
- **Zero-block protection**: Values clamped to minimum 1 (at least 1× buffering required)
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
- **Returns current values**: Reflects any previous `setMemoryBlockStrategy()` calls or defaults

### Usage Examples

#### Example 1: Increase Buffering for Extreme Network Interference

```cpp
#include <FastLED.h>
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

#define NUM_LEDS 60
CRGB leds[NUM_LEDS];

void setup() {
    // Increase network-mode buffering to 4× for maximum flicker protection
    // (Only effective on ESP32/S2/S3 - C3/C6/H2 cap at 2×)
    fl::RmtMemoryManager::instance().setMemoryBlockStrategy(
        2,  // Idle: 2× buffering (default)
        4   // Network: 4× buffering (increased from 3× default)
    );

    // Add LED strips as usual
    FastLED.addLeds<WS2812B, 5, GRB>(leds, NUM_LEDS);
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
    fl::RmtMemoryManager::instance().setMemoryBlockStrategy(
        1,  // Idle: 1× buffering (reduced from 2× default)
        1   // Network: 1× buffering (reduced from 3× default)
    );

    // ESP32-C3 example: 96 TX words / 48 words per block = 2 blocks max
    // With 1× buffering: 96 / 48 = 2 channels possible (vs 1 channel with 2×)
    FastLED.addLeds<WS2812B, 5, GRB>(leds1, NUM_LEDS);  // 48 words
    FastLED.addLeds<WS2812B, 6, GRB>(leds2, NUM_LEDS);  // 48 words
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
    fl::RmtMemoryManager::instance().getMemoryBlockStrategy(idleBlocks, networkBlocks);

    Serial.printf("Current strategy: Idle=%d×, Network=%d×\n", idleBlocks, networkBlocks);
    // Output: "Current strategy: Idle=2×, Network=3×" (defaults)

    // Modify strategy
    fl::RmtMemoryManager::instance().setMemoryBlockStrategy(2, 4);

    // Verify change
    fl::RmtMemoryManager::instance().getMemoryBlockStrategy(idleBlocks, networkBlocks);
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
        fl::RmtMemoryManager::instance().setMemoryBlockStrategy(2, 2);
    #elif defined(CONFIG_IDF_TARGET_ESP32S3)
        // ESP32-S3: Use aggressive 3×/4× for maximum flicker protection
        fl::RmtMemoryManager::instance().setMemoryBlockStrategy(3, 4);
    #else
        // ESP32/S2: Use default 2×/3× (no change needed)
    #endif

    FastLED.addLeds<WS2812B, 5, GRB>(leds, NUM_LEDS);
}
```

### Compile-Time Defaults

`FASTLED_RMT_MEM_BLOCKS_NETWORK_MODE` (default 3) sets the network-mode default
and `setMemoryBlockStrategy()` overrides both values at run time. Set defines as
build flags, not as `#define` in a sketch. The idle value
`FASTLED_RMT_MEM_BLOCKS` is fixed at 2 by the preset in `common.h`.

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
fl::RmtMemoryManager::instance().setMemoryBlockStrategy(4, 4);
FastLED.addLeds<WS2812B, 5, GRB>(leds1, NUM_LEDS);  // 96 words
FastLED.addLeds<WS2812B, 6, GRB>(leds2, NUM_LEDS);  // 96 words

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
    fl::RmtMemoryManager::instance().setMemoryBlockStrategy(2, 4);

    // 2. Add LED strips SECOND (uses new strategy)
    FastLED.addLeds<WS2812B, 5, GRB>(leds, NUM_LEDS);
}
```

#### Issue: Values clamped unexpectedly

**Cause**: Platform limits or zero-block protection enforced automatically.

**Debug**: The clamping is logged as a warning. Add the build flag
`-DFL_LOG_LEVEL=2` to see warnings.

### DMA Channel Requirements (ESP-IDF Constraints)

**Critical Information**: DMA channels have specific requirements imposed by ESP-IDF that differ from non-DMA channels.

#### 1. Fixed Buffer Size Requirement

**ESP-IDF mandates `mem_block_symbols = 1024` for DMA mode**:
- Non-DMA channels: `mem_block_symbols` is the number of on-chip words given to the channel
- DMA channels: **MUST use fixed value of 1024** (ESP-IDF validation requirement)
- Attempting to use calculated values (e.g., 12,304 for 512 LEDs) causes `ESP_ERR_INVALID_ARG` from `rmt_new_tx_channel()`

**Why 1024?**
- ESP-IDF documentation recommends this value for optimal DMA performance
- Represents DMA chunk size (not total capacity like non-DMA mode)
- DMA streams data from DRAM in 1024-symbol chunks
- Reference: [ESP-IDF RMT Documentation](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/peripherals/rmt.html)

**FastLED Implementation**:
```cpp
// channel_driver_rmt.cpp.hpp
fl::size dma_mem_block_symbols = 1024;  // ESP-IDF recommended DMA buffer size
```

This fixed value is automatically applied to all DMA channels - no user configuration needed.

#### 2. Cache Coherency Requirements

**DMA channels require cache synchronization on chips with a data cache** (ESP32-S3):

**Problem**: CPU writes to LED buffer may be cached and not visible to DMA hardware, causing color corruption.

**Solution**: FastLED calls `esp_cache_msync()` before a DMA transmission:
```cpp
// Flush CPU cache to SRAM before DMA reads
esp_cache_msync(buffer_ptr, buffer_size,
    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
```

**Known Issue**: Some ESP-IDF versions return `ESP_ERR_INVALID_ARG` from `esp_cache_msync()` even with properly aligned DMA buffers (`ESP_CACHE_MSYNC_FLAG_UNALIGNED` is passed to relax the check). After the first such error the driver stops calling it and relies on memory barriers (`FL_MEMORY_BARRIER`); a debug message says "Cache sync disabled". It also hides ESP-IDF's own `cache` log tag with `esp_log_level_set("cache", ESP_LOG_NONE)`. If you see color corruption, report it with the IDF version and chip.

**Related Issues**:
- [GitHub Issue #2156](https://github.com/FastLED/FastLED/issues/2156) - DMA buffer size and cache sync
- [ESP-IDF Issue #12564](https://github.com/espressif/esp-idf/issues/12564) - RMT DMA validation
- [ESP-IDF Issue #466](https://github.com/espressif/idf-extra-components/issues/466) - Cache alignment

---

## Network-Aware Channel Management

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

**Implementation**: `network_detector.h`, `network_detector.cpp.hpp`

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

**Configuration Constants** (`common.h`):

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

**Configuration Constants** (`common.h`):

```cpp
// RMT interrupt priority (default: LEVEL3 for all platforms)
#ifndef FL_RMT5_INTERRUPT_LEVEL
#define FL_RMT5_INTERRUPT_LEVEL 3
#endif

// Network-aware interrupt priority (same as normal - LEVEL3)
#ifndef FL_RMT5_INTERRUPT_LEVEL_NETWORK_MODE
#define FL_RMT5_INTERRUPT_LEVEL_NETWORK_MODE 3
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

#define DATA_PIN 5
#define NUM_LEDS 60
CRGB leds[NUM_LEDS];

void setup() {
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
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

Build with `-DFASTLED_RMT_NETWORK_REDUCE_CHANNELS=0`. Existing channels are then
not resized when a network starts or stops. Channels created while one is active
still get up to 3× if every strip fits.

#### Example 3: Custom Memory Block Configuration

Build with `-DFASTLED_RMT_MEM_BLOCKS_NETWORK_MODE=4` to raise the network mode
limit. ESP32-C3/C6/H2 still cap at 2× because of their memory size.

#### Example 4: Interrupt Priority (LEVEL3 on All Platforms)

```cpp
// RMT interrupts operate at LEVEL3 on all platforms
// (No configuration needed - this is the default and only supported level)
#include <FastLED.h>

// RMT operates at LEVEL3 regardless of network state
// Higher priority levels (4+) require assembly ISR handlers (not implemented)
```

#### Example 5: Build Flags

```text
-DFASTLED_RMT_NETWORK_REDUCE_CHANNELS=1   # Fewer channels with full buffers on a network (default)
-DFASTLED_RMT_MEM_BLOCKS_NETWORK_MODE=4   # Use 4× buffering in network mode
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

Add the build flag `-DFL_LOG_LEVEL=2` (the default level compiles out `FL_DBG`) to see network state changes and the
resulting channel count and memory block sizes.

### Platform-Specific Notes

#### ESP32 (Xtensa LX6)
- **Channels**: up to 8, or 2 when network ON
- **Memory**: 512 words shared by all channels, 64 per block
- **Interrupt Priority**: Remains LEVEL3 (assembly support needed for boost)
- **DMA Support**: Not available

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

1. **DMA** (automatic): on the ESP32-S3 the first long strip takes the single DMA
   channel, which costs one 48-word on-chip block; other strips use non-DMA.

2. **Reserve external memory** (if you control USB CDC or other RMT usage):
   ```cpp
   #include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"

   // If USB CDC uses 48 words, tell the memory manager
   fl::RmtMemoryManager::instance().reserveExternalMemory(48, 0);
   ```
   This ensures accurate memory accounting when external code uses RMT.

3. **Reduce LED count or channels**:
   - Fewer LEDs → potentially 1× buffering instead of 2×
   - Fewer channels → less total memory consumption

4. **Disable network features during initialization**:
   Network mode allows up to 3× buffering (144 words per channel). To keep the 2× limit:
   ```text
   -DFASTLED_RMT_MEM_BLOCKS_NETWORK_MODE=2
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

## Files

| File | Description |
|------|-------------|
| `channel_driver_rmt.{h,cpp.hpp}` | `ChannelEngineRMT` channel driver |
| `bus_traits.h` | `fl::Bus::RMT` binding |
| `idf5_clockless.h` | `ClocklessIdf5` controller used by `addLeds` |
| `common.h`, `config.h` | Configuration macros |
| `rmt_memory_manager.{h,cpp.hpp}` | RMT memory accounting |
| `network_detector.{h,cpp.hpp}`, `network_state_tracker.{h,cpp.hpp}` | Network activity detection |
| `buffer_pool.{h,cpp.hpp}` | TX buffer pool |
| `rmt5_peripheral_esp.{h,cpp.hpp}`, `irmt5_peripheral.h` | ESP-IDF peripheral layer |

## References

- `../README_RMT_WIFI_ROBUSTNESS.md` - earlier Wi-Fi analysis
- `RMT_RESEARCH.md` - research notes
- ESP-IDF RMT documentation: https://docs.espressif.com/projects/esp-idf/en/latest/api-reference/peripherals/rmt.html
