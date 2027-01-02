# ESP32 UART ISR/FreeRTOS Boundary Architecture

## Overview

This document explains the **real architecture** of ESP-IDF UART at the driver/ISR/FreeRTOS boundary—not Arduino-level hand-waving.

The ESP32 UART driver sits at the boundary between:
- **Hardware** (UART peripheral, FIFO, DMA)
- **ISR** (Interrupt Service Routine in IRAM or flash)
- **FreeRTOS** (Task scheduling, queues, critical sections)
- **Application** (Your code calling uart_read_bytes/uart_write_bytes)

---

## Critical Parameters

When you call:
```cpp
uart_driver_install(
    port,
    rx_buf_size,      // 1️⃣ RX ring buffer
    tx_buf_size,      // 2️⃣ TX ring buffer
    queue_size,       // 3️⃣ Event queue
    queue_handle,     // 4️⃣ Queue handle
    intr_flags        // 5️⃣ Interrupt flags (THE CRITICAL ONE)
);
```

Two parameters control ISR behavior:
- **Event queue** (3️⃣/4️⃣) - How ISR communicates with your task
- **Interrupt flags** (5️⃣) - How/when the ISR is allowed to run

---

## 1️⃣ Event Queue - ISR → Task Communication

### What It Actually Is

The **event queue** is a **FreeRTOS queue** that the UART **ISR posts messages into**.

Messages are of type `uart_event_t`:
```c
typedef enum {
    UART_DATA,        // RX data available
    UART_FIFO_OVF,    // Hardware FIFO overflow
    UART_BUFFER_FULL, // Driver ring buffer full
    UART_BREAK,       // Break detected
    UART_PARITY_ERR,  // Parity error
    UART_FRAME_ERR    // Frame error
} uart_event_type_t;

typedef struct {
    uart_event_type_t type;
    size_t size;
} uart_event_t;
```

### The Communication Flow

```
UART HW Interrupt
    ↓
UART ISR (ESP-IDF)
    ↓
xQueueSendFromISR(uart_event_queue)
    ↓
Your FreeRTOS Task receives uart_event_t
    ↓
xQueueReceive(uart_queue, &evt, timeout)
```

### What Happens When You Pass `0, NULL`

```cpp
0,    // No event queue
NULL, // No event queue handle
```

This means:
- ❌ **No UART events delivered to tasks**
- ❌ **No overflow/error notifications**
- ❌ **No "data arrived" events**

But importantly:
- ✅ **RX/TX still works** (ring buffers still function)
- ✅ **`uart_read_bytes()` still works** (polling mode)
- ✅ **Lower ISR overhead** (no queue operations)

You are saying:
> "I will poll or block on reads myself. Don't notify me."

### When You SHOULD Use Event Queue

Use it when:
- ✅ Event-driven RX task (react to data arrival)
- ✅ Need overflow diagnostics
- ✅ Want to react to framing/parity errors
- ✅ Building a modem/AT command parser

Typical pattern:
```c
QueueHandle_t uart_queue;
uart_driver_install(UART_NUM_0, 256, 256, 10, &uart_queue, flags);

uart_event_t evt;
while (1) {
    if (xQueueReceive(uart_queue, &evt, portMAX_DELAY)) {
        switch (evt.type) {
            case UART_DATA:
                // Read evt.size bytes
                break;
            case UART_FIFO_OVF:
                // Handle overflow
                break;
        }
    }
}
```

### When You Should NOT Use It (Our Case)

Don't use it when:
- ✅ You already own the scheduling (FastLED loop)
- ✅ Tight loops/DMA draining
- ✅ Don't want ISR → queue latency
- ✅ Want minimal ISR overhead (debug UART)

**For debug/console UART: Skipping the queue is correct.**

---

## 2️⃣ Interrupt Flags - THE CRITICAL PARAMETER

The last parameter controls **how the UART ISR is registered** with the ESP32 interrupt controller:

```cpp
intr_flags  // How survivable your ISR is under load
```

This directly affects:
- ✅ ISR priority (can it preempt other interrupts?)
- ✅ Whether it runs when flash cache is disabled
- ✅ Whether it runs during Wi-Fi critical sections

### The Fragile Default (DON'T USE)

```cpp
0  // Default = ESP_INTR_FLAG_LEVEL1
```

This means:
- ❌ **Lowest priority** (can be masked by everything)
- ❌ **Cannot run when flash cache is disabled** (ISR code in flash)
- ❌ **Subject to Wi-Fi/BLE interrupt blocking**
- ❌ **Can lose data during SPI flash operations**

