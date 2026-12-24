# Autonomous Wi-Fi, OTA & Dusk-to-Dawn Installation Guide

Companion reference for `.agents/skills/sketch-editing/SKILL.md`. Load this
when building or updating a wall-powered, headless, Wi-Fi-managed, or
dusk-to-dawn FastLED installation (e.g. a permanent home or architectural
fixture running `fl::net::Link`, `fl::net::WorldClock`, and `fl::DuskToDawn`).

---

## 1. Zero-config autonomous appliance pattern

FastLED ships a zero-bloat stack (dead-stripped to 0 bytes when unused) that
gives any ESP32 installation **forever Wi-Fi OTA**, **automatic UTC time &
IP-geolocated timezone/coordinates**, and **astronomical dusk-to-dawn
gating** with zero RTC hardware and zero hardcoded lat/lon:

```cpp
#include "FastLED.h"
#include "fl/net/link.h"
#include "fl/net/world_clock.h"
#include "fl/time/schedule.h"

fl::net::Link deviceLink;
fl::net::WorldClock deviceClock;
fl::DuskToDawn duskToDawn;

void setup() {
    // 1. Reuse Wi-Fi credentials & Link identity already provisioned in NVS.
    //    First-time setup requires initial USB pairing/claim (e.g. via one-time
    //    invite supplied at build/provision time — never hardcoded in source)
    //    so NVS namespace "fl_link" holds the claimed identity before OTA use.
    deviceLink.beginWiFi(nullptr, nullptr);

    // 2. Configure astronomical dusk-to-dawn with smooth civil-twilight fade
    //    and FAIL-OPEN gain so the fixture lights up immediately before sync.
    fl::DuskToDawnConfig sunCfg;
    sunCfg.mTwilight = fl::Twilight::CIVIL;
    sunCfg.mCurve = fl::RampCurve::SMOOTHSTEP;
    sunCfg.mDayGain = 0.0f;
    sunCfg.mNightGain = 1.0f;
    sunCfg.mFallbackGain = 1.0f;  // fail-open until UTC + location are valid
    duskToDawn.setConfig(sunCfg);

    // 3. Share Link's Wi-Fi session (begin(), NOT beginWiFi()).
    //    SNTP is lock-free coordinated with Link via esp32_sntp, HTTPS IP-geo
    //    shares Link's ~4.5 KB root CA bundle, location is cached in NVS
    //    namespace "fl_time", and the 12 KB worker self-deletes once ready.
    deviceClock.onReady([](const fl::net::world_clock::Snapshot& snap) {
        if (snap.mLocationValid) {
            duskToDawn.setLocation(snap.mLocation);
        }
    });
    if (deviceClock.begin() && deviceClock.hasLocation()) {
        // NVS-cached location is loaded synchronously in begin() -> Frame 1 ready!
        duskToDawn.setLocation(deviceClock.location());
    }
}

void loop() {
    // Poll services unconditionally every frame (24/7, even in daytime darkness).
    deviceLink.poll();
    deviceClock.poll();

    // If initial geolocation hit a transient outage before NVS caching, retry
    // on a bounded backoff (e.g. every 5 min) while rendering continues normally.
    static fl::u32 lastGeoRetryMs = 0;
    if (!deviceClock.hasLocation() &&
        deviceClock.status() == fl::net::world_clock::Status::ERROR &&
        (millis() - lastGeoRetryMs) >= 300000UL) {
        lastGeoRetryMs = millis();
        deviceClock.refreshLocation();
    }

    const float sunGain = duskToDawn.gain(deviceClock.utcEpoch());
    const float finalGain = baseBrightness * motionGain * sunGain;

    // Gate ONLY final LED output gain; still render/show black frames so
    // audio, PIR, Link OTA, and WorldClock never starve.
    renderAndQuantize(finalGain);
    FastLED.show();
}
```

### Four non-negotiable behavioral invariants

1. **Gate ONLY final LED gain — never `return;` early in darkness:**
   When `sunGain == 0.0f` (daytime) or `motionGain == 0.0f` (no PIR motion),
   keep `deviceLink.poll()`, `deviceClock.poll()`, PIR polling, and I2S audio
   draining every frame. If `loop()` sleeps or short-circuits in darkness,
   you cannot OTA-deploy to the fixture during the day.
