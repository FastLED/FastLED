# Static pin customization in generic software SPI

This note describes the internal `BitbangPin` contract used by
`GenericSoftwareSPIOutput`. It does not define a new public pin API and does not
apply to runtime SPI engines that use their own GPIO providers.

## Custom `hi()` / `lo()` methods

Platform `BitbangPin` specializations write GPIO set/clear registers directly
for a pin whose zero-argument `hi()` and `lo()` are the hardware base's own.
A `FastPin<PIN>` that replaces either method is detected at compile time
(`fl::bitbangPinAccess()` in `bitbang_pin.h`, compares function identities), and
the generic writer then drives it through its `hi()` and `lo()`, without
whole-port snapshot or streaming paths. This was fixed in
[#5436](https://github.com/FastLED/FastLED/pull/5436)
(issue [#5122](https://github.com/FastLED/FastLED/issues/5122)).

Two opt-out builds can still bypass a custom pin. Supply the explicit policy
below if you use either:

- ESP32 built with `FL_ESP32_ENABLE_FAST_SOFTWARE_SPI=0` can bypass a custom
  clock pin.
- AVR built with `FL_AVR_ENABLE_FAST_SOFTWARE_SPI=0` has no `BitbangPin`
  specialization, so overrides are not detected and whole-port bulk writes can
  bypass both custom data and custom clock methods.

## Supplying your own pin policy

An integration whose GPIO semantics need something else can supply a matching
`BitbangPin` policy. Declare the full specialization before the policy or its SPI
writer is first instantiated. The pin specialization itself must already be
valid for that platform; this does not permit redefining an existing platform
specialization or make virtual pin numbers work in unrelated channel APIs.
The same explicit policy must be visible in every translation unit that
instantiates that writer; put it in a common integration header included before
SPI use to avoid inconsistent definitions and an ODR violation.

For example, with the integration's compile-time pin constant
`kApplicationPin` and its custom `FastPin` already declared:

```cpp
namespace fl {
template <>
struct BitbangPin<FastPin<kApplicationPin>>
    : BitbangPinDefaults<FastPin<kApplicationPin>> {
    static constexpr bool kAtomicWrite = true;
    static constexpr bool kRequiresPinWrites = true;
    static constexpr bool kTwoWriteStream = false;
};
} // namespace fl
```

`BitbangPinDefaults::write()` calls the selected pin's `hi()` or `lo()`.
The flags above ask the generic writer to use per-pin operations rather than
whole-port snapshots or two-write streaming. Apply the policy to each custom
pin whose operations need this treatment, including a custom clock pin.
In the per-pin path, clock transitions call `FastPin<CLOCK_PIN>::hi()` and
`lo()` directly, unless the clock policy sets `kEsp32LegacyWriteBit`. The ESP32
platform policy sets it when built with `FL_ESP32_ENABLE_FAST_SOFTWARE_SPI=0`,
and that legacy writer makes the falling clock edge
with `toggle()`, so a custom clock still matched by the ESP32 policy can bypass
its `lo()` override. The example policy above inherits
`kEsp32LegacyWriteBit = false` from `BitbangPinDefaults` and avoids that path.
A custom clock policy also prevents the bulk paths from bypassing the clock
calls. On most platforms it also selects the clock delay implementation,
because the writer calls the clock policy's `delay()`. Teensy 4
(`FL_IS_TEENSY_4X`) is the exception: its writer calls `delayNanoseconds()`
directly, so the clock policy's `delay()` is not used there.
Here `kAtomicWrite` is a writer-selection property, **not** a guarantee that the
integration's GPIO implementation is atomic or synchronized.

Keep the default conservative latency metadata unless it has been measured for
the custom operations. Except on Teensy 4, where the writer's
`delayNanoseconds()` timing is fixed, inheriting the default policy also uses
its generic `fl::delaycycles()` path rather than a platform policy's
specialized timing implementation. Do not
copy native streaming or timing hints merely because the custom pin derives
from the same hardware class. Validate logical edges and unrelated-pin
preservation in tests, then validate electrical polarity and timing on the
actual board before claiming a rate or enabling a hardware optimization.

The relevant implementation is
[`bitbang_pin.h`](../src/platforms/shared/spi_bitbang/bitbang_pin.h), with writer
selection in
[`generic_software_spi.h`](../src/platforms/shared/spi_bitbang/generic_software_spi.h).
