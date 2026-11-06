// Default production policy: the caller owns the whole port while streaming.
#ifdef FAST_SPI_INTERRUPTS_WRITE_PINS
#error "default ClearCore stream test must not force the atomic variant"
#endif
#include "tests/platforms/arm/same53/same53_pin_fixture.h"
