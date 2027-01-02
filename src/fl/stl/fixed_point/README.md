# Fixed-Point Arithmetic Library

The fixed-point types live in `src/fl/math/fixed_point/`, not in this directory. See [`fl/math/fixed_point/README.md`](../../math/fixed_point/README.md) for the full guide.

```cpp
#include <FastLED.h>                // include first: fixed_point.h does not compile on its own
#include "fl/math/fixed_point.h"         // sfixed_integer / ufixed_integer and free-function math
#include "fl/math/fixed_point/s16x16.h"  // or a single concrete type
```
