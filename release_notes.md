FastLED 3.10.11
=============================
  * **New: `fl::FluidSim` stable-fluids effect** (#5336, #5513, #5794, #5853)
    * The Jos Stam Navier-Stokes solver from the FluidSim example is now a reusable `Fx2d`. It has optional vorticity confinement and runs on fixed-point cells on RISC-V parts without an FPU.
  * **New: time, networking and installation helpers**
    * `fl::time` adds a portable UTC calendar, a NOAA solar ephemeris, a wall clock and the `fl::DuskToDawn` scheduler (#5723). `fl::net::WorldClock` has an ESP32 backend that uses SNTP, IP geolocation and NVS (#5725).
    * FastLED Link remote OTA client (`fl::net::Link`). A sketch that does not use it pays nothing for it (#5548, #5549).
    * ESP32 BLE Wi-Fi provisioning (`fl::net::BleWifi`) with a Web Bluetooth setup page (#5820). BLE now advertises on the RP2350W (#5741).
    * `fl::serial_wait()` waits a bounded time for the serial port; a lint now rejects bare `while(!Serial)` (#5687).
  * **New platforms and chipsets**
    * Espressif ESP32-S31 support (#5490, #5433), native SK6812 RGBW output on Arduino Mega 2560 (#5541), a compile-only WCH CH32V003 skeleton (#5757), an Arduino Nano R4 FastPin table (#5348), and the XIAO nRF52840 Sense now builds and runs (#5913, #5920).
  * **Channels and encoding: less flash, faster `show()`**
    * Typed `add<Bus>()` uses 54% less flash overhead than `addLeds<>` (#5163). Each constant chipset binds one encoder (#5413, #5755).
    * Bulk RGB/RGBW/RGBWW encoding resolves types once per strip, and plain-RGB WS2812 frames encode straight from the `PixelController` (#5358, #5403, #5417, #5508).
    * `FL_CHANNEL_DEFAULT_DRIVERS=0` drops the platform default drivers (#5225).
    * When a driver times out, runs out of memory or fails to submit, its drivers, buffers and the active frame are kept. Incomplete frames are dropped instead of being sent (#5437-#5506).
  * **ESP32 RMT5 / PARLIO / I2S / LCD / SPI**
    * RMT5: `show()` returns asynchronously once every strip is on the wire (#5350). LEDs can still be updating when `show()` returns, so call `FastLED.wait()` before cutting LED power or entering deep sleep. Channels are reused between frames and show overhead is lower on S3 and C6 (#5360, #5366, #5419, #5423, #5676, #5717, #5743). Under Wi-Fi the driver uses fewer channels so each strip keeps a full buffer (#5754). Detached pins are driven LOW (#5523, #5870), and the refill and done callbacks run from RAM (#5807). About 30 fixes keep frames, channels and encoders consistent across failures (#5449-#5470).
    * PARLIO: the TX unit is reused across frames (#5361). Long strips go out in one transfer (#5806, #5922). Clocked strips get setup time and much smaller buffers (#5848), there is an idle-low lead-in on the 16-bit bus (#5765), and the callbacks live in IRAM (#5931).
    * Interrupt callbacks run from RAM, and a link-time check enforces it (#5802). `FL_IRAM` no longer depends on include order (#5934).
    * USB CDC/JTAG console writes are bounded, so a board with no host attached no longer hangs (#5682, #5684, #5688, #5690).
    * When a strip is removed, the LCD and I2S drivers release its pin (#5859). On C5/C6 the VDD_SPI pins are reserved (#5671). On ESP32-C6, SPI no longer sends clockless strips longer than one DMA transfer (#5812).
  * **AVR and 16-bit targets: overflow and stack fixes**
    * The `scale8`, `lut`, `map_range`, upscale, blend, HSV, gradient and `random8` products now stay unsigned or widened where 16-bit `int` used to overflow (#5583-#5663).
    * Many functions use less stack on Uno (#5313, #5352, #5440-#5448, #5511, #5923, #5936). Each controller stores one byte of dither state (#5660), and the `DigitalMultiWrite` lookup tables shrink from 592/1184 B to 17/34 B (#5317).
    * Clockless delays are computed as signed values, so newer versions of GCC compile them (#5954).
  * **Robustness when memory runs out**
    * The STL containers, JSON, the audio FFT, the HTTP parser, the wave grid and the drivers now handle a refused allocation instead of crashing (#5796, #5871, #5878, #5885, #5946, #5948, #5949, #5832).
    * The HTTP parser strictly validates `Content-Length`, chunk sizes and status codes (#5890). `SerialPort::parseInt` and `parseFloat` no longer overflow (#5889). JSON keeps integers wider than 32 bits (#5879).
  * **Other fixes**
    * The hue seam in `hsv2rgb` between Red-Orange and Orange-Yellow is gone (#5724). `fl::sqrt`, `log`, `pow`, `sin`, `cos`, `floor` and `ceil` are correct without libm (#5854, #5866).
    * The power limiter charges for the colour that `showColor()` shows (#5555). Long videos no longer fade out early (#5646, #5648).
    * The RP2350 builds at its rated 150 MHz, so UART can drive WS2812B (#5745). RP multi-lane PIO TX drives its pins (#5429), and Teensy 4 FlexIO/LPUART show paths are guarded (#5498, #5503, #5738).
    * The Wave2D row kernel has SSE2/AVX2/NEON and ESP32-S3 PIE backends (#5744, #5791), and WaveFx reads the grid by rows (#5868).
  * **WASM viewer**
    * Canvas zoom and pan, a pixel inspector, a playback transport, docked logs and terminal, recording and replay of control changes, presets, share links and themes (#5774-#5834).

FastLED 3.10.10
=============================
  * **New: `drawPolygon` in `fl::gfx` (Exact + ABuffer)** (#5269)
    * A new polygon fill primitive runs through the existing Exact and ABuffer pipelines. The AVR TinyGL reference path was fixed at its root, so the same call works on 8-bit targets.
    * The default `MAXN`/`CHUNK` follow the target's stack size instead of its flash tier, so small-stack parts such as STM32F101x6/F102x6 no longer overflow on first use (#5288, #5296, #5298).
    * Exact 28-bit edge division stays correct for very large edges (#5289), and 32-bit population counts stay 32-bit on 16-bit-int platforms (#5291).
  * **Channels: lazy driver bindings and engine worker defaults**
    * `FastLED.enable<Bus>()` binds drivers lazily, so `add(cfg)` no longer links every driver into the sketch (#5207).
    * `addLeds` falls back to the enabled driver when its own driver is disabled, and warns once per second instead of failing silently (#5213).
    * `FL_ENGINE_WORKER_CORE` and `FL_ENGINE_WORKER_PRIORITY` set defaults for engines that honor them, currently the ESP32 LCD/I2S clockless driver. Define them the same way in every translation unit. Unset, `Priority::Auto` stays `High` on that worker (#5054).
    * Named worker priorities no longer cost memory (#5018).
  * **Software SPI: faster on every platform that streams GPIO** (#5083-#5128)
    * Data writes are branch-free and atomic where the hardware has set/clear registers: AVR (#5083), Teensy 4 (#5084), Teensy 3.x K20/K66 (#5097, #5099), Teensy LC (#5102), ESP32 (#5090), ESP8266 (#5021), SAMD21/SAMD51 (#5094, #5095), RP2040 (#5098), RP2350 (#5101), Apollo3 (#5093), nRF52 (#5121), SAM3X (#5118), STM32 (#5115), LPC11/LPC8xx (#5109, #5111), Renesas RA (#5103), MGM240 (#5105).
    * The shared bit-bang writer hoists lane and mask resolution out of the bit loop (#5128), so every platform with a full-port policy benefits.
    * ESP8266 generic bit-bang SPI on ordinary GPIO: the 512-byte bulk path improves from about 3.10 to 5.36 Mbit/s at 80 MHz and 4.42 to 6.66 Mbit/s at 160 MHz. Pairs using GPIO16 remain limited by its slower RTC register.
  * **AVR: native SPI `writeBit` fixes (SM16716)**
    * `writeBit<BIT>` tests the selected bit on USART and SPI0 parts instead of treating any nonzero byte as high.
    * All five native implementations now finish the pending byte and hand the pins to GPIO, so the bit reaches the wire on USART and SPI0 parts (Nano Every) and a pending byte is no longer cut off on classic parts (Uno). These changes were checked against datasheets and in host tests but **not on hardware**; please report SM16716 results.
  * **ESP8266: faster generic bit-bang SPI on ordinary GPIO**
    * The 512-byte bulk path improves from about 3.10 to 5.36 Mbit/s at 80 MHz and 4.42 to 6.66 Mbit/s at 160 MHz. Pairs using GPIO16 remain limited by its slower RTC register.
  * **LPC845 / LPC804: native pin backend and SCT+DMA clockless engine**
    * A native LPC845/LPC804 pin backend replaces the fallback, and forced software pins are honoured (#5261).
    * The LPC845 SCT+DMA clockless engine now drives the wire: the `--pwm-dma-cl` hang is gone and WS2812 loopback decodes on silicon (#5272, #5275).
    * The DMA hub clears and latches every pending `ERRINT`, waits for a leftover frame, and halts SCT+DMA together on a DMA error (#5277, #5283).
  * **ESP32: DMA and PSRAM fixes**
    * RMT5 skips the DMA channel automatically for short strips (#5228), and `FL_RMT5_USE_DMA=0` keeps ESP32-S3 RMT off the 4 KB DMA block (#5166).
    * PARLIO sizes its DMA ring and TX descriptors to the frame instead of a fixed worst case (#5232).
    * RMT5 reclaims callback contexts on channel deletion (#5019) and sets `intr_priority` from IDF 5.1.2 in TX and RX (#5219).
    * PSRAM pins are masked by installed PSRAM size, not free size (#5221). Native SPI streams in chunks and links only the drivers a sketch uses (#5002, #5014).
  * **Power management: the budget is a strict upper bound** (#5139)
    * `set_max_power_in_volts_and_milliamps` and the per-strip budget are now strict upper bounds with a per-MCU baseline and MCU/dark overrides (#5180).
    * Dimming no longer increases as the budget rises past the baseline (#5159), and the strip stays lit when the budget is under the dark-current baseline (#5153). A budget at or below the MCU plus LED dark-current baseline cannot be met: brightness cannot reduce that draw, so the strip stays lit at baseline draw and the budget is exceeded.
  * **nRF51: compiles and links again** (#5119, #5154)
    * FastPin `toggle()` is race-free through `OUTSET`/`OUTCLR` (#5158), and `FASTLED_FORCE_SOFTWARE_PINS` works without breaking clockless or SPI0 (#5156).
  * **Fixes**
    * `fl::sort` is an introsort with three-way partitioning, so equal keys no longer degrade (#5005).
    * ESP32 static-initialisation guards are safe under LTO (#4994, #5007).
    * `FASTLED_FORCE_SOFTWARE_PINS` is honoured or rejected at compile time on STM32, SAMD, Teensy 3.x, nRF52, MGM240, Giga and LPC instead of silently ignored or crashing (#5149, #5150, #5151, #5152, #5169, #5170, #5171, #5203, #5204).
    * `writeBit` hands pins to GPIO and finishes pending bytes on AVR, SAM3X, SAMD, STM32, Teensy 4 and Teensy LC (#5075, #5080, #5131, #5142, #5143, #5147, #5174, #5175).
    * Pin maps: RP2350 GPIO32-47 via `GPIO_HI` (#5172), MGM240 per-variant maps (#5173), SAMD variant pins at or above `PINS_COUNT` (#5206), and nRF52 P1 short-form pins (#5149).
  * **CI**
    * `master` merges through a merge queue with a CI summary (#5077); untrusted issue and PR text is sanitised before automation reads it (#4938).

FastLED 3.10.9
=============================
  * **Memory: smaller flash and RAM than 3.10.8 on every measured ESP32 sketch**
    * Subsystems a sketch does not use are no longer linked. On ESP32, the native UART console, Arduino SPI, the embedded filesystem, and `Serial0` are included only when a sketch uses them, and diagnostic printing writes through the ROM UART until the console is actually used (#4873, #4892, #4894, #4896, #4990).
    * Clocked LED chipsets such as APA102 link the ESP-IDF SPI master driver only when a sketch requests a specific SPI host with `addLeds<...>(leds, n, fl::Esp32SpiBus::...)`. Sketches on the default host no longer carry that driver (#5000).
    * Across the benchmarks below, ESP32 and ESP32-S3 save 4.2-6.4 KB of flash and 300-730 B of static RAM. AVR and Teensy 4.1 are unchanged or slightly smaller.
    * `fl::unordered_map` no longer places rehash scratch space on the stack; on ESP8266 this raises loop-stack headroom from 368 B to 1,568 B (#4926).

    Measured with the [FastLED memory dashboard](https://fastled.github.io/dashboard/) benchmark protocol: identical sketches without Serial, identical board configurations, and the same fbuild build for both versions. Flash and RAM are fbuild's board totals in bytes; RAM is static RAM and excludes heap and stack. Blink drives one WS2812B; APA102 hardware SPI drives one APA102 strip; the feature mix drives a WS2812B and an APA102 strip with colour correction, power limiting, palettes, noise and blur.

    | Sketch | Board | Flash 3.10.8 | Flash 3.10.9 | Change | RAM 3.10.8 | RAM 3.10.9 | Change |
    |---|---|---:|---:|---:|---:|---:|---:|
    | Blink | ESP32 Dev | 290,724 | 284,904 | -5,820 | 23,896 | 23,520 | -376 |
    | Blink | ESP32-S3 | 392,760 | 387,552 | -5,208 | 77,192 | 76,552 | -640 |
    | Blink | Teensy 4.1 | 47,104 | 47,104 | 0 | 27,136 | 27,104 | -32 |
    | Blink | Uno (AVR) | 3,592 | 3,592 | 0 | 118 | 118 | 0 |
    | APA102 hardware SPI | ESP32 Dev | 275,100 | 269,132 | -5,968 | 23,112 | 22,808 | -304 |
    | APA102 hardware SPI | ESP32-S3 | 393,076 | 388,924 | -4,152 | 77,136 | 76,568 | -568 |
    | APA102 hardware SPI | Teensy 4.1 | 47,104 | 47,104 | 0 | 27,136 | 27,136 | 0 |
    | APA102 hardware SPI | Uno (AVR) | 3,262 | 3,262 | 0 | 119 | 119 | 0 |
    | Feature mix | ESP32 Dev | 309,980 | 303,560 | -6,420 | 25,048 | 24,608 | -440 |
    | Feature mix | ESP32-S3 | 419,140 | 413,868 | -5,272 | 78,904 | 78,176 | -728 |
    | Feature mix | Teensy 4.1 | 56,320 | 56,320 | 0 | 29,024 | 28,992 | -32 |
    | Feature mix | Uno (AVR) | 8,414 | 8,414 | 0 | 355 | 355 | 0 |
  * **Compatibility**
    * Arduino-ESP32 3.3.x (ESP-IDF 5.5) is the primary ESP32 target. The Arduino-ESP32 4.0.0 release candidate (ESP-IDF 6.1) and the legacy 1.0.x (ESP-IDF 3.3) and 2.0.x (ESP-IDF 4.4) cores are also built in CI.
    * Teknic ClearCore (SAME53) builds again; it was incorrectly treated as a SAMD21/SAMD51 board (#4997).
    * AVR sketches that use the Servo library can own the Timer1 interrupt vector (#4884).
    * The `FASTLED_ESP8266_UART`, `FASTLED_ALL_PINS_HARDWARE_SPI`, and `FL_ESP8266_EMBEDDED_FS` defines are retired in favour of explicit `fl::Bus` selection (see ESP8266 below).
  * **ESP-IDF status**
    * Every ESP-IDF version in CI is built with Arduino running as an ESP-IDF component: ESP-IDF 3.3, 4.4, 5.3 (through the ESP-IDF component/CMake build), 5.5, and 6.1.
    * Pure ESP-IDF projects without the Arduino core (`framework = espidf`) are not yet verified by CI and are not officially supported in this release, on any ESP-IDF version. ESP-IDF-native code paths are now the default throughout `src/platforms/esp`, and lint blocks new Arduino dependencies there; Arduino-free build coverage is tracked in #3715.
  * **ESP8266: native drivers on the unified Bus API (#4917, #4925, #4941-#4948)**
    * Three hardware output engines: I2S (`fl::Bus::FLEX_IO`), UART for WS2812 (`fl::Bus::UART`), and hardware HSPI for clocked chipsets such as APA102 (`fl::Bus::SPI`). `fl::Bus::AUTO` selects a suitable default.
    * New support for `fl::RxChannel` (via the I2S receiver), embedded LittleFS, ArduinoOTA, and audio input through the shared Arduino I2S path.
  * **ESP32 drivers**
    * The lightweight legacy RMT4 backend is the default again, with transmit and receive verified on hardware (#4877, #4881).
    * Clocked SPI chipsets such as APA102 now use true DMA bursts, and explicitly requested SPI hosts are respected (#4879, #4919).
    * SPI and RMT drivers reclaim their pins after another peripheral has used them (#4905, #4907).
    * ESP32-S3 RMT receive captures are no longer truncated at 200 edges (#4903).
    * Pin functions are protected from Arduino-ESP32 remapping macros (#4931).
    * ESP32-P4 native USB CDC links against the stock TinyUSB callbacks; ESP32-S2 native USB remains opt-in until it is verified on hardware (#4900).
    * The RMT refill timing path runs from IRAM and starts its deadlines only once transmission begins, avoiding spurious underruns (#4877).
    * Transfers queued through the ESP-IDF SPI driver keep their SDK ownership, and an unused ESP-DSP FFT adapter and PWM teardown code were removed (#4871, #4873).
    * Remaining compiler warnings from the ESP32 and STL headers are cleared (#4932).
  * **Fixes**
    * JSON serialization and RPC responses stream without buffering the whole document and handle out-of-memory conditions gracefully (#4899).
    * JSON output replaces unpaired UTF-16 surrogates with U+FFFD, producing valid UTF-8 (#4899).
    * `fl::string` keeps its previous contents when a resize fails instead of being left in a partial state (#4900).
    * `readStringUntil` resets its timeout after every received byte, so slow serial input is no longer cut off (#4893).
  * **Build and tooling**
    * Requires fbuild 2.5.49 or newer and zccache 1.15.11 or newer (#4973, #4996).
    * ESP32-S2/S3 TinyUSB deploys and AVR emulation run through fbuild (#4895, #4916).
    * New lint rules flag driver-enabling defines that bypass the template pattern, bare `noinline` attributes in examples and tests, missing `FL_NO_EXCEPT` on ESP sources, and Arduino dependencies leaking into native ESP32 code (#4831, #4897, #4940, #4960).
    * The main repository no longer publishes Doxygen output (#4880).
    * Pull requests now receive a per-target memory usage report (#4921, #4935).

FastLED 3.10.8
=============================
  * **Compatibility with C library and standard C++ calls on FastLED types (#4827)**
    * Unqualified `memset`, `memcpy`, `memmove`, `free`, and other libc calls on `CRGB` pointers compile again. Standard algorithms such as `std::sort` and `std::reverse` no longer collide with FastLED's generic functions.
    * The public `fl::sort` and `fl::move` calls remain available. Bare calls that previously found FastLED's generic algorithms only through argument-dependent lookup should use the explicit `fl::` qualifier.
    * Lint and compile tests guard the libc wrappers and the algorithm lookup rules against regressions (#4833, #4835, #4841, #4853, #4854).
  * **Platform and build fixes**
    * The ESP32 Arduino 4 / ESP-IDF 6 release candidate builds the Test example; its board build is included in CI (#4830).
    * SD file error overrides match their `noexcept` contract on ESP32 (#4828).
    * Native, Windows, and WASM builds use zccache 1.15.6 or newer to validate precompiled-header inputs in private snapshots while leaving shared source timestamps unchanged. Real content and compiler-setting changes still invalidate stale outputs (#4839, #4843, #4865, #4866).
    * Mega (ATmega2560) joins the board build matrix; fbuild is pinned to 2.5.42 (#4858, #4859).
    * QEMU smoke tests and the Test example avoid the ESP32 emulator timing failures (#4856, #4857).

FastLED 3.10.7
=============================
  * **Smaller builds: memory and flash regressions since 3.10.3 cut back (#4801)**
    * Code that a sketch can never use is no longer linked in: the FLEX_IO clockless pipeline in SPI-only sketches, the I2S clockless peripheral on esp32dev, the ADC driver unless `fl::analogRead` is used, the task Scheduler in driver wait loops (new `fl::task::yield_system()`), RGBW/RGBWW conversion in RGB-only sketches, and libstdc++ locale init.
    * Wi-Fi is detected through `esp_netif`, so ESP32 sketches without networking drop 1.3 KB of Wi-Fi RAM.
    * Teensy I2S audio-input buffers are allocated on first use (−1 KB RAM in LED-only sketches).
    * Uno Blink static RAM is down to 118 B, below 3.10.3.
    * Dashboard deltas vs 3.10.6-era master: esp32dev Blink −5.2 KB flash / −1.9 KB RAM, esp32dev APA102 −15.9 KB / −2.2 KB, esp32s3 Blink −9.2 KB / −0.7 KB, esp32s3 APA102 −16.6 KB / −0.7 KB.
  * **Drivers and platforms**
    * Teensy 4: ISR-streamed FlexPWM RX + FlexIO TX ring (1000-LED loopback); fixed WS2812 loopback decode mismatches; ObjectFLED DMA buffer sized to the frame.
    * Platform-neutral early-boot watchdog loop guard (Teensy 4.x self-recovers before USB).
    * ESP32: compact RMT allocation records; PARLIO shares mutually exclusive waveform lookup storage; Wi-Fi/OTA linked only when a sketch uses `fl::net`.
    * AVR: Arduino `Serial` linked only when used; the power limiter drops 64-bit math; legacy white settings preserved during encoding.
  * **Fixes**
    * `fl::aligned_alloc` now honours the requested alignment on bare-metal targets (AVR/ESP8266/ARM).
    * ESP32 SPI bulk-transfer path builds again (stray exception specifier).
    * WASM: strips placed relative to shared screen bounds; screen maps with unset diameter render.
    * In-place upgrades over 3.10.5 link (tombstoned `fl.system.sd+.cpp`).
  * **API and tooling**
    * No-throw annotations enforced (`FL_NO_EXCEPT`) with an ESP release exception policy.
    * Non-release builds default to errors-only logging.
    * New lints: raw `alignas` banned in `src/` (use `fl/stl/align.h`).
    * fbuild pinned to 2.5.39.

FastLED 3.10.6
==============
  * **MP3 decoder: minimp3 is now the only backend, and it decodes in fixed point**
    * The RPSL/RCSL-licensed `src/third_party/libhelix_mp3/` tree has been **removed**. FastLED's MP3 support is now entirely CC0 (minimp3), which is what makes the library redistributable without the Helix licence obligations.
    * The decoder defaults to an integer (Q26 fixed-point) DSP path, so MP3 decoding no longer needs an FPU. Float remains available for reference and comparison via `MINIMP3_FLOAT_POINT`.
    * Integer SIMD kernels (SSE4.1 with runtime dispatch, NEON unconditionally on ARM64) accelerate the polyphase filter and DCT-32, and are gated on producing bit-identical PCM to the scalar path.
    * `Mp3HelixDecoder` is gone. It was an internal `fl::third_party` type exposed only for backend-parity testing; the public `fl::Mp3Decoder` / `fl::Mp3` API is unchanged. Code that named `Mp3HelixDecoder` or `MP3_HELIX_STREAM_BUFFER_SIZE` directly should use `Mp3Minimp3Decoder` / `MP3_MINIMP3_STREAM_BUFFER_SIZE`.
    * Working RAM for the shipping fixed-point build is 23,308 bytes against Helix's 27,952 (the float reference build measures 23,180), and the budget is enforced in CI by `codec_memory_ledger.md`.
  * **NEW: TrueType Font Rendering Support**: Full TrueType font (.ttf/.ttc) rendering API with embedded default font
    * **High-quality text rendering**: Render scalable TrueType fonts to LED matrices with antialiasing support
    * **stb_truetype integration**: Built on industry-standard stb_truetype library (5108 lines, compact and efficient)
    * **Embedded default font**: Includes Covenant5x5 pixel font (9.9KB) with 5x5 pixel cell size, perfect for LED displays
    * **Custom font support**: Load any TrueType font from memory (`.ttf` single fonts or `.ttc` font collections)
    * **FontRenderer API**: Convenient high-level wrapper for rendering at specific pixel heights
      * `fl::Font::loadDefault()` - Load embedded Covenant5x5 font
      * `fl::Font::load(fontData)` - Load custom TrueType font from memory
      * `fl::FontRenderer(font, pixelHeight)` - Create renderer at specified size
      * `renderer.render('A')` - Render character with 2x2 antialiasing (default)
      * `renderer.renderNoAA('A')` - Render without antialiasing for crisp pixels
      * `renderer.measureString("Hello")` - Calculate string width with kerning
    * **Advanced features**:
      * Grayscale antialiasing with configurable oversampling (1x1 to NxN)
      * Automatic kerning support for professional text layout
      * Font metrics query (ascent, descent, line gap, bounding boxes)
      * Glyph metrics (advance width, side bearings, per-character bounds)
      * Unicode codepoint support
      * Scaled metrics calculation for any pixel height
    * **GlyphBitmap output**: Rendered glyphs as 8-bit grayscale bitmaps (0=transparent, 255=opaque)
      * Easy pixel access via `getPixel(x, y)` with bounds checking
      * Proper glyph positioning with xOffset/yOffset for baseline alignment
      * Direct mapping to LED coordinates for seamless integration
    * **Minimal API**: Simple 3-step workflow - load font, create renderer, render glyphs
    * **Memory efficient**: Shared font instances via `fl::shared_ptr`, on-demand rendering
    * **Platform agnostic**: Works on all FastLED platforms with C++ support
    * **Example usage**:
      ```cpp
      #include "fl/font/truetype.h"
      #include "fl/font/truetype.cpp.hpp"  // Include ONCE

      auto font = fl::Font::loadDefault();          // Load embedded font
      fl::FontRenderer renderer(font, 10.0f);       // 10px height
      fl::GlyphBitmap glyph = renderer.render('A'); // Render with AA

      // Draw to LED matrix
      for (int y = 0; y < glyph.height; ++y) {
          for (int x = 0; x < glyph.width; ++x) {
              uint8_t alpha = glyph.getPixel(x, y);  // 0-255
              // Blend alpha onto LED at (x + glyph.xOffset, y + glyph.yOffset)
          }
      }
      ```
    * **Unit tested**: Comprehensive test suite with 303 lines covering font loading, metrics, glyph queries, bitmap rendering, and kerning
    * **Files**:
      * API: [src/fl/font/truetype.h](src/fl/font/truetype.h) (185 lines)
      * Implementation: [src/fl/font/truetype.cpp.hpp](src/fl/font/truetype.cpp.hpp) (264 lines)
      * Embedded font: [src/fl/font/ttf_covenant5x5.cpp.hpp](src/fl/font/ttf_covenant5x5.cpp.hpp) (657 lines, 9.9KB font data)
      * stb_truetype: [src/third_party/stb/truetype/stb_truetype.h](src/third_party/stb/truetype/stb_truetype.h) (414 lines header, 5108 lines implementation)
      * Tests: [tests/unit/fl/font/truetype.cpp](tests/unit/fl/font/truetype.cpp)
  * **NEW: WS2812B-V5 and WS2812B-Mini-V3 Chipset Support**: Added support for newer WS2812B variants with tighter timing specifications
    * **WS2812B-V5**: Newer variant with 220/580ns timing (T0H: 220-380ns, T1H: 580-1000ns)
    * **WS2812B-Mini-V3**: Compact 3535 package with identical timing to V5
    * Both variants use tighter timing tolerances compared to original WS2812B (250/625ns)
    * Usage: `FastLED.addLeds<WS2812BV5, DATA_PIN, GRB>(leds, NUM_LEDS);` or `FastLED.addLeds<WS2812BMiniV3, DATA_PIN, GRB>(leds, NUM_LEDS);`
    * Supported across all platforms with clockless controller support
    * See timing comparison table in [README.md](README.md#ws2812-variants-timing-specifications)
  * **NEW: Native RGBW Support Without Emulation**: The following platforms now support true RGBW LED strips (SK6812, etc.) with hardware-native 4-channel output:
    * **RP2040/RP2350 (Raspberry Pi Pico)**: Full RGBW support with parallel output driver
      * Supports mixed RGB/RGBW strips in same parallel group
      * Automatic white channel handling via `setRgbw(RgbwDefault())`
      * Works with automatic parallel grouping (2/4/8-lane output)
      * See commit e2fc7f6 and [src/platforms/arm/rp/rpcommon/PARALLEL.md](src/platforms/arm/rp/rpcommon/PARALLEL.md)
    * **STM32**: Native RGBW output on STM32 ARM platform
      * Hardware-timed 4-channel output for SK6812 and similar RGBW chipsets
      * No software emulation overhead
      * See commit 2293b52 and [src/platforms/arm/stm32/README.md](src/platforms/arm/stm32/README.md)
    * **Teensy 3.x Series**: Native RGBW support added for Teensy 3.0/3.1/3.2/3.5/3.6
      * Teensy 3.0/3.1/3.2 (ARM K20): Full 4-channel RGBW output
      * Teensy 3.5/3.6 (ARM K66): Full 4-channel RGBW output
      * Follows STM32 implementation pattern with unified loop and fixed-size buffer
      * Automatic RGBW detection with no performance impact on RGB mode
      * Files: [src/platforms/arm/teensy/teensy31_32/clockless_arm_k20.h](src/platforms/arm/teensy/teensy31_32/clockless_arm_k20.h), [src/platforms/arm/teensy/teensy36/clockless_arm_k66.h](src/platforms/arm/teensy/teensy36/clockless_arm_k66.h)
    * **nRF52 (Nordic nRF52, Bluefruit boards)**: Native RGBW support via PWM peripheral
      * 4-channel RGBW output using hardware PWM peripheral
      * PWM buffer sized for maximum (RGBW), runtime selects RGB or RGBW mode
      * Separate code paths for RGB (3 bytes) and RGBW (4 bytes) for optimal performance
      * Supports up to 144 LEDs per string in RGBW mode
      * File: [src/platforms/arm/nrf52/clockless_arm_nrf52.h](src/platforms/arm/nrf52/clockless_arm_nrf52.h)
    * **Note**: Previous RGBW support via software emulation (ESP32, Teensy ObjectFLED) remains available
  * **NEW: HD108/NS108 16-bit SPI Chipset Support**: High-definition LED chipset with built-in gamma correction
    * 16-bit color depth (65,536 levels per channel) vs APA102's 8-bit (256 levels)
    * Automatic gamma correction (gamma 2.8) provides smooth perceptual brightness transitions
    * Higher PWM frequency (27 kHz) reduces visible flicker compared to APA102's ~20 kHz
    * 5-bit brightness control (0-31) per LED for current limiting
    * 40 MHz max clock speed (25 MHz default for stable operation on long strips)
    * Dual-byte header encoding for brightness/current control
    * Manufacturer: Newstar LED (NS108 = HD108, same chip)
    * Protocol: APA102-like but extended to 16-bit with 8 bytes per LED
      * Start frame: 64 bits (8 bytes)
      * LED frame: 2 header bytes + 6 data bytes (16-bit RGB, big-endian)
      * End frame: (num_leds / 2) + 4 bytes of 0xFF
    * Usage: `FastLED.addLeds<HD108, DATA_PIN, CLOCK_PIN, RGB>(leds, NUM_LEDS);`
    * Implementation: Enhanced showPixels() with brightness caching and optimized gamma correction
    * **No SD (standard definition) option available** - all HD108s use gamma correction
    * See detailed protocol documentation in [src/chipsets.h:1040-1183](src/chipsets.h)
    * Unit tests: Comprehensive test suite in [tests/chipsets/test_hd108.cpp](tests/chipsets/test_hd108.cpp)
    * Related: GitHub Issue #1045, Pull Request #2119 (thanks to @arfoll for initial implementation)
  * **NEW: Vorbis Audio Decoder**: Added support for decoding Ogg Vorbis audio files via stb_vorbis integration
    * **Streaming Decoder**: `VorbisDecoder` class provides frame-by-frame audio decoding from ByteStream
    * **Convenience API**: `Vorbis::decodeAll()` decodes entire files to AudioSample vectors in one call
    * **Metadata Parsing**: `Vorbis::parseVorbisInfo()` extracts sample rate, channels, and stream info without full decoding
    * **Float PCM Output**: Decodes to floating-point audio samples (-1.0 to 1.0 range) compatible with FastLED audio processing
    * **Low-Level Wrapper**: `StbVorbisDecoder` provides direct access to stb_vorbis for advanced use cases
    * **Memory-Based**: Requires entire Vorbis file in memory (suitable for embedded audio playback)
    * **Platform Support**: Works on all platforms with sufficient memory for audio buffers
    * **Third-Party Integration**: Uses Sean Barrett's stb_vorbis single-header library
    * Usage: `auto decoder = Vorbis::createDecoder(); decoder->begin(byteStream); decoder->decodeNextFrame(&sample);`
    * See API documentation in [src/fl/codec/vorbis.h](src/fl/codec/vorbis.h)
    * Comprehensive unit tests in [tests/unit/fl/vorbis.cpp](tests/unit/fl/vorbis.cpp)
  * **DEPRECATED: BulkClockless API (Teensy 4.x, ESP32)**: The BulkClockless API has been superseded by the Channel/ChannelEngine API
    * **Note**: The BulkClockless API and its methods (`FastLED.addBulkLeds()`, `BulkClockless`, `BulkStripConfig`) have been deprecated and removed
    * **Migration Path**: Use the new Channel API for multi-strip LED control
      * See `fl/channels/channel.h` for the new API documentation
      * The Channel API provides improved performance and flexibility
      * Examples using Channel will be added in future releases
    * **Removed Components**:
      * `addBulkLeds()` methods removed from FastLED class
      * `BulkClockless` template class removed
      * `BulkStripConfig` struct removed
      * Platform-specific bulk implementations removed (OFLED, RMT, I2S, LCD_I80, PARLIO)
    * **Legacy Code**: If you were using BulkClockless, you will need to migrate to the Channel API
    * Built on ObjectFLED by Kurt Funderburg, inspired by OctoWS2811 architecture
  * **NEW: Runtime Driver Control via FastLED API (ESP32)**: Dynamic control of LED hardware drivers through the global FastLED object
    * **FastLED-Integrated API**: Control drivers using familiar `FastLED.setXXX()` pattern - no need to access internal managers
    * **Driver State Management**: Control multiple LED drivers (RMT, SPI, PARLIO) without recompiling
    * **Named Drivers**: Each driver is registered with a human-readable name for easy identification ("RMT", "SPI", "PARLIO")
    * **Use Cases**:
      * Switch between drivers based on runtime conditions (e.g., Wi-Fi activity, power modes)
      * Debug/test different drivers without code changes
      * Implement fallback strategies when preferred driver fails
      * Optimize for specific scenarios (RMT for flexibility, SPI for speed, PARLIO for maximum throughput)
    * **API Methods** (accessed via global `FastLED` object, **full functionality ESP32-only**, safe no-op stubs on other platforms):
      * `FastLED.setDriverEnabled(name, enabled)` - Enable/disable specific driver by name
      * `FastLED.setExclusiveDriver(fl::Bus)` - Enable only one driver, disable all others (typed, typo-safe; forward-compatible)
      * For mocks / custom drivers (names not in `fl::Bus`), use `fl::ChannelManager::instance().setExclusiveDriverByName(name)`
      * `FastLED.isDriverEnabled(name)` - Query if a driver is currently enabled
      * `FastLED.getDriverCount()` - Get total number of registered drivers
      * `FastLED.getDriverInfo()` - Get full state of all drivers (name, priority, enabled state)
    * **Complete Example**:
      ```cpp
      // Force RMT driver only (disables SPI, PARLIO, and any future drivers).
      // Typed: fl::Bus::RTM would be a compile error.
      FastLED.setExclusiveDriver(fl::Bus::RMT);

      // Or selectively enable/disable
      FastLED.setDriverEnabled("SPI", false);    // Disable SPI
      FastLED.setDriverEnabled("PARLIO", true);  // Enable PARLIO

      // Query driver state
      if (FastLED.isDriverEnabled("RMT")) {
          Serial.println("RMT driver is active");
      }

      // Inspect all registered drivers
      auto drivers = FastLED.getDriverInfo();
      for (const auto& driver : drivers) {
          FL_WARN(driver.name << ": priority=" << driver.priority
                  << " enabled=" << (driver.enabled ? "YES" : "NO"));
      }
      ```
    * **Zero-allocation queries**: `getDriverInfo()` returns `fl::span` with cached results (no heap allocations)
    * **Immediate effect**: Changes apply on next LED update (no frame boundary required)
    * **Forward-compatible**: `setExclusiveDriver()` automatically disables future drivers, ensuring predictable behavior
    * **Automatic fallback**: If highest-priority driver fails, manager automatically tries next priority
    * **ESP32 integration**: Drivers auto-register with names during platform initialization
    * **Example Sketch**: See `examples/AutoResearch/AutoResearch.ino` for usage with `FastLED.setExclusiveDriver(fl::Bus::RMT)`
    * Unit tested with comprehensive test suite (18 test cases covering priority, fallback, runtime control)
  * **ESP32 SPI Chipsets No Longer Hardcoded to Specific Pins**: Use any GPIO pins for SPI-based LEDs (all ESP32 variants)
    * Previously forced to use VSPI/HSPI pins - now fully flexible via GPIO matrix
    * Example: `FastLED.addLeds<APA102, 2, 12>(leds, NUM_LEDS)` - pick any DATA/CLOCK pins you want
    * Fixes https://github.com/FastLED/FastLED/issues/2144
  * **NEW: Audio System v2.0**: Real-time audio analysis for music-reactive LED effects
    * 20 components (3 core + 17 detectors): Beat, Tempo, Frequency Bands, Energy, Transient, Note, Downbeat, Dynamics, Pitch, Silence, Vocal, Percussion, Chord, Key, Mood, Buildup, Drop
    * AudioContext pattern: FFT computed once and shared across all detectors with lazy evaluation
    * Callback-based API with lazy instantiation
    * See [src/fl/audio/](src/fl/audio/) and [README](src/fl/audio/README.md)
  * **NEW: UCS7604 RGBW Chipset Support (BETA)**: Universal 16-bit RGBW LED driver for all platforms
    * High-resolution 4-channel LED driver with configurable bit depth (8/12/14/16-bit) and dual data rates (800kHz/1.6MHz)
    * **Universal Platform Support**: Works on ALL platforms with clockless controller support (AVR, ESP32, ARM, STM32, Teensy, RP2040, etc.)
    * **Simplified API**: Just use `UCS7604` or `UCS7604HD`
    * Usage:
      * Standard 8-bit: `FastLED.addLeds<UCS7604, DATA_PIN, GRB>(leds, NUM_LEDS);`
      * High-definition 16-bit: `FastLED.addLeds<UCS7604HD, DATA_PIN, GRB>(leds, NUM_LEDS);`
    * Features:
      * 16-bit color resolution (65,536 levels per channel) for ultra-smooth gradients
      * Configurable per-channel current control (0x00-0x0F)
      * Unique preamble-based protocol: sends configuration before pixel data
      * Universal carrier-based implementation wraps platform clockless drivers
      * Automatic platform optimization - uses best available driver for each platform
    * Implementation:
      * Uses carrier/wrapper pattern for maximum compatibility
      * Single unified codebase - no platform-specific assembly required
      * Consolidated from 2 files into 1: [src/fl/chipsets/ucs7604.h](src/fl/chipsets/ucs7604.h)
    * Beta status: Hardware validation ongoing, software architecture validated
    * Example: [examples/Blink/Blink.ino](examples/Blink/Blink.ino) (see UCS7604 lines)
  * **NEW: ESP8266 UART Driver (Opt-in)**: UART-based WS2812 driver for ESP8266 with improved Wi-Fi stability
    * Alternative to bit-bang driver using UART1 peripheral (GPIO2) for hardware-timed LED output
    * Enable with `#define FASTLED_ESP8266_UART` before including FastLED.h
    * Or use explicit controller: `FastLED.addLeds<UARTController_ESP8266<GRB>>(leds, NUM_LEDS);`
    * Key advantages over bit-bang driver:
      * Hardware UART shifts bits automatically - minimal CPU overhead
      * Improved stability under Wi-Fi load (no NMI interrupt timing issues)
      * Robust timing using 3.2 Mbps UART with 4-bit symbol encoding (1000/1100)
      * Maintains ±150ns WS2812 timing tolerance via 2-bit-per-byte LUT encoding
    * Trade-offs:
      * Higher RAM usage: ~12 bytes per LED (300 LEDs = 3.6 KB buffer)
      * Single pin only: GPIO2 (UART1 TX-only on ESP8266)
      * Not compatible with parallel output modes
    * Proven technique from NeoPixelBus, now available in FastLED
    * Files: [src/platforms/esp/8266/fastled_esp8266_uart.h](src/platforms/esp/8266/fastled_esp8266_uart.h), [src/platforms/esp/8266/fastled_esp8266_uart.cpp](src/platforms/esp/8266/fastled_esp8266_uart.cpp)
  * **NEW: RP2040 Automatic Parallel I/O Driver**: Hardware-accelerated parallel LED output with automatic pin allocation
    * Support for up to 8 parallel WS2812 strips on RP2040/RP2350
    * Example: [examples/SpecialDrivers/RP/Parallel_IO.ino](examples/SpecialDrivers/RP/Parallel_IO.ino)
    * Documentation: [src/platforms/arm/rp/rpcommon/PARALLEL_AUTO.md](src/platforms/arm/rp/rpcommon/PARALLEL_AUTO.md)
  * **NEW: ESP32-P4 PARLIO Driver (Alpha)**: Hardware-accelerated parallel LED driver using PARLIO TX peripheral
    * Drive 8 or 16 WS28xx LED strips simultaneously with DMA and hardware timing
    * Minimal CPU overhead with automatic timing for WS2812, WS2811, SK6812, etc.
    * Enable by creating `fl::ParlioLedDriver` instance (see example)
    * Example: [examples/SpecialDrivers/ESP/Parlio/Esp32P4Parlio/](examples/SpecialDrivers/ESP/Parlio/Esp32P4Parlio/)
    * ESP32-P4 only - uses dedicated parallel I/O peripheral
  * **ESP32-S3/P4 LCD I80 Driver (Beta)**: Production-ready LCD_CAM peripheral driver for parallel LED strips
    * Uses LCD_CAM peripheral in I80 interface mode (ESP32-S3 and ESP32-P4 only)
    * Alternative to I2S driver with Serial.print() debugging support
    * Up to 16 parallel WS28xx strips with automatic chipset timing optimization
    * Enable with `#define FASTLED_ESP32_LCD_DRIVER` before including FastLED.h
    * Memory efficiency: 144 KB per 1000 LEDs (3-word encoding, 6 bytes per bit)
    * PCLK frequency range: 1-80 MHz with automatic optimization
    * Platform support validated:
      * ✅ **ESP32-S3**: Fully supported (LCD_CAM peripheral with I80 mode)
      * ✅ **ESP32-P4**: Fully supported (LCD_CAM peripheral with I80 mode)
      * ❌ **ESP32-S2**: Explicitly blocked (LCD_CAM unavailable, USB-JTAG pin conflicts)
      * ❌ **ESP32-C2/C3/C5/C6**: LCD_CAM peripheral not available on RISC-V variants
    * Example: [examples/SpecialDrivers/ESP/LCD_I80/](examples/SpecialDrivers/ESP/LCD_I80/)
  * **NEW: Fx2dTo1d - Sample 2D Effects into 1D LED Strips**: Reusable component for sampling any Fx2d effect into a 1D strip
    * Generic adapter class that wraps any Fx2d effect and samples it using a ScreenMap
    * Supports two interpolation modes:
      * NEAREST: Fast nearest-neighbor sampling for pixelated look
      * BILINEAR: Smooth bilinear interpolation (default)
    * Perfect for creating circular, spiral, or arbitrary sampling patterns from rectangular grids
    * Automatic memory management with internal 2D rendering buffer
    * Runtime flexibility: swap effects, screen maps, or interpolation modes on the fly
    * Example use case: Sample a circular ring from Animartrix rectangular grid (see examples/AnimartrixRing/)
    * Works naturally with FxEngine and all existing Fx infrastructure
    * New files: [src/fx/fx2d_to_1d.h](src/fx/fx2d_to_1d.h), [src/fx/fx2d_to_1d.cpp](src/fx/fx2d_to_1d.cpp)
  * **NEW: ESP32 LCD Drivers**: Two distinct parallel LED drivers using LCD peripherals
    * **LCD I80 Driver** (ESP32-S3/P4): Uses LCD_CAM peripheral in I80 interface mode
      * Enable with `#define FASTLED_ESP32_LCD_DRIVER` before including FastLED.h
      * Up to 16 parallel WS28xx LED strips with automatic chipset timing optimization
      * Memory: 144 KB per 1000 LEDs (3-word encoding: 6 bytes per bit)
      * PCLK frequency: 1-80 MHz with automatic per-chipset optimization
      * Platform support:
        * ✅ ESP32-S3: Primary platform (LCD_CAM peripheral)
        * ✅ ESP32-P4: Full support (LCD_CAM + optional RGB LCD controller)
        * ❌ ESP32-S2: Blocked (USB-JTAG pin conflicts, LCD_CAM unavailable)
        * ❌ ESP32-C2/C3/C5/C6: LCD_CAM not available on RISC-V chips
      * Example: [examples/SpecialDrivers/ESP/LCD_I80/](examples/SpecialDrivers/ESP/LCD_I80/)
    * **LCD RGB Driver** (ESP32-P4 only): Uses dedicated RGB LCD controller peripheral
      * Enable with `#define FASTLED_ESP32_LCD_RGB_DRIVER` before including FastLED.h
      * Up to 16 parallel WS28xx LED strips
      * Memory: 192 KB per 1000 LEDs (4-pixel encoding: 8 bytes per bit)
      * PCLK frequency: 1-40 MHz with automatic optimization
      * Uses HSYNC/VSYNC/DE/DISP signals for frame synchronization
      * Platform support:
        * ✅ ESP32-P4: Exclusive (dedicated RGB LCD controller hardware)
        * ❌ All other ESP32 variants: RGB LCD controller not available
      * Example: [examples/SpecialDrivers/ESP/LCD_RGB/](examples/SpecialDrivers/ESP/LCD_RGB/)
    * **Key advantages over I2S driver:**
      * Serial.print() debugging works (doesn't interfere with LCD peripheral)
      * Automatic PCLK frequency optimization per chipset (WS2812, WS2811, WS2816, SK6812)
      * Template-based chipset support with compile-time timing validation
      * Double-buffered DMA transfers for smooth operation
    * **Architecture features:**
      * Uses modular LcdDriverBase with type-safe templates
      * Runtime validation prevents mixing different chipsets (e.g., WS2812 + WS2816)
      * Compile-time and runtime GPIO19/20 protection for USB-JTAG safety (S3)
      * Automatic pin validation with platform-specific reserved pin checking
    * **Recommended for new ESP32-S3 projects** over I2S driver
    * **ESP32-P4 can use both drivers simultaneously** (32 parallel strips total)
  * **ESP32-S2/S3 USB-JTAG Pin Protection**: Added safeguards to prevent using GPIO19/GPIO20 for LED output
    * GPIO19 and GPIO20 are reserved for USB-JTAG interface on ESP32-S2/S3
    * Using these pins for LED output breaks USB flashing capability requiring UART adapter recovery
    * Compile-time `static_assert` check in clockless controllers prevents compilation with these pins
    * Runtime `FASTLED_ASSERT` in driver group initialization catches dynamic pin assignments
    * Updated example Esp32S3I2SDemo to use GPIO1 instead of GPIO19 as safe default
    * Pins now marked as unusable in `FASTLED_UNUSABLE_PIN_MASK` for ESP32-S2/S3
    * Protection applies to both I2S and new LCD drivers
  * **NEW: Cross-Platform ISR (Interrupt Service Routine) API** (`fl/isr.h`): Unified interrupt handling across all platforms
    * **Platform-independent ISR attachment** for timer and GPIO interrupts with consistent configuration
    * **Supported platforms**: ESP32 (Xtensa/RISC-V), Teensy, AVR, STM32, plus stub implementation for testing
    * **Key features**:
      * Timer-based interrupts: Configurable frequencies (1 Hz - 80 MHz on ESP32, platform-dependent elsewhere)
      * GPIO-based external interrupts: Edge/level triggering with configurable priorities
      * Enable/disable without detachment for runtime control
      * User data context passing to ISR handlers
      * Platform capability queries (frequency ranges, priority levels, assembly requirements)
    * **Priority management**: Abstract priority levels (LOW/MEDIUM/HIGH/CRITICAL/MAX) map to platform-specific values
    * **ESP32 specifics**: Hardware timer groups, 1 Hz - 80 MHz, priorities 1-7, IRAM-safe flag support
    * **Usage**: `fl::isr::attachTimerHandler(config, &handle)` / `fl::isr::attachExternalHandler(pin, config, &handle)`
    * **Documentation**: Complete API reference with examples in [src/fl/isr.h](src/fl/isr.h) and [src/fl/README.md](src/fl/README.md#interrupt-service-routines-isr)
    * **Testing**: Software simulation via stub platform for deterministic unit testing
  * **NEW: Arduino-Like Pin Functions** (`fl/pin.h`): Cross-platform digital and analog I/O with Arduino-compatible API
    * Unified API for GPIO control across all platforms (ESP32, AVR, STM32, Teensy, RP2040, etc.)
    * Includes `analogWrite16(pin, value)` for 16-bit PWM control (platform-dependent support)
  * **NEW: Multi-Width Software SPI ISR Implementation for ESP32 RISC-V** (ESP32-C2/C3/C6/H2): High-performance interrupt-driven parallel soft-SPI
    * **Four width variants** sharing a unified ISR core engine for maximum code reuse:
      * **Single-SPI (1-way)**: 1 data pin - baseline testing and simple applications
      * **Dual-SPI (2-way)**: 2 data pins - matches hardware Dual-SPI topology on ESP32-C2/C3/C6/H2
      * **Quad-SPI (4-way)**: 4 data pins - matches hardware Quad-SPI topology on ESP32/S2/S3/P4
      * **Octo-SPI (8-way)**: 8 data pins - maximum parallelism for driving 8 LED strips simultaneously
    * **Unified ISR core architecture** (`fl_parallel_spi_isr_rv.h/cpp`):
      * Single C-based ISR engine reused across all width variants (1/2/4/8-way)
      * Only LUT (Look-Up Table) initialization differs per width - highly maintainable design
      * 256-entry LUT maps byte values to GPIO SET/CLEAR masks for zero-branching operation
      * Zero volatile reads (write-only GPIO) eliminates memory stalls
      * Minimal jitter with predictable execution time
    * **Performance characteristics**:
      * Typical configuration: 1.6 MHz timer → 800 kHz SPI bit rate
      * ~100 kB/s per data pin throughput
      * Configurable timing via timer frequency adjustment
    * **Platform abstraction layer** enables identical code to run on ESP32 hardware and host simulation:
      * ESP32: Direct MMIO writes to GPIO registers (W1TS/W1TC)
      * Host: Ring buffer capture for deterministic testing
      * Manual tick control for unit tests
    * **Comprehensive testing infrastructure**:
      * 26 unit tests passing across all width variants
      * Host simulation with ring buffer GPIO event capture
      * Manual ISR tick control for deterministic test results
      * Tests verify clock toggling, data patterns, multi-byte sequences, and edge cases
    * **Arduino examples** for all variants:
      * [Esp32C3_SingleSPI_ISR/](examples/SpecialDrivers/ESP/ParallelSPI/Esp32C3_SingleSPI_ISR/) - 1-way example
      * [Esp32C3_DualSPI_ISR/](examples/SpecialDrivers/ESP/ParallelSPI/Esp32C3_DualSPI_ISR/) - 2-way example
      * [Esp32C3_QuadSPI_ISR/](examples/SpecialDrivers/ESP/ParallelSPI/Esp32C3_QuadSPI_ISR/) - 4-way example
      * [Esp32C3_SPI_ISR/](examples/SpecialDrivers/ESP/ParallelSPI/Esp32C3_SPI_ISR/) - 8-way example
    * **SPIBusManager integration**: Software ISR acts as fallback when hardware SPI unavailable or exhausted
    * **Primary use cases**:
      * Host-side unit testing with software simulation
      * Validation of ISR logic before hardware deployment
      * Fallback when hardware SPI buses exhausted
      * Low-level debugging with ring buffer GPIO event inspection
    * **Complete documentation**: [src/platforms/esp/32/parallel_spi/README.md](src/platforms/esp/32/parallel_spi/README.md)
  * **NEW: Main Thread Blocking Software SPI for ESP32** (ESP32-C2/C3/C6/H2): Inline bit-banging without ISR overhead
    * **Three width variants** using same bit-banging logic as ISR implementation but running directly on main thread:
      * **Single-SPI (1-way)**: 1 data pin - simple inline bit-banging
      * **Dual-SPI (2-way)**: 2 data pins - dual-lane parallel inline bit-banging
      * **Quad-SPI (4-way)**: 4 data pins - quad-lane parallel inline bit-banging
    * **Main thread blocking architecture**:
      * Same GPIO bit-banging logic as ISR implementation
      * Runs inline on main thread (no ISR context switching)
      * Simple blocking API - transmit() blocks until complete
      * No interrupt overhead or scheduling delays
      * Better timing precision (no interrupt jitter)
    * **Performance characteristics**:
      * Higher effective throughput than ISR due to no interrupt overhead
      * Lower latency (no ISR entry/exit overhead)
      * More predictable timing (inline execution, no interrupt scheduling)
      * Trade-off: blocking during transmission (main thread waits)
    * **Use case selection**:
      * **Use Blocking SPI** when:
        * Simple LED update pattern
        * Lower overhead needed (no ISR complexity)
        * Blocking during LED update is acceptable
        * More predictable timing required
      * **Use ISR SPI** when:
        * Non-blocking LED updates needed
        * Main thread must remain responsive
        * Complex application with multiple tasks
    * **Arduino examples** for all variants:
      * [Esp32C3_SingleSPI_Blocking/](examples/SpecialDrivers/ESP/ParallelSPI/Esp32C3_SingleSPI_Blocking/) - 1-way example
      * [Esp32C3_DualSPI_Blocking/](examples/SpecialDrivers/ESP/ParallelSPI/Esp32C3_DualSPI_Blocking/) - 2-way example
      * [Esp32C3_QuadSPI_Blocking/](examples/SpecialDrivers/ESP/ParallelSPI/Esp32C3_QuadSPI_Blocking/) - 4-way example
    * **Testing**:
      * 18 unit tests passing across all width variants
      * Host simulation with GPIO event capture
      * WASM compilation validated for all examples
    * **API classes**: `SingleSPI_Blocking_ESP32`, `DualSPI_Blocking_ESP32`, `QuadSPI_Blocking_ESP32`
    * **Coexists with ISR implementation**: Both ISR and blocking available - choose based on your needs
    * **Complete documentation**: [src/platforms/esp/32/parallel_spi/README.md](src/platforms/esp/32/parallel_spi/README.md), [examples/SpecialDrivers/ESP/ParallelSPI/README.md](examples/SpecialDrivers/ESP/ParallelSPI/README.md)
  * **ezWS2812 Hardware-Accelerated Drivers for Silicon Labs MG24**: Optimized WS2812 controllers imported from Silicon Labs
    * Resolves GitHub issue #1891: Platform support for Seeed Xiao MG24 Sense and other EFR32MG24-based boards
    * Added `EZWS2812_GPIO`: Always-available GPIO controller with cycle-accurate timing for 39MHz and 78MHz CPUs
    * Added `EZWS2812_SPI`: Optional SPI-based controller for maximum performance (define `FASTLED_USES_EZWS2812_SPI`)
    * SPI controller follows ObjectFLED pattern - explicit opt-in required to prevent consuming hardware SPI peripheral
    * Supports all EFR32MG24 series: Arduino Nano Matter, SparkFun Thing Plus Matter, Seeed Xiao MG24 Sense
    * Based on Silicon Labs ezWS2812 library with FastLED integration for seamless API compatibility

FastLED 3.10.3
==============
  * **WS2812B Reset Time Update**: Enhanced compatibility with newer WS2812B chipsets
    * Updated default reset time from 50μs to 280μs across all platforms
    * Fixes intermittent issues where only first LED responds to `fill_solid()` and similar operations
    * Addresses GitHub issue #2067: WS2812B strips showing ~80% failure rate with latest FastLED
    * Updated 18 ARM platform clockless controllers (Apollo3, STM32, SAMD, Teensy, etc.)
    * ESP8266 clockless controller timing updated for better reliability
    * Maintains backward compatibility while supporting newer WS2812B chip revisions
  * **STM32F4 Support Added**: BlackPill STM32F411CE, Nucleo F429ZI/F439ZI, and STM32F4 family support
    * Added STM32F4 platform detection using canonical `STM32F4` preprocessor define
    * Full GPIO pin mapping support for WeAct Studio BlackPill V2.0 (STM32F411CE)
    * **NEW: ST Nucleo-144 Board Support**: Added complete pin mappings for Nucleo F429ZI and F439ZI boards
      * STM32F429ZIT6 (180MHz, 192KB RAM, 2MB Flash) - 117 GPIO pins mapped
      * STM32F439ZIT6 (180MHz, 192KB RAM, 2MB Flash) - 117 GPIO pins mapped
      * Full hardware support for all GPIO ports (A-H) on Nucleo-144 form factor
      * PlatformIO board names: `nucleo_f429zi`, `nucleo_f439zi`
    * Consolidated STM32F1/STM32F4 pin definitions to reduce code duplication
    * Added CI testing with GitHub Actions build badge for continuous validation
    * Compatible with PlatformIO `ststm32` platform and Arduino framework
  * **Silicon Labs MGM240 Support Added**: Arduino Nano Matter and SparkFun Thing Plus Matter support
    * Resolves GitHub issue #1750: Platform support for MGM240 (EFR32MG24) wireless modules
    * Added complete platform implementation with ARM Cortex-M33 @ 78MHz support
    * Silicon Labs EMLIB integration for optimized GPIO control and clock management
    * Clockless LED controller support for WS2812, SK6812, and other standard chipsets
    * Board definitions for `mgm240` target with `siliconlabsefm32` platform
    * Added CI testing with GitHub Actions build badge for continuous validation


FastLED 3.10.2
==============
  * CORKSCREW MAPPING!
    * Want to create a light saber or festival stick? Before your options were to have vertical strips.
    * Now you can use a corkscrew mapping [fl/corkscrew.h](src/fl/corkscrew.h), see [examples/FestivalStick](examples/FestivalStick/)
      * You input the number of LEDS + number of turns.
      * Corkscrew will provide a surface XY grid that you draw too.
        * then call Corkscrew::draw(), and the current surface will be mapped to the corkscrew.
        * Rendering is done via 2x2 bilinear sampling. Looks great!
  * Animartrix - 30% faster due to forced `-O3` and `fastmath` compiler settings for this one file.
  * Ease Functions - lots and lots of ease functions! Great for animations!
    * see [fl/ease.h](src/fl/ease.h) and the demo [examples/Ease/Ease.ino](examples/Ease/Ease.ino)
    * Fast! Everything is done in integer space.
  * 3D Perlin noise (`inoise8(x, y, z)`) range utilization improved from 72.9% to 88.6%
    * Significantly better quality for volumetric LED effects (3D fire, clouds, particles)
    * Uses industry-standard 12 edge vectors of a cube for optimal gradient coverage
  * **Adafruit NeoPixel Bridge**: Optional Adafruit_NeoPixel clockless controller support
    * For some platforms Adafruits NeoPixel just works better.
    * Enable with `#define FASTLED_USE_ADAFRUIT_NEOPIXEL` before including FastLED
    * Now your WS2812 chipset will use the AdafruitNeopixel library (if installed)
  * New LED chipset: SM16824E
    * 3-Wire
    * See also: https://github.com/FastLED/FastLED/issues/1941#issuecomment-2981643952
  * apollo3_red (stm variant): beta support.
  * HSV16 support
    * CRGB -> HSV -> CRGB is highly lossy
    * CRGB -> HSV16 -> CRGB is almost perfect.
    * Integer based so it's fast.
  * ColorBoost
    * CRGB::colorBoost()
    * Are you doing video on WS2812? Well then you probably are using gamma correction
    * Color Boost is an alternative for gamma correction for the WS2812 and other RGB8 chipsets.
      * It preserves luminosity but allows you to increase saturation.
      * HSV16 is used to preserve color resolution.
  * HSV -> CRGB default conversion function can now be overriden.
    * Thanks to https://github.com/ssilverman or this full spectrum HSV tweak.
    * If you just want to change it for your sketch you can use this:
      * `#define FASTLED_HSV_CONVERSION_RAINBOW` (default)
      * `#define FASTLED_HSV_CONVERSION_SPECTRUM`
      * `#define FASTLED_HSV_CONVERSION_FULL_SPECTRUM`
    * To change for the entire engine (recommended) then set these as build flags:
      * `-DFASTLED_HSV_CONVERSION_RAINBOW`
      * `-DFASTLED_HSV_CONVERSION_SPECTRUM`
      * `-FASTLED_HSV_CONVERSION_FULL_SPECTRUM`
  * [fl/fetch.h](src/fl/fetch.h)
    * A non blocking http fetch library returning an [fl/promise.h](src/fl/promise.h)
    * You can then await the promise with `fl::await` or install a callback to be invoked. The latter is recommended.
  * [fl/json.h](src/fl/json.h) rewrite
    * Much more ergonic library. Fast parsing for packed arrays of number
    * The underlying ArduinoJson library is only ergonomic if you allow `std:string` and `std::sstream`, which is missing on platforms like avr. So we had to write our own api to handle this.
  * Platforms
    * ESP32-C5 is now supported.
    * ESP32 WS2812 SPI driver has a fix for it's async draw routine.
    * Blend2d will now replace a subfx XYMap (when necessary) to prevent double mapping. A warning will be issued.
    * Seeed XIAO nRF52840 Sense: Fixed incorrect pin mappings that were copied from Adafruit Feather board
    * **APA102HD Gamma Correction Algorithm**: Completely rewritten with closed-form mathematical solution
      * Thanks https://github.com/gwgill!
      * Graph of the old algorithms quantization issues can be see here:
        * https://www.argyllcms.com/APA102_loglog.svg
    * STM32F1 pin mapping fixes (blue pill)
      * https://github.com/FastLED/FastLED/pull/1973
      * Thanks https://github.com/vishwamartur!
  * Internal stuff
    * FastLED is now way more strict in it's compiler settings. Warnings are treated as errors
      * Lots of fixes, some code required amnesty.
    * The examples now compile under clang and run for `./test`
    * All examples now compile for ALL platforms.
      * this was a major undertaking.
      * required a rewrite of the testing infrastructure.
      * Teensy41 took ~ 1 hours to compile 40 examples, now it can do 80 examples in ~8 mins


FastLED 3.10.0
==============

  * Animartrix now out of beta.
    * examples/Animartrix/Animartrix.ino
  * ESP32
    * Esp32P4 now officially supported.
    * ESP32-S3 I2S driver is improved
      * It will now auto error on known bad Esp32-Arduino Core versions.
        * Arudino core 3.2.0 is now know to work.
      * Documentation has been greatly simplified and unnecessary steps have been removed.



FastLED 3.9.18 + 3.9.19 + 3.9.20
==============
* Hotfixes for AVR platforms for 3.9.17


FastLED 3.9.17
==============

* esp
  * esp-idf v5.4 fixes to include lcd_50
    * https://github.com/FastLED/FastLED/pull/1924
    * Thanks! https://github.com/rommo911
  * RMT5 will now respect DMA_MODE=DMA_ENABLED
    * Default is still off.
    * https://github.com/FastLED/FastLED/pull/1927
s.
  * datastructures
    * FastLED now has it's own subset of std lib. fl::vector<>, fl::hash_map<> etc so you can bring in external code to your sketches easily and have it still be cross platform compatible. Our std lib subset is backed by a fleet of platform testers so it compiles and works everywhere. Will this increase the AVR and other small memory footprints? No, we have strict checks for these platforms and compile size remains the same.
    * fl::hash_map
      * open addressing but with inlined rehashing when "tombstones" fill up half the slots.
    * fl::hash_map_inlined
    * fl::hash_set
    * fl::vector
    * fl::vector_inlined
    * fl::function<>
    * fl::variant<T,...>
    * fl::optional<T>
* graphics
  * CRGB::downscale(...) for downsizing led matrices / strips.
    * Essentially pixel averaging.
    * Uses a fastpath when downsizeing from M by N to M/2 by N/2.
    * Uses fixed-integer fractional downsizing when the destination matrix/strip is any other ratio.
  * CRGB::upscale(...) for expanding led matrices / strips, uses bilinear expansion.
  * XYPath (Work in progress):
    * Create paths that smoothly interpolate in response to animation values => [0, 1.0f]
    * Still a work in progress.
  * Subpixel calculations.
    * Let's face it, low resolution matrices and strips produce bad results with simple pixel rendering in integer space. I've implemented the ability for using floating point x,y coordinates and then splatting that pixel to a 2x2 tile. If a point is dead center on a led then only that led in the tile will light up, but if that point moves then other neighboring leds will start to light up in proportion to the overlap. This gives 256 effective steps in the X and Y directions between neightbors. This **greatly** improves visual quality without having to super sample.
  * Line Simplification
    * Take a line with lots of points and selectively remove points that
      have the least impact on the line, keeping the overall shape. We use an improved Douglas-Peucker algorithm that is memory efficient. We also have a version that is more cpu intensive which will will hit a target number of vertices.
  * RasterSparse: efficient rendering to an intermediate buffer that only allocates x,y points for values actually written, then flush to LED matrix/strip. See below for more information.
  * traverseGridSegment
    * Given a line A-B, find all the intersecting cells on a grid.
    * Essentially 2D ray tracing.
    * Great for optimization of particle trails and rastering an entire XYPath.
      * Example:
        * Full XYPath (e.g. Heart) renders 200 xy points
        * Use line simplification to reduce this to 50 most significant points -> 49 line segments
        * For each line segment
          * traverseGridSegment computes all the intersecting grid points
            * for each grid point find the closest point on the segment, call it closest-pt
              * closet-pt generates a tile2x2 of itself plus it's 3 neighbors
                * for each tile2x2 it will have a uint8_t value representing it's intensity / closeness to center.
                * tile2x2 list/stream -> raster (RasterSparse)
                * raster -> composite to LED matrix/strip using a gradient or draw functor.
  * RasterSparse
    * A memory efficient raster that elements like the XYPath can write to as an intermediate step to writing to the display LEDs. This allows layering: very important for creating things like "particle trails" which require multiple writing to similar pixels destructively and then flushed to the LED display. For example if a particle has a long fade trail with say 30 points of history, then this entire path can be destructively drawn to the raster then composited to the led display as an unified layer.
    * "Sparse" in "RasterSparse" here means that the x,y values of the pixels being written to are stored in a hash table rather than a spanning grid. This greatly reduces memory usage and improves performance. To prevent excessive computation with hashing, a small 8-unit inlined hash_table with a FastHash function is carefully used to exploit the inherent locality of computing particle and paths.
    * Right now, RasterSparse is only implemented for uint8_t values and not an entire CRGB pixel, as CRGB values are typically computed via an algorithm during the compositing process. For example a gradient function can take a rasterized particle trail and apply coloring.
  * LineMath
    * Take a line A-B and calculate the closest distance from the line to a point P. This is important to optimize rendering if oversampling takes too much CPU.
  

FastLED 3.9.16
==============
* New inoise16 4D function taking in x,y,z,t
  * This is good for 3D oriented noise functions + time factor.
  * Wrap an led strip as a cylinder and use this function to map noise to it.
* New Wave Simulator in 1D and 2D
  * Thanks [/u/ssilverman](https://github.com/ssilverman)
  * Full and half duplex wave simulators (half duplix supports black)
  * For improved rendering we allow 2x, 4x, 8x super sampling
  * Speed control via multiplying the rendering iterations per frame.
* `EVERY_N_MILLISECONDS_RANDOM(MIN, MAX)` macro for sketches.
* `CRGB CRGB::blendAlphaMaxChannel(const CRGB& upper, const CRGB& lower)` for fx blending without `alpha`.
* [fl/2dfx/blend.h](https://github.com/FastLED/FastLED/blob/master/src/fx/2d/blend.h)
  * Visualizer blend stack.
  * Multiple visualizers can be stacked and then composited via `blendAlphaMaxChannel(...)`
  * Blur2d can be applied per layer and globally.
* `fl/time_alpha.h`
  * New time based functions for controlling animations.
  * Give it a beginning time, and end time and the current time
    * `update(...)` will give you the current time progression.
  * Trigger then called upated to get `uint8_t` from 0 -> 255 representing current animation progression.
* New Examples:
  * FxWave2d
    * Complex multi wave simulator visualizer.
  * FireMatrix
  * FireCylinder
    * Same as FireMatrix, but the visualizer wraps around so it is seemless (y(0) ~= y(width -1))


FastLED 3.9.15
==============
* ESP32 series now supports FORCE_FASTLED_NAMESPACE=1
* Giga R1 Support improvement
  * Better support for building in Arduino
* Seeed XIAO nRF52840
  * Pins 0-15 are now defined correctly (provided by community)
* ESP32-S3 I2S Driver
  * Arbitrary pins are now supported
    * https://github.com/FastLED/FastLED/pull/1913
* AVR
  * some boards like due should be fixed due to redefinition of `new`
    * https://github.com/FastLED/FastLED/pull/1910
  * fixed jumping-red-pixel bug in asm re-order by avr compiler
    * https://github.com/FastLED/FastLED/commit/0195b34380da0c5234bda38d73a018ea0b7569d5
* New Example - Fire2023
  * https://github.com/FastLED/FastLED/blob/master/examples/Fire2023/Fire2023.ino
  * Uses multiple perlin noise function to generate an improved fire effect


FastLED 3.9.14
==============
* Attiny4343 now works
  * https://github.com/FastLED/FastLED/pull/1874
  * Thanks https://github.com/sutaburosu!
* Arduino GIGA Now working
  * Thank you [@RubixCubix!](https://github.com/RubiCubix)
* Fix for mqtt build modes: https://github.com/FastLED/FastLED/issues/1884

FastLED 3.9.13
==============
* HD107(s) and HD mode are now availabe in FastLED.
  * See example HD107.ino
  * Exactly the same as the AP102 chipset, but with turbo 40-mhz.
  * Keep in mind APA102 is under clocked by FastLED for long strip stability, due to a bug in the chipset. See more: https://forum.makerforums.info/t/hi-all-i-have-800-strip-lengths-of-apa-102-leds-running-off-a/58899/23
* WS2816 has improved support for the ObjectFLED and Esp32 RMT5 drivers.
  * Big thanks to https://github.com/kbob for all the PR's he's submitting to do this.
* ESP32 Legacy RMT Driver
  * Long standing espressif bug for RMT under high load has finally been fixed.
  * Big thanks to https://github.com/Jueff for fixing it.
  * A regression was fixed in getting the cpu clock cycles.
  
![image](https://github.com/user-attachments/assets/9684ab7d-2eaa-40df-a00d-0dff18098917)


FastLED 3.9.12
==============
* WS2816 (high definition) chipset now supported.
  * Thank you https://github.com/kbob for the code to do this!
  * This is a 16-bit per channel LED that runs on the WS2812 protocol.
  * 4-bit internal gamma correction on the chipset.
    * 8-bit gamma correction from software + hardware is possible, but not implemented yet.
    * Therefore this is a beta release of the driver that may see a color correction enhancement down the line.
  * See example: https://github.com/FastLED/FastLED/blob/master/examples/WS2816/WS2816.ino
* Apollo3 SPE LoRa Thing Plus expLoRaBLE now supported
* ESP32-C3 - WS2812 Flicker when using WIFI / Interrupts is now fixed.
  * This has always been a problem since before 3.9.X series.
  * ESP32-C3 now is more stable than ESP32-S3 for the RMT controller because they can allocate much more memory per channel.
  * If you are on the ESP32-S3, please try out the SPI controller if driving one strip, or use the new I2S driver if driving lots of strips.
* ObjectFLED is now automatic for Teensy 4.0/4.1 for WS2812.
  * To disable use `#define FASTLED_NOT_USES_OBJECTFLED` before `#include "FastLED.h"`
* Fixes for RGBW emulated mode for SAMD (digit, due) chipsets.
* AVR platforms will see a 22% shrinkage when using the APA102 and APA102-HD chipset.
  * Uno Firmware (bytes) w/ APA102-HD (bytes):
    * 3.9.11: 11787
    * 3.9.12: 9243 (-22%)


FastLED 3.9.11
==============
* Bug fix for the Teensy and ESP32S3 massive parallel drivers.
  * Teensy ObjectFLED: Each led strip can now be a different length, see [examples](https://github.com/FastLED/FastLED/blob/master/examples/SpecialDrivers/Teensy/ObjectFLED/TeensyMassiveParallel/TeensyMassiveParallel.ino)
  * ESP32 S3 I2S:
    * The FastLED.addLeds(...) style api now works..
      * Please note at this time that all 16 strips must be used. Not sure why this is. If anyone has clarification please reach out.
    * RGBW support has been added externally via RGBW -> RGB data spoofing (same thing RGBW Emulated mode uses).
    * Fixed compiliation issue for Arduino 2.3.4, which is missing some headers. In this case the driver will issue a warning that it will unavailable. 
* Cross platform improvements for
  * `FASTLED_DBG`
  * `FASTLED_WARN`
  * `FASTLED_ASSERT`


FastLED 3.9.10
==============
* ESP32
  * RMT5 driver has been fixed for ESP32-S3. Upto 4 RMT workers may work in parallel.
    * Rebased espressifs led_strip to v3.0.0
    * Unresolved issues:
      * DMA does not work for ESP32-S3 for my test setup with XIAO ESP32-S3
        * This appears to be an espressif bug as using dma is not tested in their examples and does not work with the stock driver, or there is something I don't understand.
        * Therefore DMA is disable for now, force it on with
          * `#define FASTLED_RMT_USE_DMA` 
          * `#include "FastLED.h"`
          * If anyone knows what's going on, please file a bug with FastLED [issues](https://github.com/FastLED/FastLED/issues/new) page.
  * New WS2812 SPI driver for ESP32
    * Enables the ESP32C2 device, as it does not have a I2S or RMT drivers.
    * SPI is backed by DMA and is apparently more stable than the RMT driver.
      * Unfortunately, the driver only works with the WS2812 protocol.
    * I was able to test that ESP32-S3 was able to use two spi channels in parallel.
    * You can enable this default via
      * `#define FASTLED_ESP32_USE_CLOCKLESS_SPI`
      * `#include "FastLED.h"
    * Advanced users can enable both the RMT5 and SPI drivers if they are willing to manually construct the SPI driver and at it to the FastLED singleton object via `FastLED.addLeds<...>'
    * If RMT is not present (ESP32C2) then the ClocklessSpiWS2812 driver will be enabled and selected automatically.
* Teensy
  * Massive Parallel - ObjectFLED clockless driver.
    * Stability improvements with timing.
    * Resolves issue with using ObjectFLED mode with Teensy Audio DMA.
    * ObjectFLED driver is now rebased to version 1.1.0


FastLED 3.9.9 - I2S For ESP32-S3
=============
* ESP32
  * Yves's amazing I2S driver for ESP32S3 is available through fastled!
    * 12 way parallel, I2S/LCD protocol.
    * https://github.com/hpwit/I2SClockLessLedDriveresp32s3
    * 12
    * See the Esp32-S3-I2SDemo: https://github.com/FastLED/FastLED/blob/master/examples/SpecialDrivers/ESP/I2S/Esp32S3I2SDemo/Esp32S3I2SDemo.ino
      * Be mindful of the requirements, this driver requires psram to be enabled, which requires platformio or esp-idf to work. Instructions are in the example.
      * There's no standard FastLED.add<....> api for this driver yet... But hopefully soon.
  * RMT Green light being stuck on / Performance issues on the Wroom
    * Traced it back to RMT disable/delete which puts the pin in floating input mode, which can false signal led colors. If you are affected by this, a weak pulldown resistor will also solve the issue.
    * Fixed: FastLED no longer attempts to disable rmt between draws - once RMT mode is enabled it stay enabled.
    * MAY fix wroom. If this doesn't fix it, just downgrade to RMT4 (sorry), or switch to a higher end chipset. I tested the driver at 6.5ms for 256 * 4 way parallel, which is the max performance on ESP32S3. It was flawless for me.
  * Some internal cleanup. We are now header-stable with 4.0 release: few namespace / header changes from this release forward.

Special thanks to Yves and the amazing work with the 12 way parallel driver. He's pushing the limits on what the ESP32-S3 is capabable of. No joke.

If you are an absolute performance freak, check out Yves's advanced version of this driver with ~8x multiplexing through "turbo" I2S:

https://github.com/hpwit/I2SClockLessLedVirtualDriveresp32s3

FastLED 3.9.8 - FastLED now supports 27.5k pixels and more, on the Teensy 4.x
=============
* FastLED 3.9.8 is the 7th beta release of FastLED 4.0
* We are introducing the new beta release of a *Massive Parallel mode* for Teensy 4.0/4.1 for you to try out!
  * Made possible by Kurt Funderburg's excellent ObjectFLED driver!
    * Check out his stand alone driver: https://github.com/KurtMF/ObjectFLED
    * And give him a star on his repo, this is INCREDIBLE WORK!
  * This will allow you to drive
    * Teensy 4.1: 50 strips of WS2812 - 27,500 pixels @ 60fps!!
      * ~36k pixels at 30% overclock (common)
      * ~46k pixels at 70% overclock (highest end WS2812)
    * Teensy 4.0: 40 strips of WS2812 - 22,000 pixels @ 60fps.
  * The Teensy 4.x series is a **absolute** LED driving beast!
  * This driver is async, so you can prepare the next frame while the current frame draws.
  * Sketch Example: [https://github.com/FastLED/FastLED/blob/master/examples/SpecialDrivers/Teensy/ObjectFLED/TeensyMassiveParallel/TeensyMassiveParallel.ino](https://github.com/FastLED/FastLED/blob/master/examples/SpecialDrivers/Teensy/ObjectFLED/TeensyMassiveParallel/TeensyMassiveParallel.ino)
  * It's very simple to turn on:
    * `#define FASTLED_USES_OBJECTFLED`
    * `#include "FastLED.h"` - that's it! No other changes necessary!
  * Q/A:
    * Is anything else supported other than WS2812? - Not at this moment. As far as I know, all strips on this bulk controller **must** use the same
      timings. Because of the popularity of WS2812, it is enabled for this controller first. I will add support for other controllers based on the number of feature requests for other WS281x chipsets.
    * Is overclocking supported? Yes, and it binds to the current overclock `#define FASTLED_OVERCLOCK 1.2` @ a 20% overlock.
    * Have you tested this? Very lightly in FastLED, but Kurt has done his own tests and FastLED just provides some wrappers to map it to our familiar and easy api.
    * How does this compare to the stock LED driver on Teensy for just one strip? Better and way less random light flashes. For some reason the stock Teensy WS2812 driver seems to produce glitches, but with the ObjectFLED driver seems to fix this.
    * Will this become the default driver on Teensy 4.x? Yes, in the next release, unless users report problems.
    * Is RGBW supported? Yes - all FastLED RGBW modes are supported.
    * Can other non WS281x chipsets be supported? It appears so, as ObjectFLED does have flexible timings that make it suitable for other clockless chipsets.
    * Does this consume a lot of memory? Yes. ObjectFLED expects a rectangular pixel buffer and this will be generated automatically. This buffer will then be converted into a DMA memory block. However, this shouldn't be that big of a problem as the Teensy 4.x features a massive amount of memory.
* Other Changes
  * ESP32 - bug fixes for RMT5 no recycle mode. This is now the default and addresses the "green led stuck on" issue that some people are facing with ESP-WROOM-32. We also saw it in one bug report for ESP32-S3, so we are going to just enable it everywhere.
    * If you absolutely need the extra controllers because you have more strips than RMT controllers, then you can re-enable recycle mode with:
      * `#define FASTLED_RMT5_RECYCLE=1` before `#include "FastLED.h"`
* Arduino Cloud compile fixes
  * ESP328622 has an additional compile fix for the in-place new operator. Arduino Cloud compiler uses an ancient gcc compiler version which is missing the __has_include that we use to determine if FastLED needs to define a missing in-place new operator.
* Internal stuff
  * `FASTLED_ASSERT(true/false, MSG)` now implemented on ESP32, other platforms will just call `FASTLED_WARN(MSG)` and not abort. Use it via `#include fl/assert.h`. Be careful because on ESP32 it will absolutely abort the program, even in release. This may change later.


FastLED 3.9.7
=============
* ESP32:
  * Okay final fix for the green led that's been stuck on. It turns out in 3.9.6 I made a mistake and swapped the RMT recycle vs no recycle. This should now be corrected. To get the old behavior back use `#define FASTLED_RMT5_RECYCLE=1`. The new behavior may become the default if it turns out this is more stable.
* Arduino Cloud Compiler: This should now work ancient compiler toolchains that they use for some of the older ESP boards. Despite the fact that two bugs were fixed in the last release, another one cropped up in 3.9.6 for extremely old idf toolchians which defines digitalRead/digitalWrite not as functions, but as macros.


FastLED 3.9.6
=============
* ESP32:
  * Sticky first green LED on the chain has been fixed. It turned out to be aggressive RMT recycling. We've disabled this for now and filed a bug:
      * https://github.com/FastLED/FastLED/issues/1786
      * https://github.com/FastLED/FastLED/issues/1761
      * https://github.com/FastLED/FastLED/issues/1774
* Bug fix for FastLED 3.9.5
  * Fixes using namespace fl in `FastLED.h` in the last release (oops!)
* Fixes for Arduino Cloud compiler and their ancient version of esp-idf for older chips.
  * Handle missing `IRAM_ATTR`
  * inplace new operator now is smarter about when to be defined by us.

FastLED 3.9.5
=============

* Esp32:
  * There's a bug in the firmware of some ESP32's where the first LED is green/blue/red, though we haven't be able to reproduce it.
  * This may be manifesting because of our RMT recycling. We offer a new RMT5 variant that may fix this.
    * Here's how you enable it: use `#define FASTLED_RMT5_RECYCLE=0` before you `#include "FastLED.h"`
    * If this works then please let us know either on reddit or responding to our bug entries:
      * https://github.com/FastLED/FastLED/issues/1786
      * https://github.com/FastLED/FastLED/issues/1761
      * https://github.com/FastLED/FastLED/issues/1774
* ESP32C6
  * This new board had some pins marked as invalid. This has been fixed.
* ESP32S2
  * The correct SPI chipset (FSPI, was VSPI) is now used when `FASTLED_ALL_PINS_HARDWARE_SPI` is active.
* The previous headers that were in src/ now have a stub that will issue a deprecation warning and instructions to fix, please migrated before 4.0 as the deprecated headers will go away.
* Many many strict compiler warnings are now treated as errors during unit test. Many fixes in the core have been applied.
* CLEDController::setEnabled(bool) now allows controllers to be selectively disabled/enabled. This is useful if you want to have multiple controller types mapped to the same pin and select which ones are active during runtime, or to shut them off for whatever reason.
* Attiny88 is now under test.
* CLEDController::clearLeds() again calls showLeds(0)
* Completely remove Json build artifacts for avr, fixes compiler error for ancient avr-gcc versions.
* Namespaces: `fl` - the new FastLED namespace
  * Much of the new code in 3.9.X has been moved into the `fl` namespace. This is now located in the `fl/` directory. These files have mandatory namespaces but most casual users won't care because because all the files in the `fl/` directory are for internal core use.
  * Namespaces for the core library are now enabled in internal unit tests to ensure they work correctly for the power users that need them. Enabling them requires a build-level define. (i.e. every build system except ArduinoIDE supports this) you can use it putting in this build flag: `-DFASTLED_NAMESPACE=1`. This will force it on for the entire FastLED core.
  * We are doing this because we keep getting conflicts with our files and classes conflict with power users who have lots of code.The arduino build system likes to put all the headers into the global space so the chance of collisions goes up dramatically with the number of dependencies one has and we are tired of playing wack a mole with fixing this.
    * Example: https://github.com/FastLED/FastLED/issues/1775
* Stl-like Containers: We have some exciting features coming up for you. In this release we are providing some of the containers necessary for complex embedded black-magic.
  * `fl::string`: a copy on write String with inlined memory, which overflows to the heap after 64 characters. Lightning fast to copy around and keep your characters on the stack and prevent heap allocation. Check it out in `fl/str.h`. If 64 characters is too large for your needs then you can change it with a build-level define.
  * `fl/vector.h`:
    * `fl::FixedVector`: Inlined vector which won't ever overflow.
    * `fl::vector`: Do you need overflow in your vector or a drop in replacement for `std::vector`? Use this.
    * `fl::SortedHeapVector`: If you want to have your items sorted, use this. Inserts are O(n) always right now, however with deferred sorting, it could be much faster. Use `fl::SortedHeapVector::setMaxSize(int)` to keep it from growing.
  * `fl/map.h`
    * `fl::SortedHeapMap`: Almost a drop in replacement for `std::map`. It differs from the `fl::SortedHeapVector` because this version works on key/value pairs. Like `std::map` this takes a comparator which only applies to the keys.
    * `fl::FixedMap`: Constant size version of `fl::SortedHeapMap` but keeps all the elements inlined and never overflows to the heap.
  * `fl/set.h`
    * `fl::FixedSet`: Similar to an `std::set`. Never overflows and all the memory is inlined. Ever operation is O(N) but the inlined nature means it will beat out any other set as long as you keep it small.
  * `fl/scoped_ptr.h`:
    * `fl::scoped_ptr.h`:
      * Similar to `std::unique_ptr`, this allows you to manage a pointer type and have it automatically destructed.
    * `fl::scoped_array.h`: Same thing but for arrays. Supports `operator[]` for array like access.
  * `fl/slice.h`: Similar to an `std::span`, this class will allow you to pass around arrays of contigious memory. You can `pop_front()` and `pop_back()`, but it doesn't own the memory so nothing will get deleted.
  * `fl/ptr.h`
    * `fl::Ptr<T>`, a ref counted intrusive shared pointer. "Intrusive" means the referent is inside the class the pointer refers to, which prevents an extra allocation on the heap. It's harder to use than `std::shared_ptr` because it's extremely strict and will not auto-covert a raw pointer into this Ptr type without using `Ptr<T>::TakeOwnership(T*)`. This is done to prevent objects from double deletion. It can also take in pointers to stack/static objects with `Ptr<T>::NoTracking(T*)`, which will disable reference counter but still allow you use
* Blur effects no longer link to the int XY(int x, int y) function which is assumed to exist in your sketch. This has been the bane of existance for those that encounter it. Now all functions that linked to XY() now take in a `fl::XYMap` which is the class
  form of this. This also means that you can apply blur effects with multiple led panels, where XY() assumed you just had only one array of leds.
* Sensors
  * PIR (passife infrared) sensors are one of the staples of LED effects. They are extremely good at picking up movement anywhere and are extremely cheap. They are also extremely easy to use with only one pin, besides the power rails. I've used them countless times for nearly all my LED effects. Therefore I've added two PIR sensors for you to play around with.
    * `sensors/pir.h`
      * `fl::Pir`: This is a basic PIR that will tell you if the sensor is curently triggered. It doesn't do much else.
      * `fl::AdvancedPir`: An extended version of `fl::Pir` which gives transition effects as it turns on and off. Here is what the
        the constructor looks like: `fl::Pir(int pin, uint32_t latchMs = 5000, uint32_t risingTime = 1000, uint32_t fallingTime = 1000)`.
        You will give it the pin, an optional latch time (how long it stays on for), the rising time (how long to go from off to on) and the falling
        time which is how long it takes to go from on to off. By default it will ramp on for one second, stay on for 5 seconds at full brightness, then
        start turning off for one second. All you have to do is give it the current `millis()` value.
      * To see it in action check out `examples/fx/NoiseRing`
* AVR
  * The Atmega family and 32u now has a maximum of 16 controllers that can be active, up from 8, due to these models having more memory. Someone actually needed this, suprisingly.
* The 4.0 release is getting closer. We have some exciting stuff on the horizon that I can't wait to show you! Happy Coding! ~Zach

FastLED 3.9.4
=============
* Fixes some name collisions from users including a lot of libraries.
* Other misc fixes.


FastLED 3.9.3
=============
* Beta Release 3 for FastLED 4.0.0
* ESP32C6 now supported with RMT5 driver without workaround. This chip does not use DMA and so must go through the non DMA path for RMT.
* RMT5 tweaks for ESP32
  * For non DMA memory boards like the ESP32, ESP32C3, ESP32C6 RMT will now double it's memory but only allow 4 RMT workers.
  * This was the behavior for the RMT4.X drivers.
  * This is done to reduce LED corruption when WIFI is enabled.
* WS2812 now allows user overrides of it's timing values T1, T2, T3. This is to help debug timing issues on the new V5B of
  this chipset. You can define FASTLED_WS2812_T1, FASTLED_WS2812_T2, FASTLED_WS2812_T3 before you include FastLED.

FastLED 3.9.2
=============
* Beta release 2 for FastLED 4.0.0
  * In this version we introduce the pre-release of our WS2812 overclocking
  * We have compile fixes for 3.9.X
* WS28XX family of led chipsets can now be overclocked
  * See also define `FASTLED_OVERCLOCK`
    * Example: `#define FASTLED_OVERCLOCK 1.2` (gives 20% overclock).
    * You can set this define before you include `"FastLED.h"`
    * Slower chips like AVR which do software bitbanging will ignore this.
    * This discovery came from this reddit thread:
      * https://www.reddit.com/r/FastLED/comments/1gdqtw5/comment/luegowu
      * A special thanks to https://www.reddit.com/user/Tiny_Structure_7/ for discovering this!
    * See examples/Overclock.ino for a working demo.
  * You can either overclock globally or per led chipset on supported chipsets.
  * Real world tests
    * I (Zach Vorhies) have seen 25% overclock on my own test setup using cheap amazon WS2812.
    * u/Tiny_Structure_7 was able to overclock quality WS2812 LEDs 800khz -> 1.2mhz!!
    * Assuming 550 WS2812's can be driven at 60fps at normal clock.
      * 25% overclock: 687 @ 60fps
      * 50% overclock: 825 @ 60fps
      * Animartrix benchmark (ESP32S3)
        * 3.7.X: 34fps
        * 3.9.0: 59fps
        * 3.9.2: 70fps @ 20% overclock (after this the CPU becomes the bottleneck).
      * FastLED is now likely at the theoretical maximum speed and efficiency for frame draw (async) & dispatch (overclock).
  * Fixes `ESPAsyncWebServer.h` namespace collision with `fs.h` in FastLED, which has been renamed to `file_system.h`


Example of how to enable overclocking.

```
#define FASTLED_OVERCLOCK 1.2 // 20% overclock ~ 960 khz.
#include "FastLED.h"
```


FastLED 3.9.1
=============
* Bug fix for namespace conflicts
* One of our third_party libraries was causing a namespace conflict with ArduinoJson included by the user.
  * If you are affected then please upgrade.
* FastLED now supports it's own namespace, default is `fl`
  * Off by default, as old code wants FastLED stuff to be global.
  * Enable it by defining: `FASTLED_FORCE_NAMESPACE`


FastLED 3.9.0
=============
* Beta 4.0.0 release
* ESP32 RMT5 Driver Implemented.
  * Driver crashes on boot should now be solved.
  * Parallel AND async.
    * Drive up to 8 channels in parallel (more, for future boards) with graceful fallback
      if your sketch allocates some of them.
        * In the 3.7.X series the total number of RMT channels was limited to 4.
    * async mode means FastLED.show() returns immediately if RMT channels are ready for new
      data. This means you can compute the next frame while the current frame is being drawn.
  * Flicker with WIFI *should* be solved. The new RMT 5.1 driver features
    large DMA buffers and deep transaction queues to prevent underflow conditions.
  * Memory efficient streaming encoding. As a result the "one shot" encoder no longer
    exists for the RMT5 driver, but may be added back at a future date if people want it.
  * If for some reason the RMT5 driver doesn't work for you then use the following define `FASTLED_RMT5=0` to get back the old behavior.
* Improved color mixing algorithm, global brightness, and color scaling are now separate for non-AVR platforms. This only affects chipsets that have higher than RGB8 output, aka APA102, and clones
  right now.
  * APA102 and APA102HD now perform their own color mixing in psuedo 13 bit space.
    * If you don't like this behavior you can always go back by using setting `FASTLED_HD_COLOR_MIXING=0`.
* Binary size
  * Avr platforms now use less memory
  * 200 bytes in comparison to 3.7.8:
    * 3.7.8: attiny85 size was 9447 (limit is 9500 before the builder triggers a failure)
    * 3.8.0: attiny85 size is now 9296
    * This is only true for the WS2812 chipset. The APA102 chipset consumes significantly more memory.
* Compile support for ATtiny1604 and other Attiny boards
  * Many of these boards were failing a linking step due to a missing timer_millis value. This is now injected in via weak symbol for these boards, meaning that you won't get a linker error if you include code (like wiring.cpp) that defines this.
  * If you need a working timer value on AVR that increases via an ISR you can do so by defining `FASTLED_DEFINE_AVR_MILLIS_TIMER0_IMPL=1`
* Board support
  * nordicnrf52_dk now supported and tested (thanks https://github.com/paulhayes!)
* Some unannounced features.
* Happy coding!


For sketches that do a lot of heavy processing for each frame, FastLED is going to be **significantly** faster with this new release.

How much faster?

I benchmarked the animartrix sketch, which has heavy floating point requirements (you'll need a Teensy41 or an ESP32S3 to handle the processing requirements).

FastLED 3.7.X - 34fps
FastLED 3.9.0 - 59fps (+70% speedup!)

Why?

In FastLED 3.7.X, FastLED.show() was always a blocking operation. Now it's only blocking when the previous frame is waiting to complete it's render.

In the benchmark I measured:
12 ms - preparing the frame for draw.
17 ms - actually drawing the frame.

@ 22x22 WS2812 grid.

So for FastLED 3.7.X this meant that these two values would sum together. So 12ms + 17ms = 29ms = 34fps.
But in FastLED 3.9.0 the calculation works like this MAX(12, 17) = 17ms = 59fps. If you fall into this category, FastLED will now free up 17ms to do available work @ 60fps, which is a game changer.

As of today's release, nobody else is doing async drawing. FastLED is the only one to offer this feature.

FastLED 3.8.0
=============
* Attiny0/1 (commonly Attiny85) support added.
  * https://github.com/FastLED/FastLED/pull/1292 , https://github.com/FastLED/FastLED/pull/1183 , https://github.com/FastLED/FastLED/pull/1061
  * Special thanks to [@freemovers](https://github.com/freemovers), [@jasoncoon](https://github.com/jasoncoon), [@ngyl88](https://github.com/ngyl88) for the contribution.
  * Many common boards are now compiled in the Attiny family. See our repo for which ones are supported.
* Arduino nano compiling with new pin definitions.
  *  https://github.com/FastLED/FastLED/pull/1719
  *  Thanks to https://github.com/ngyl88 for the contribution!
* New STM32F1 boards compiling
  * bluepill
  * maple mini
* CPPCheck now passing for HIGH and MEDIUM severity on all platforms.


FastLED 3.7.7
=============
* WS2812 RGBW mode is now part of the API.
  * Api: `FastLED.addLeds<WS2812, DATA_PIN, GRB>(leds, NUM_LEDS).setRgbw(RgbwDefault());`
  * Only enabled on ESP32 boards, no-op on other platforms.
  * See [examples/RGBW/RGBW.ino](https://github.com/FastLED/FastLED/blob/master/examples/RGBW/RGBW.ino)
* WS2812 Emulated RGBW Controller
  * Works on all platforms (theoretically)
  * Has an extra side buffer to convert RGB -> RGBW data.
    * This data is sent to the real driver as if it were RGB data.
    * Some padding is added when source LED data is not a multiple of 3.
  * See [examples/RGBWEmulated/RGBWEmulated.ino](https://github.com/FastLED/FastLED/blob/master/examples/RGBW/RGBW.ino)
* New supported chipsets
  * UCS1912 (Clockless)
  * WS2815 (Clockless)
* New supported boards
  * xiaoblesense_adafruit
    * Fixes https://github.com/FastLED/FastLED/issues/1445
* [PixelIterator](src/pixel_iterator.h) has been introduced to reduce complexity of writing driver code
  * This is how RGBW mode was implemented.
  * This is a concrete class (no templates!) so it's suitable for driver code in cpp files.
  * PixelController<> can convert to a PixelIterator, see `PixelController<>::as_iterator(...)`
* Fixed APA102HD mode for user supplied function via the linker. Added test so that it won't break.


FastLED 3.7.6
=============
* WS2812 RGBW Mode enabled on ESP32 via experimental `FASTLED_EXPERIMENTAL_ESP32_RGBW_ENABLED`
* RPXXXX compiler fixes to solve asm segment overflow violation
* ESP32 binary size blew up in 3.7.5, in 3.7.6 it's back to the same size as 3.7.4
* APA102 & SK9822 have downgraded their default clock speed to improve "just works" experience
  * APA102 chipsets have downgraded their default clock from 24 mhz to 6mhz to get around the "long strip signal degradation bug"
    * https://www.pjrc.com/why-apa102-leds-have-trouble-at-24-mhz/
    * We are prioritizing "just works by default" rather than "optimized by default but only for short strips".
    * 6 Mhz is still blazingly fast compared to WS2812 and you can always bump it up to get more performance.
  * SK9822 have downgraded their default clock from 24 mhz -> 12 mhz out of an abundance of caution.
    * I don't see an analysis of whether SK9822 has the same issue as the APA102 for the clock signal degredation.
    * However, 12 mhz is still blazingly fast (>10x) compared to WS2812. If you need faster, bump it up.
* NRF52XXX platforms
  * Selecting an invalid pin will not spew pages and pages of template errors. Now it's been deprecated to a runtime message and assert.
* nrf52840 compile support now official.

FastLED 3.7.5
=============

* split the esp32-idf 4.x vs 5.x rmt driver. 5.x just redirects to 4.x by @zackees in https://github.com/FastLED/FastLED/pull/1682
* manually merged in stub from https://github.com/FastLED/FastLED/pull/1366 by @zackees in https://github.com/FastLED/FastLED/pull/1685
* manually merge changes from https://github.com/FastLED/FastLED/compare/master...ben-xo:FastLED:feature/avr-clockless-trinket-interrupts by @zackees in https://github.com/FastLED/FastLED/pull/1686
* Add simplex noise [revisit this PR in 2022] by @aykevl in https://github.com/FastLED/FastLED/pull/1252
* Add ColorFromPaletteExtended function for higher precision by @zackees in https://github.com/FastLED/FastLED/pull/1687
* correct RP2350 PIO count / fix double define SysTick by @FeuerSturm in https://github.com/FastLED/FastLED/pull/1689
* improved simplex noise by @zackees in https://github.com/FastLED/FastLED/pull/1690
* Fix shift count overflow on AVR in simplex snoise16 by @tttapa in https://github.com/FastLED/FastLED/pull/1692
* adds extended color palette for 256 by @zackees in https://github.com/FastLED/FastLED/pull/1697
* RP2350 board now compiles.



FastLED 3.7.4
=============
Board support added
  * https://github.com/FastLED/FastLED/pull/1681
    * Partial support for adafruit nrf sense
      * WS2812 compiles
      * APA102 does not
    * Hat tip to https://github.com/SamShort7 for the patch.
  * https://github.com/FastLED/FastLED/pull/1630
    * Adafruit Pixel Trinkey M0 support
    * Hat tip: https://github.com/BlitzCityDIY


FastLED 3.7.3
=============
Adds Arduino IDE 2.3.1+ support in the idf-5.1 toolchain
The following boards are now tested to compile and build
  * esp32dev
  * esp32c3
  * esp32s3
  * esp32c6
  * esp32s2


FastLED 3.7.2
=============
This is a feature enhancement release
  * https://github.com/FastLED/FastLED/commit/cbfede210fcf90bcec6bbc6eee7e9fbd6256fdd1
    * fill_gradient() now has higher precision for non __AVR__ boards.
		* Fixes: https://github.com/FastLED/FastLED/issues/1658
			* Thanks https://github.com/sutaburosu for the fix.


FastLED 3.7.1
=============
This is a bug fix release
  * https://github.com/FastLED/FastLED/commit/85650d9eda459df20ea966b85d48b84053c2c604
    * Addresses compiler issues related ESP32-S3 and the RMT legacy driver in ArduinoIDE 2.3.2 update which now includes the ESP-IDF 5.1.
    * Note that this is a compiler fix *only* and was simple. If the community reports additional problems we will release a bugfix to address it.
  * https://github.com/FastLED/FastLED/commit/e0a34180c5ad1512aa39f6b6c0987119535d39e8
    * Work around for ESP32 halt when writing WS2812 LEDS under massive load. It appears there was an underflow condition in a critical ISR to refill the RMT buffer that did not give back to a semaphore. Subsequent calls to `show()` would then block forever. We now given a max timeout so that in the worse case scenario there will be a momentary hang of `portMAX_DELAY`.


FastLED 3.7.0
=============
This release incorporates valuable improvements from FastLED contributors, tested and explored by the world-wide FastLED community of artists, creators, and developers.  Thank you for all of your time, energy, and help!  Here are some of the most significant changes in FastLED 3.7.0:
* Support for ESP-IDF version 5.x on ESP32 and ESP8266a
* Improved support for new boards including UNO r4, Adafruit Grand Central Metro M4, SparkFun Thing Plus, RP2040, Portenta C33, and others.  We also added a pointer to the PORTING.md document to help streamline additional porting; if you’re porting to a new microcontroller, PORTING.md is the place to start.
* New gamma correction capability for APA102 and SK9822 LEDs
* Bug fixes and performances improvements, including faster smaller code on AVR, fewer compiler warnings, and  faster build times
* Released May 2024, with heartfelt thanks to all the FastLED community members around the world!


FastLED 3.6.0
=============
This release incorporates valuable improvements from FastLED contributors, tested and explored by the world-wide FastLED community of artists, creators, and developers.  Thank you for all of your time, energy, and help!  Here are some of the most significant changes in FastLED 3.6.0: 
* Greatly improved support for ESP32 and ESP8266
* Expanded and improved board support including Teensy4, Adafruit M4 CAN Express and Grand Central M4, RP2040, ATtiny48/88, Arduino MKRZero, and various other AVR and ARM boards
* Added support for DP1903 LEDs
* Added fill_rainbow_circular and fill_palette_circular functions to draw a full rainbow or other color palette on a circular ring of LEDs
* Added a non-wrapping mode for ColorFromPalette, "LINEARBLEND_NOWRAP"
* No more "register" compiler warnings
* Bug fixes and performance improvements, including in lib8tion and noise functions
* We are expanding the FastLED team to help the library grow, evolve, and flourish
* Released May 2023, with deepest thanks to all the FastLED community members around the world!


FastLED 3.5.0
=============
This release incorporates dozens of valuable improvements from FastLED contributors, tested and explored by the world-wide FastLED community of artists, creators, and developers.  Thank you for all of your time, energy, and help!  Here are some of the most significant changes in FastLED 3.5.0: 
* Greatly improved ESP32 and ESP8266 support
* Improved board support for Teensy 4, Adafruit MatrixPortal M4, Arduino Nano Every, Particle Photon, and Seeed Wio Terminal
* Improved and/or sped up: sin8, cos8, blend8, blur2d, scale8, Perlin/simplex noise
* Improved HSV colors are smoother, richer, and brighter in fill_rainbow and elsewhere
* Modernized and cleaned up the FastLED examples
* Added github CI integration to help with automated testing
* Added a Code of Conduct from https://www.contributor-covenant.org/
* Released January 2022, with many thanks to FastLED contributors and the FastLED community!  


FastLED 3.4.0
=============

* Improved reliability on ESP32 when wifi is active
* Merged in contributed support for Adafruit boards: QT Py SAMD21, Circuit Playground Express,  Circuit Playground Bluefruit, and ItsyBitsy nRF52840 Express
* Merged in contributed support for SparkFun Artemis boards
* Merged in contributed support for Arduino Nano Every / Arduino Uno Wifi Rev. 2
* Merged in contributed support for Seeedstudio Odyssey and XIAO boards
* Merged in contributed support for AVR chips ATmega1284, ATmega4809, and LGT8F328
* XYMatrix example now supports 90-degree rotated orientation
* Moved source code files into "src" subdirectory
* Many small code cleanups and bug fixes
* Released December 2020, with many thanks to everyone contributing to FastLED!

We also want to note here that in 2020, Github named FastLED one of the 'Greatest Hits' of Open Source software, and preserved an archived copy of FastLED in the Arctic Code Vault, the Bodleian Library at Oxford University, the Bibliotheca Alexandrina (the Library of Alexandria), and the Stanford University Libraries.  https://archiveprogram.github.com/greatest-hits/



FastLED 3.3.3
=============

* Improved support for ESP32, Teensy4, ATmega16, nRF52, and ARM STM32.  
* Added animation examples: "TwinkleFox" holiday lights, "Pride2015" moving rainbows, and "Pacifica" gentle ocean waves 
* Fixed a few bugs including a rare divide-by-zero crash
* Cleaned up code and examples a bit
* Said our sad farwells to FastLED founder Daniel Garcia, who we lost in a tragic accident on September 2nd, 2019.  Dan's beautiful code and warm kindness have been at the heart of the library, and our community, for ten years.  FastLED will continue with help from all across the FastLED world, and Dan's spirit will be with us whenever the lights shine and glow.  Thank you, Dan, for everything.


FastLED 3.3.2
=============

* Fix APA102 compile error #870 
* Normalize pin definition macros so that we can have an .ino file that can be used to output what pin/port mappings should be for a platform
* Add defnition for ATmega32

FastLED 3.3.1
=============

* Fix teensy build issue 
* Bring in sam's RMT timing fix

FastLED 3.3.0
==============
* Preliminary Teensy 4 support
* Fix #861 - power computation for OctoWS2811
* keywords and other minor changes for compilers (#854, #845)
* Fix some nrf52 issues (#856), #840

FastLED 3.2.10
==============
* Adafruit Metro M4 Airlift support
* Arduino Nano 33 IOT preliminary definitions
* Bug fixes

FastLED 3.2.9
=============
* Update ItsyBitsy support
* Remove conflicting types courtesy of an esp8266 framework update
* Fixes to clockless M0 code to allow for more interrupt enabled environments
* ATTiny25 compilation fix
* Some STM32 fixes (the platform still seems unhappy, though)
* NRF52 support
* Updated ESP32 support - supporting up to 24-way parallel output



FastLED 3.2.6
=============

* typo fix

FastLED 3.2.5
=============

* Fix for SAMD51 based boards (a SAMD21 optimization broke the D51 builds, now D51 is a separate platform)

FastLED 3.2.4
=============

* fix builds for WAV boards

FastLED 3.2.2
=============

* Perf tweak for SAMD21
* LPD6803 support
* Add atmega328pb support
* Variety of minor bug/correctness/typo fixes
* Added SM16703, GE8822, GS1903

FastLED 3.2.1
=============
* ATmega644P support
* Adafruit Hallowwing (Thanks to Lady Ada)
* Improved STM 32 support
* Some user contributed cleanups
* ESP32 APA102 output fix

FastLED3.2
==========
* ESP32 support with improved output and parallel output options (thanks Sam Guyer!)
* various minor contributed fixes

FastLED 3.1.8
=============
* Added support for Adafruit Circuit Playground Express (Thanks to Lady Ada)
* Improved support for Adafruit Gemma and Trinket m0 (Thanks to Lady Ada)
* Added support for PJRC's WS2812Serial (Thanks to Paul Stoffregen)
* Added support for ATmega328 non-picopower hardware pins (Thanks to John Whittington)
* Fixes for ESP32 support (Thanks to Daniel Tullemans)
* 'Makefile' compilation fix (Thanks to Nico Hood)

FastLED 3.1.7 (skipped)
=======================

FastLED 3.1.6
=============
* Preliminary support for esp32
* Variety of random bug fixes
* 6-channel parallel output for the esp8266
* Race condition fixes for teensy hardware SPI
* Preliminary teensy 3.6 support
* Various fixes falling out from "fixing" scale 8 adjustments
* Add gemma m0 support (thanks @ladyada!)

FastLED 3.1.5
=============
* Fix due parallel output build issue

FastLED 3.1.4
=============
* fix digispark avr build issue

FastLED3.1.3
===============

* Add SK6822 timings
* Add ESP8266 support - note, only tested w/the arduino esp8266 build environment
* Improvements to hsv2rgb, palette, and noise performance
* Improvements to rgb2hsv accuracy
* Fixed noise discontinuity
* Add wino board support
* Fix scale8 (so now, scale8(255,255) == 255, not 254!)
* Add ESP8266 parallel output support


FastLED3.1.1
============
* Enabled RFDuino/nrf51822 hardware SPI support
* Fix edge case bug w/HSV palette blending
* Fix power management issue w/parallel output
* Use static_asserts for some more useful compile time errors around bad pins
* Roll power management into FastLED.show/delay directly
* Support for adafruit pixies on arduino type platforms that have SoftwareSerial
  * TODO: support hardware serial on platforms that have it available
* Add UCS2903 timings
* Preliminary CPixelView/CRGBSet code - more flexible treatment of groups of arrays
  * https://github.com/FastLED/FastLED/wiki/RGBSet-Reference


FastLED3.1.0
============
* Added support for the following platforms
  * Arduino Zero
  * Teensy LC
  * RFDuino/nrf51822
  * Spark Core
* Major internal code reoganization
* Started doxygen based documentation
* Lots of bug/performance fixes
* Parallel output on various arm platforms
* lots of new stuff

FastLED3.0.2
============
* possibly fix issues #67 and #90 by fixing gcc 4.8.x support

FastLED3.0.1
============
* fix issue #89 w/power management pin always being on

FastLED3.0
==========

* Added support for the following platforms:
  * Arduino due
  * Teensy 3.1
* Added the following LED chipsets:
  * USC1903_400
  * GW6205 / GW6205_400
  * APA102
  * APA104
  * LPD1886
  * P9813
  * SmartMatrix
* Added multiple examples:
  * ColorPalette - show off the color palette code
  * ColorTemperature - show off the color correction code
  * Fire2012
  * Fire2012WithPalette
  * Multiple led controller examples
  * Noise
  * NoisePlayground
  * NoisePlusPalette
  * SmartMatrix - show off SmartMatrix support
  * XYMatrix - show how to use a mtrix layout of leds
* Added color correction
* Added dithering
* Added power management support
* Added support for color palettes
* Added easing functions
* Added fast trig functions
* Added simplex noise functions
* Added color utility functions
* Fixed DMXSERIAL/DMXSIMPLE support
* Timing adjustments for existing SPI chipsets
* Cleaned up the code layout to make platform support easier
* Many bug fixes
* A number of performance/memory improvements
* Remove Squant (takes up space!)

FastLED2
========

## Full release of the library

## Release Candidate 6
* Rename library, offically, to FastLED, move to github
* Update keywords with all the new stuffs

## Release Candidate 5
* Gemma and Trinket: supported except for global "setBrightness"

## Release Candidate 4
* Added NEOPIXEL as a synonym for WS2811
* Fix WS2811/WS2812B timings, bring it in line to exactly 1.25ns/bit.  
* Fix handling of constant color definitions (damn you, gcc!)

## Release Candidate 3
* Fixed bug when Clock and Data were on the same port
* Added ability to set pixel color directly from HSV
* Added ability to retrieve current random16 seed

## Release Candidate 2
* mostly bug fixes
* Fix SPI macro definitions for latest teensy3 software update
* Teensy 2 compilation fix
* hsv2rgb_rainbow performance fix

## Release Candidate 1
* New unified/simplified API for adding/using controllers
* fleshout clockless chip support
* add hsv (spectrum and rainbow style colors)
* high speed memory management operations
* library for interpolation/easing functions
* various api changes, addition of clear and showColor functions
* scale value applied to all show methods
* bug fixes for SM16716
* performance improvements, lpd8806 exceeds 22Mbit now
* hardware def fixes
* allow alternate rgb color orderings
* high speed math methods
* rich CRGB structure

## Preview 3
* True hardware SPI support for teensy (up to 20Mbit output!)
* Minor bug fixes/tweaks

## Preview 2
* Rename pin class to FastPin
* Replace latch with select, more accurate description of what it does
* Enforce intra-frame timing for ws2801s
* SM16716 support
* Add #define FAST_SPI_INTERRUPTS_WRITE_PINS to make sure world is ok w/interrupts and SPI
* Add #define FASTLED_FORCE_SOFTWARE_SPI for those times when you absolutely don't want to use hardware SPI, ev
en if you're using the hardware SPI pins
* Add pin definitions for the arduino megas - should fix ws2811 support
* Add pin definitions for the leonardo - should fix spi support and pin mappings
* Add warnings when pin definitions are missing
* Added google+ community for fastspi users - https://plus.google.com/communities/109127054924227823508
# Add pin definitions for Teensy++ 2.0


## Preview 1
* Initial release