2. **Fail-open on boot and before sync:**
   Keep `DuskToDawnConfig::mFallbackGain = 1.0f`, and if your sketch includes
   a PIR motion gate (such as FlowRing's sketch-local `MotionLight` helper),
   start it active on boot. When a user plugs in a freshly flashed device or
   runs an OTA reboot, seeing the LEDs light up immediately proves the
   controller booted cleanly instead of looking wedged.
3. **Share Wi-Fi between `Link` and `WorldClock`:**
   Let `Link` own Wi-Fi (`beginWiFi(nullptr, nullptr)`) and call
   `deviceClock.begin()` (not `beginWiFi()`). They coordinate SNTP safely
   through `esp32_sntp` and never overwrite each other's NVS namespaces
   (`"fl_link"` vs `"fl_time"`).
4. **Never call `nvs_flash_erase()` in sketch or library code:**
   Erasing NVS wipes saved Wi-Fi credentials, `fl_link` pairing keys, and
   `fl_time` cached coordinates, permanently severing remote OTA access.

---

## 2. Headless / wall-power readiness checklist

A sketch that works tethered to a PC over USB can silently freeze the moment
you move it to a power-only wall adapter. Verify every item before deploying:

- **No bare `while (!Serial)`:** Always use `fl::serial_wait(2000)` (enforced
  in `examples/` by the Rust C++ linter, FastLED#5680).
- **USB-CDC on boot (`ESP32-C3`/`C6`/`S3`/`H2`):**
  - Prefer `-DARDUINO_USB_CDC_ON_BOOT=0` on standalone wall-powered builds
    that do not require boot-time USB serial.
  - When `ARDUINO_USB_CDC_ON_BOOT=1` is required, rely on FastLED's bounded
    TX stall cap (`FL_ESP32_USB_CDC_TX_TIMEOUT_MS`, default `20 ms` + 0-ms
    backoff + automatic self-heal, FastLED#5677-#5681) — never override it to
    an unbounded wait.
- **Board-specific RF & antenna pins:**
  - On **Seeed XIAO ESP32-C6**, reserve `WIFI_ENABLE` (GPIO3) and
    `WIFI_ANT_CONFIG` (GPIO14) with a `FL_STATIC_ASSERT` against LED/mic/PIR
    pins and explicitly configure the antenna selector in `setup()` (do not
    assume Arduino's weak `initVariant()` runs).
- **Non-blocking `loop()`:** Bound I2S microphone reads per frame (e.g.
  `<= 4` blocks), guard exceptional stalls with a `dtMs` cap above the strip's
  normal frame period (e.g. `max(100 ms, 2 * max(wire_time_ms, render_time_ms))`),
  and avoid `delay()`.

---

## 3. Remote-OTA anti-brick contract

Once a fixture is installed in a ceiling, kitchen, or enclosure, a broken OTA
build forces physical disassembly. Treat these invariants as hard gates
before every `fbuild deploy ... --ota <device>`:

1. **Freeze critical build settings (`platformio.ini`):**
   Keep a known-good reference `platformio.ini` and verify `diff -u` is
   **empty** before building. Never casually alter:
   - `board` (e.g., `seeed_xiao_esp32c6`)
   - `platform` pin (e.g., `55.03.35`)
   - `board_build.partitions` (e.g., `min_spiffs.csv` — changing partition
     layout over OTA mismatches running slots)
   - `-DARDUINO_USB_MODE=1`, `-DARDUINO_USB_CDC_ON_BOOT=0`,
     `-DARDUINO_LOOP_STACK_SIZE=16384`, `-DNUM_LEDS=...`, and any sketch-level
     Link/feature build flags (e.g. `-DFLOWRING_LINK=1` in FlowRing)
2. **Verify OTA partition headroom before uploading:**
   Confirm `Flash` stays cleanly below the OTA app slot ceiling (e.g.,
   `< 1.88 MB` for `min_spiffs.csv` on 4 MB flash).
3. **Require post-reboot SHA-256 confirmation:**
   Deploy exclusively via `fbuild deploy <dir> -e <env> --ota <name>` (never
   raw flash tools) and record both the artifact `sha256sum` and the final
   confirmation line:
   `FastLED Link via relay: running firmware SHA-256 confirmed after reboot`.
4. **Respect the No-Upload Mandate:**
   Never push or PR local/personal installation `.ino` files to GitHub, and
   never flash a live installation without an explicit developer request for
   that deploy.
