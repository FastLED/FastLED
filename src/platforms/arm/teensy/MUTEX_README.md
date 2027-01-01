# Teensy Mutex Implementation

## Overview

Teensy has **no real mutex** today. On every Teensy board, `fl::mutex` and `fl::recursive_mutex` map to the single-threaded fake implementation in `platforms/stub/mutex_stub_noop.h` (see `platforms/mutex.h`), and `FASTLED_MULTITHREADED` is `0`.

The fake mutex tracks lock state and asserts on misuse (for example locking a non-recursive mutex twice). It does **not** protect data shared between threads or with interrupts.

FreeRTOS and TeensyThreads are not auto-detected. There are no `fl::MutexTeensy` or `fl::RecursiveMutexTeensy` classes; an earlier version of this document described them.

## Usage

```cpp
#include <FastLED.h>
#include "fl/stl/mutex.h"

fl::mutex gMutex;

void criticalSection() {
    fl::unique_lock<fl::mutex> lock(gMutex);  // no thread safety on Teensy
    // ...
}
```

If you run a threading library on Teensy, use that library's own mutex to guard your LED data.

## Semaphores

`semaphore_teensy.h` provides a counting semaphore built on interrupt control.

## See Also

- [`fl/stl/mutex.h`](../../../fl/stl/mutex.h)
