// IWYU pragma: private

/// @file _build.hpp
/// @brief Unity build header for platforms\stub/ directory
/// Includes all implementation files in alphabetical order

#include "platforms/stub/Arduino.cpp.hpp"
#include "platforms/stub/fastspi_stub_generic.cpp.hpp"
#include "platforms/stub/fs_stub.cpp.hpp"
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING
#include "platforms/stub/host_resolver.cpp.hpp"
#endif
#include "platforms/stub/led_sysdefs_stub.cpp.hpp"
#ifdef FASTLED_HAS_NETWORKING
#include "platforms/stub/openssl_loader.cpp.hpp"
#endif
#include "platforms/stub/platform_time.cpp.hpp"
#include "platforms/stub/spi_16_stub.cpp.hpp"
#include "platforms/stub/spi_1_stub.cpp.hpp"
#include "platforms/stub/spi_2_stub.cpp.hpp"
#include "platforms/stub/spi_4_stub.cpp.hpp"
#include "platforms/stub/spi_8_stub.cpp.hpp"
#include "platforms/stub/spi_hw_manager_stub.cpp.hpp"
#include "platforms/stub/stub_gpio.cpp.hpp"
#include "platforms/stub/time_stub.cpp.hpp"

#ifdef FASTLED_HAS_NETWORKING
#include "platforms/stub/tls_stream.cpp.hpp"
#endif
