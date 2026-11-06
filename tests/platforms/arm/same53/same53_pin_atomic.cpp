// This target is compiled without the shared PCH and with the real mode define.
#if !defined(FAST_SPI_INTERRUPTS_WRITE_PINS) || FAST_SPI_INTERRUPTS_WRITE_PINS != 1
#error "ClearCore atomic target requires the real interrupt-safe build mode"
#endif
#ifdef __INC_PLATFORMS_SHARED_SPI_BITBANG_GENERIC_SOFTWARE_SPI_H
#error "generic SPI must not be parsed by a shared PCH before this mode"
#endif
#include "FastLED.h"
#define same53_test same53_atomic_test
#include "tests/platforms/arm/same53/same53_pin_fixture.h"
#undef same53_test
