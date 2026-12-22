#pragma once

// IWYU pragma: private

// Library half of the Arduino-ESP32 startup replacement (#4892). A copy of
// loopTask()/app_main() from cores/esp32/main.cpp (identical in 3.3.2-3.3.12)
// that differs only where it would name Serial0: the UART0 default pins are
// set when HardwareSerial is linked, and the HWCDC event still runs when it is
// not. Only the C HAL is included; Arduino objects are reached through
// address-only weak references, so nothing here extracts a core object.
//
// A weak redeclaration weakens every reference in the same object file, so no
// other code in this unity object may use the symbols declared weak below
// (enforced by ci/tests/test_esp32_lazy_serial0.py).

// ok no namespace fl

#include "platforms/esp/is_esp.h"  // ok platform headers
#include "platforms/esp/32/esp32_lazy_serial0_gate.h"
#include "platforms/esp/32/esp32_usb_cdc_tx_timeout.h"

#if (defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && \
     defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT) || \
    FL_ESP32_ARDUINO_LAZY_SERIAL0
#include "fl/stl/compiler_control.h"
#include "fl/stl/has_include.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
// IWYU pragma: begin_keep
#if FL_HAS_INCLUDE(<sdkconfig.h>)
#include <sdkconfig.h>  // ok include
#endif
#if FL_HAS_INCLUDE(<esp_arduino_version.h>)
#include <esp_arduino_version.h>  // ok include
#endif
#if FL_HAS_INCLUDE(<esp_idf_version.h>)
#include <esp_idf_version.h>  // ok include
#endif
#if FL_HAS_INCLUDE(<soc/soc_caps.h>)
#include <soc/soc_caps.h>  // ok include
#endif
#if defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && \
    defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT && \
    FL_HAS_INCLUDE(<esp_private/startup_internal.h>)
#include <esp_private/startup_internal.h>  // ok include
#endif
// IWYU pragma: end_keep
#endif

#if FL_ESP32_ARDUINO_LAZY_SERIAL0
// IWYU pragma: begin_keep
#include <esp32-hal.h>          // ok include
#include <chip-debug-report.h>  // ok include
#include <esp_task_wdt.h>       // ok include
#include <soc/rtc.h>            // ok include
#include <soc/uart_pins.h>      // ok include
// IWYU pragma: end_keep
#endif

#if defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && \
    defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT

#if defined(ESP_ARDUINO_VERSION) && defined(ESP_ARDUINO_VERSION_VAL) && \
    ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(3, 0, 0)
#define FL_ESP32_USB_CDC_ARDUINO_3X 1
#else
#define FL_ESP32_USB_CDC_ARDUINO_3X 0
#endif

#if defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE && \
    ((defined(SOC_USB_SERIAL_JTAG_SUPPORTED) && SOC_USB_SERIAL_JTAG_SUPPORTED) || \
     defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32S3))
#define FL_ESP32_USB_CDC_CAP_HWCDC 1
#else
#define FL_ESP32_USB_CDC_CAP_HWCDC 0
#endif

#if (!defined(ARDUINO_USB_MODE) || !ARDUINO_USB_MODE) && \
    ((defined(CONFIG_TINYUSB_CDC_ENABLED) && CONFIG_TINYUSB_CDC_ENABLED) || \
     (defined(SOC_USB_OTG_SUPPORTED) && SOC_USB_OTG_SUPPORTED))
#define FL_ESP32_USB_CDC_CAP_USBCDC 1
#else
#define FL_ESP32_USB_CDC_CAP_USBCDC 0
#endif

// Distinct weak declarations with exact Itanium C++ ABI mangling for both
// uint32_t representations (`unsigned` vs `unsigned long` across toolchains).
// Overload resolution on `__UINT32_TYPE__` selects ONLY the active ABI symbol
// so the unused spelling is never emitted into the object file.
using flAbiUInt = unsigned;
using flAbiULong = unsigned long;
#if FL_ESP32_USB_CDC_CAP_HWCDC
#if FL_ESP32_USB_CDC_ARDUINO_3X
#define FL_ESP32_HAS_WEAK_HWCDC_OBJ 1
extern "C" FL_LINK_WEAK char flHwcdcSerialObject __asm__("HWCDCSerial");
#else
extern "C" FL_LINK_WEAK char flLegacyHwcdcSerialObject __asm__("Serial");
#endif
extern "C" FL_LINK_WEAK void flHwcdcSetTxTimeoutMsUInt(void* self, flAbiUInt timeout)
    __asm__("_ZN5HWCDC14setTxTimeoutMsEj");