**Result:** Your debug prints vanish when you need them most.

### ESP32 Reality Check

ESP32 does:
- 🔥 Cache disables during flash writes
- 🔥 Long Wi-Fi critical sections (>10ms)
- 🔥 Flash reads in foreground tasks
- 🔥 FreeRTOS scheduler stalls

Without proper ISR configuration:
- ❌ FIFO overflow
- ❌ "Mysterious UART gaps"
- ❌ Debug prints during crash = nothing
- ❌ Corrupted binary streams

### The Robust Configuration (USE THIS)

```cpp
ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL1  // console
ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL3  // data port, no RMT output running
```

#### ESP_INTR_FLAG_IRAM (0x400)
**Purpose:** Place ISR in IRAM (internal RAM)

**Effect:**
- ✅ ISR runs **even when flash cache is disabled**
- ✅ No gaps during SPI flash operations
- ✅ Debug prints work during OTA updates
- ✅ Essential for "never drop bytes" designs

**Without IRAM:**
```
[Your code triggers flash write]
    ↓
Flash cache disabled
    ↓
UART interrupt fires
    ↓
ISR code in flash → CANNOT EXECUTE
    ↓
UART FIFO overflows → BYTES LOST
```

**With IRAM:**
```
[Your code triggers flash write]
    ↓
Flash cache disabled
    ↓
UART interrupt fires
    ↓
ISR code in IRAM → EXECUTES NORMALLY
    ↓
Bytes safely moved to ring buffer
```

#### ESP_INTR_FLAG_LEVEL1-5
**Purpose:** Set ISR scheduling priority

| Level   | Priority | Use Case                    |
|---------|----------|-----------------------------|
| LEVEL1  | Lowest   | ✅ **Console UART** (lets RMT level 3 preempt it) |
| LEVEL2  | Low      | Background tasks            |
| LEVEL3  | Medium   | Data UART when no RMT output is running |
| LEVEL4  | High     | Time-critical sensors       |
| LEVEL5  | Highest  | Safety-critical hardware    |

**Keep the console at LEVEL1 when FastLED drives LEDs over RMT.** The RMT refill
interrupt runs at level 3. A level-3 UART interrupt cannot be preempted by it, so
console traffic can corrupt LED output. Use LEVEL3 only for a data port that
matters more than RMT timing.

### FastLED's Console UART

FastLED's console opens UART0 with `UartConfig::minimal()`: level 1, ISR in
flash, no event queue, 256-byte buffers. `UartConfig` defaults to the same. Level
1 lets the RMT level-3 interrupt preempt console traffic. To keep the console
working during flash operations, add `UartIntrFlags::IRAM` and stay at level 1.
`UartConfig::reliable()` selects level 3 with an IRAM ISR, so do not use it for
the console while RMT drives LEDs.

---

## 3️⃣ How Event Queue + Interrupt Flags Interact

| Configuration           | Behavior                       |
|-------------------------|--------------------------------|
| No queue + LEVEL1       | Console default; loses data during flash operations |
| No queue + IRAM+LEVEL1  | ✅ **Best for console UART**   |
| Queue + LEVEL1          | ❌ Event-driven but lossy      |
| No queue + IRAM+LEVEL3  | ✅ Data port without RMT output |
| Queue + IRAM+LEVEL3     | ✅ Best for diagnostics+safety |

---

## 4️⃣ Buffer Architecture

### The Full Data Path

```
UART Hardware
    ↓
Hardware FIFO (128 bytes)
    ↓
[UART ISR fires when FIFO threshold reached]
    ↓
ISR copies FIFO → RX Ring Buffer (256+ bytes)
    ↓
[ISR posts to event queue if configured]
    ↓
Application calls uart_read_bytes()
    ↓
Reads from RX Ring Buffer
```

### Why Ring Buffers Matter

**Without ring buffer:**
- FIFO overflows after 128 bytes
- ISR must run every ~1.1ms @ 115200 baud
- Extreme timing sensitivity

**With ring buffer:**
- 256+ byte cushion
- ISR can be delayed ~2.2ms
- Much more forgiving

### Buffer Sizing

```cpp
config.rxBufferSize = 256;  // Default
```

**How to calculate:**
```
Bytes/second = baudRate / 10
Bytes/ms = baudRate / 10000

At 115200 baud:
= 11.52 bytes/ms
= ~11520 bytes/second

256 byte buffer = 22ms cushion
512 byte buffer = 44ms cushion
1024 byte buffer = 88ms cushion
```

