/// @file fl/system/serial_config.h
/// @brief Portable serial ring-buffer and USB-CDC TX-timeout configuration helpers.
///
/// Header-only inline wrappers that configure platform-specific Arduino Serial
/// options where supported and compile to no-ops everywhere else, keeping sketch
/// code free of platform `#ifdef` guards and avoiding extra link dependencies
/// on constrained targets (e.g., AVR Blink).

#pragma once

#include "fl/stl/cstddef.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
// IWYU pragma: begin_keep
#include "platforms/is_platform.h"
// IWYU pragma: end_keep

#if defined(ARDUINO) && (defined(FL_IS_ESP32) || (defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT))
// IWYU pragma: begin_keep
#include "fl/system/arduino.h"
// IWYU pragma: end_keep
#endif

namespace fl {

#if defined(FL_IS_ESP32)
namespace platforms {
void serial_set_tx_timeout_ms(u32 timeoutMs) FL_NO_EXCEPT;
}  // namespace platforms
#endif

/// Configure platform Serial RX/TX ring buffer sizes before `fl::serial_begin()`.
/// Supported on ESP32 Arduino targets (except ESP32-S2 USBCDC); no-op elsewhere.
inline void serial_set_buffer_sizes(size_t rxBytes, size_t txBytes) FL_NO_EXCEPT {
#if defined(ARDUINO) && defined(FL_IS_ESP32) && !defined(FL_IS_ESP_32S2)
    ::Serial.setRxBufferSize(rxBytes);  // ok serial - platform wrapper in fl/system
    ::Serial.setTxBufferSize(txBytes);  // ok serial - platform wrapper in fl/system
#else
    (void)rxBytes;
    (void)txBytes;
#endif
}

/// Configure USB-CDC / USB-Serial-JTAG TX blocking timeout (milliseconds) on
/// targets that support it. Setting 0 makes writes drop instead of stalling
/// when headless; setting >0 prevents truncation of long frames once a host is
/// attached. No-op elsewhere.
inline void serial_set_tx_timeout_ms(u32 timeoutMs) FL_NO_EXCEPT {
#if defined(ARDUINO) && defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
    ::Serial.setTxTimeoutMs(timeoutMs);  // ok serial - platform wrapper in fl/system
#elif defined(FL_IS_ESP32)
    fl::platforms::serial_set_tx_timeout_ms(timeoutMs);
#else
    (void)timeoutMs;
#endif
}

}  // namespace fl