extern "C" FL_LINK_WEAK void flHwcdcSetTxTimeoutMsULong(void* self, flAbiULong timeout)
    __asm__("_ZN5HWCDC14setTxTimeoutMsEm");
#endif

#if FL_ESP32_USB_CDC_CAP_USBCDC
#if FL_ESP32_USB_CDC_ARDUINO_3X
extern "C" FL_LINK_WEAK char flUsbCdcSerialObject __asm__("USBSerial");
#else
extern "C" FL_LINK_WEAK char flLegacyUsbCdcSerialObject __asm__("Serial");
#endif
extern "C" FL_LINK_WEAK void flUsbCdcSetTxTimeoutMsUInt(void* self, flAbiUInt timeout)
    __asm__("_ZN6USBCDC14setTxTimeoutMsEj");
extern "C" FL_LINK_WEAK void flUsbCdcSetTxTimeoutMsULong(void* self, flAbiULong timeout)
    __asm__("_ZN6USBCDC14setTxTimeoutMsEm");
#endif

namespace {

using flSdkUint32 = __UINT32_TYPE__;

#if FL_ESP32_USB_CDC_CAP_HWCDC
inline void flInvokeHwcdcSetTxTimeoutMs(void* self, flAbiUInt timeout) FL_NO_EXCEPT {
    if (flHwcdcSetTxTimeoutMsUInt) {
        flHwcdcSetTxTimeoutMsUInt(self, timeout);
    }
}
inline void flInvokeHwcdcSetTxTimeoutMs(void* self, flAbiULong timeout) FL_NO_EXCEPT {
    if (flHwcdcSetTxTimeoutMsULong) {
        flHwcdcSetTxTimeoutMsULong(self, timeout);
    }
}
#endif

#if FL_ESP32_USB_CDC_CAP_USBCDC
inline void flInvokeUsbCdcSetTxTimeoutMs(void* self, flAbiUInt timeout) FL_NO_EXCEPT {
    if (flUsbCdcSetTxTimeoutMsUInt) {
        flUsbCdcSetTxTimeoutMsUInt(self, timeout);
    }
}
inline void flInvokeUsbCdcSetTxTimeoutMs(void* self, flAbiULong timeout) FL_NO_EXCEPT {
    if (flUsbCdcSetTxTimeoutMsULong) {
        flUsbCdcSetTxTimeoutMsULong(self, timeout);
    }
}
#endif

}  // namespace

extern "C" FL_LINK_WEAK fl::u32 fl_esp32_usb_cdc_tx_timeout_ms(void) FL_NO_EXCEPT;

extern "C" void fl_esp32_arduino_cap_usb_cdc_tx_timeout(fl::u32 timeout_ms) FL_NO_EXCEPT {
    const flSdkUint32 sdkTimeout = static_cast<flSdkUint32>(timeout_ms);
#if FL_ESP32_USB_CDC_CAP_HWCDC
#if FL_ESP32_USB_CDC_ARDUINO_3X
    if (&flHwcdcSerialObject) {
        flInvokeHwcdcSetTxTimeoutMs(&flHwcdcSerialObject, sdkTimeout);
    }
#else
    if (&flLegacyHwcdcSerialObject) {
        flInvokeHwcdcSetTxTimeoutMs(&flLegacyHwcdcSerialObject, sdkTimeout);
    }
#endif
#elif FL_ESP32_USB_CDC_CAP_USBCDC
#if FL_ESP32_USB_CDC_ARDUINO_3X
    if (&flUsbCdcSerialObject) {
        flInvokeUsbCdcSetTxTimeoutMs(&flUsbCdcSerialObject, sdkTimeout);
    }
#else
    if (&flLegacyUsbCdcSerialObject) {
        flInvokeUsbCdcSetTxTimeoutMs(&flLegacyUsbCdcSerialObject, sdkTimeout);
    }
#endif
#else
    (void)sdkTimeout;
#endif
}