**Recommendation:**
- Console/debug UART: 256 bytes (default)
- High-speed data: 512-1024 bytes
- Binary protocols: 1024-2048 bytes

---

## 5️⃣ Practical Examples

### Console UART

```cpp
fl::UartConfig config = fl::UartConfig::minimal();
config.intrFlags = fl::UartIntrFlags::IRAM;  // survives flash ops
// minimal() leaves:
//   intrPriority = LEVEL1 (RMT level 3 can preempt it)
//   eventQueueSize = 0 (polling mode)
//   rxBufferSize = 256 (22ms cushion @ 115200)

fl::UartEsp32 uart(config);
```

### High-Reliability Binary Protocol

```cpp
UartConfig config;
config.port = UartPort::UART1;
config.baudRate = 460800;  // High speed
config.intrPriority = UartIntrPriority::LEVEL4;  // Very high priority
config.intrFlags = UartIntrFlags::IRAM;  // IRAM ISR
config.rxBufferSize = 2048;  // Large buffer
config.eventQueueSize = 10;  // Event-driven
config.flowControl = UartFlowControl::RTS_CTS;  // Hardware flow control

UartEsp32 uart(config);
```

**Result:**
- ✅ Very high priority ISR
- ✅ Large buffer for burst data
- ✅ Event-driven RX
- ✅ Hardware flow control prevents overrun

### Low-Overhead (the defaults)

```cpp
UartConfig config = UartConfig::minimal();
// Defaults:
//   intrPriority = LEVEL1 (lowest)
//   intrFlags = NONE (no IRAM)
```

**Result:**
- ⚠️  ISR blocked during flash ops
- ⚠️  Can lose data under load

---

## 6️⃣ ESP32 Variant Differences

### ESP32 Classic
- 3 UART peripherals (UART0/1/2)
- All support full feature set
- UART0 typically console

### ESP32-S3
- 3 UART peripherals
- Better interrupt controller
- IRAM ISR highly recommended

### ESP32-C6 (RISC-V)
- 2 UART peripherals (UART0/1)
- Different interrupt architecture
- IRAM ISR essential

---

## 7️⃣ Debugging ISR Issues

### Symptoms of Fragile ISR Configuration

- ⚠️  "UART data corruption at high load"
- ⚠️  "Debug prints missing during Wi-Fi"
- ⚠️  "Gaps in serial output"
- ⚠️  "FIFO overflow errors"

### Solution Checklist

1. ✅ **Enable IRAM ISR**
   ```cpp
   config.intrFlags = UartIntrFlags::IRAM;
   ```

2. ✅ **Increase ISR priority** (not for the console, and not while RMT drives LEDs)
   ```cpp
   config.intrPriority = UartIntrPriority::LEVEL3;
   ```

3. ✅ **Increase buffer size**
   ```cpp
   config.rxBufferSize = 512;  // or larger
   ```

4. ✅ **Add hardware flow control**
   ```cpp
   config.flowControl = UartFlowControl::RTS_CTS;
   ```

---

## 8️⃣ TL;DR

### For a Robust Debug UART

```cpp
UartConfig config = UartConfig::minimal();
config.intrFlags = UartIntrFlags::IRAM;
// Result:
// - LEVEL1 priority (RMT level 3 can preempt it)
// - IRAM ISR (survives flash ops)
// - No event queue (polling)
// - 256 byte buffers
```

### Why It Matters

- **Event queue** = ISR → FreeRTOS message channel
  - Passing `0, NULL` = "don't notify me, I'll poll" ✅

- **Interrupt flags** = How survivable your ISR is under load
  - `0` = Lowest priority, safest, but **weakest** ❌
  - `ESP_INTR_FLAG_IRAM | LEVEL1` = Console: survives flash ops, yields to RMT ✅
  - `ESP_INTR_FLAG_IRAM | LEVEL3` = Data port with no RMT output running

### The Critical Insight

On ESP32, the **default ISR configuration is dangerously fragile**.

For a debug UART that must not drop output, use:
- ✅ IRAM ISR (ESP_INTR_FLAG_IRAM), so output survives flash operations
- ✅ LEVEL1 while FastLED drives LEDs over RMT, so the level-3 RMT interrupt can preempt it
- LEVEL3 only when no RMT output is running

Without the IRAM ISR, debug prints can vanish during flash operations, exactly when you need them most.

---

## References

- **ESP-IDF UART Driver:** https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/peripherals/uart.html
- **ESP-IDF Interrupt Allocation:** https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/system/intr_alloc.html
- **FreeRTOS Queue Documentation:** https://www.freertos.org/a00018.html
