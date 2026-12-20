#pragma once

// IWYU pragma: private

// ok no namespace fl: forwarding header only
// Keep the legacy include path on the same ATtiny implementation as
// platforms/scale8.h. Direct users now also get fl::scale32by8.
#include "platforms/avr/attiny/math/scale8_attiny.h" // IWYU pragma: export