// Register an ESP-IDF system startup hook that runs AFTER all C++ global
// constructors (including USBCDC USBSerial(0)) and BEFORE app_main()/setup().
// This covers Arduino-ESP32 2.0.x (IDF 4.4), 3.x (IDF 5.x, both HWCDC and
// USBCDC), 4.0+ (IDF 6.x), FL_ESP32_STOCK_ARDUINO_MAIN=1, and user-defined
// init()/app_main() without colliding with any sketch symbol or pulling
// HWCDC/USBCDC into sketches that do not use Serial.
#if defined(ESP_SYSTEM_INIT_FN)
#if defined(ESP_SYSTEM_INIT_STAGE_SECONDARY)
// ESP-IDF 5.3+ / 6.x: staged 4-arg form, returns esp_err_t.
ESP_SYSTEM_INIT_FN(fl_usb_cdc_tx_timeout, SECONDARY, 1u, 200) {
    fl_esp32_arduino_cap_usb_cdc_tx_timeout(
        fl_esp32_usb_cdc_tx_timeout_ms
            ? fl_esp32_usb_cdc_tx_timeout_ms()
            : static_cast<fl::u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS));
    return ESP_OK;
}
#elif defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
// ESP-IDF 5.0-5.2 (Arduino-ESP32 3.0.x): 3-arg prioritized form, returns esp_err_t.
ESP_SYSTEM_INIT_FN(fl_usb_cdc_tx_timeout, 1u, 200) {
    fl_esp32_arduino_cap_usb_cdc_tx_timeout(
        fl_esp32_usb_cdc_tx_timeout_ms
            ? fl_esp32_usb_cdc_tx_timeout_ms()
            : static_cast<fl::u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS));
    return ESP_OK;
}
#else
// ESP-IDF 4.4 (Arduino-ESP32 2.0.x): 2-arg form, returns void.
ESP_SYSTEM_INIT_FN(fl_usb_cdc_tx_timeout, 1u) {
    fl_esp32_arduino_cap_usb_cdc_tx_timeout(
        fl_esp32_usb_cdc_tx_timeout_ms
            ? fl_esp32_usb_cdc_tx_timeout_ms()
            : static_cast<fl::u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS));
}
#endif
#endif

#endif  // defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && ARDUINO_USB_CDC_ON_BOOT

#if FL_ESP32_ARDUINO_LAZY_SERIAL0

#ifndef ARDUINO_LOOP_STACK_SIZE
#ifndef CONFIG_ARDUINO_LOOP_STACK_SIZE
#define ARDUINO_LOOP_STACK_SIZE 8192
#else
#define ARDUINO_LOOP_STACK_SIZE CONFIG_ARDUINO_LOOP_STACK_SIZE
#endif
#endif

// HardwareSerial.h's default UART0 pins; no variant overrides them, and they
// equal the SDK's U0RXD/U0TXD on every target.
#ifndef SOC_RX0
#define SOC_RX0 U0RXD_GPIO_NUM
#endif
#ifndef SOC_TX0
#define SOC_TX0 U0TXD_GPIO_NUM
#endif

// Arduino.h declares this C startup hook; keep the Arduino-only dependency
// local instead of importing Arduino.h through shared heap/system code.
extern "C" void initArduino(void);

void setup(void);
void loop(void);

extern TaskHandle_t loopTaskHandle;
extern bool loopTaskWDTEnabled;

// Sketch overrides (SET_LOOP_TASK_STACK_SIZE and friends). Stock defines weak
// defaults in main.o; a strong reference here would extract it.
FL_LINK_WEAK size_t getArduinoLoopTaskStackSize(void);
FL_LINK_WEAK bool shouldPrintChipDebugReport(void);
FL_LINK_WEAK fl::u64 getArduinoSetupWaitTime_ms(void);

// Defined in HardwareSerial.cpp: non-null exactly when Serial0 is linked,
// and HardwareSerial.cpp in turn links the UART HAL's uartSetPins.
FL_LINK_WEAK void serialEventRun(void);
extern "C" FL_LINK_WEAK bool uartSetPins(fl::u8 uart_num, fl::i8 rxPin, fl::i8 txPin,
                                         fl::i8 ctsPin, fl::i8 rtsPin);

#if ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT && SOC_USB_SERIAL_JTAG_SUPPORTED
// HWCDC.cpp's instance and its available(); the call passes the instance as
// `this`, exactly as the member call does.
#define FL_ESP32_LAZY_SERIAL0_HWCDC 1
FL_LINK_WEAK void HWCDCSerialEvent(void);
// Distinct name, same symbol: HWCDC.h may already declare the real object here.
#if !defined(FL_ESP32_HAS_WEAK_HWCDC_OBJ)
extern "C" FL_LINK_WEAK char flHwcdcSerialObject __asm__("HWCDCSerial");
#endif
extern "C" FL_LINK_WEAK int flHwcdcAvailable(void* self) __asm__("_ZN5HWCDC9availableEv");
#else
#define FL_ESP32_LAZY_SERIAL0_HWCDC 0
#endif

namespace {

#if CONFIG_FREERTOS_UNICORE
void flYieldIfNecessary() FL_NO_EXCEPT {
    static fl::u64 lastYield = 0;
    fl::u64 now = millis();
    if ((now - lastYield) > 2000) {
        lastYield = now;
        vTaskDelay(5);
    }
}
#endif

bool flShouldPrintChipDebugReport() FL_NO_EXCEPT {
    return shouldPrintChipDebugReport ? shouldPrintChipDebugReport() : false;
}

void flSerialEventRun() FL_NO_EXCEPT {
    if (serialEventRun) {
        serialEventRun();  // Stock path; also dispatches the HWCDC event.
        return;
    }
#if FL_ESP32_LAZY_SERIAL0_HWCDC
    if (HWCDCSerialEvent && &flHwcdcSerialObject && flHwcdcAvailable &&
        flHwcdcAvailable(&flHwcdcSerialObject) > 0) {
        HWCDCSerialEvent();
    }
#endif
}

void flLoopTask(void*) FL_NO_EXCEPT {
    delay(getArduinoSetupWaitTime_ms ? getArduinoSetupWaitTime_ms() : 0);
#if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_DEBUG
    printBeforeSetupInfo();
#else
    if (flShouldPrintChipDebugReport()) {
        printBeforeSetupInfo();
    }
#endif
    // Stock: Serial0.setPins(gpioNumberToDigitalPin(SOC_RX0), ...TX0). setPins
    // maps back to GPIO numbers, so this is uartSetPins(0, SOC_RX0, SOC_TX0).
    // The parentheses keep io_pin_remap.h's macro from remapping them again.
    if (serialEventRun && uartSetPins) {
        (uartSetPins)(0, SOC_RX0, SOC_TX0, -1, -1);
    }
#if FL_ESP32_LAZY_SERIAL0_HWCDC
    // Cap HWCDC TX timeout before setup() when the sketch linked HWCDCSerial;
    // HWCDC::begin() preserves tx_timeout_ms, and setup() can still override.
    fl_esp32_arduino_cap_usb_cdc_tx_timeout(
        fl_esp32_usb_cdc_tx_timeout_ms
            ? fl_esp32_usb_cdc_tx_timeout_ms()
            : static_cast<fl::u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS));
#endif
    setup();
#if ARDUHAL_LOG_LEVEL >= ARDUHAL_LOG_LEVEL_DEBUG
    printAfterSetupInfo();
#else
    if (flShouldPrintChipDebugReport()) {
        printAfterSetupInfo();
    }
#endif
    for (;;) {
#if CONFIG_FREERTOS_UNICORE
        flYieldIfNecessary();
#endif
        if (loopTaskWDTEnabled) {
            esp_task_wdt_reset();
        }
        loop();
        flSerialEventRun();
    }
}

}  // namespace

extern "C" void fl_esp32_arduino_app_main(void) FL_NO_EXCEPT {
#ifdef F_XTAL_MHZ
#if !CONFIG_IDF_TARGET_ESP32S2
    rtc_clk_xtal_freq_update((rtc_xtal_freq_t)F_XTAL_MHZ);
    rtc_clk_cpu_freq_set_xtal();
#endif
#endif
#ifdef F_CPU
    setCpuFrequencyMhz(F_CPU / 1000000);
#endif
    // Native USB-on-boot startup needs the USB class objects; the gate leaves
    // those builds on the stock main.cpp.
    loopTaskWDTEnabled = false;
    initArduino();
    xTaskCreateUniversal(flLoopTask, "loopTask",
                         getArduinoLoopTaskStackSize ? getArduinoLoopTaskStackSize()
                                                     : ARDUINO_LOOP_STACK_SIZE,
                         NULL, 1, &loopTaskHandle, ARDUINO_RUNNING_CORE);
}

#endif  // FL_ESP32_ARDUINO_LAZY_SERIAL0
