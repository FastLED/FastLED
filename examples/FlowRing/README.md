# FlowRing

Ten slow, flowing colour-wave moods for a **25 ft LED strip closed into a
ring** (457 LEDs at 60/m, about 2.4 m across), with sound reactivity that
*swells* rather than flashes.

```bash
pip install fastled
fastled examples/FlowRing
```

Pick a mood from **Mood**, or choose **Showcase** to drift through all ten
with long crossfades. Click **Audio Input** to use your microphone or drop in
a `.wav`. With no audio, **Sound Source → Auto** plays a built-in simulated
song (92 BPM, a 24 s verse/chorus arc), so you can always see the sound
response.

## Build the kitchen lights (XIAO ESP32-C6)

The XIAO ESP32-C6 board profile selects the kitchen wiring automatically.
In normal mode the INMP441 feeds FlowRing's sound envelopes instead of the
simulated song, and all ten moods auto-cycle in Showcase mode. Audio, PIR,
and FastLED Link OTA keep running in darkness while only the final LED gain
is gated. The strip starts lit on boot (fail-open so a reboot confirms life),
holds for five minutes after each PIR HIGH, and then fades smoothly to black
over five seconds; new motion cancels the fade. With `FLOWRING_LINK=1`,
`fl::net::WorldClock` and `fl::DuskToDawn` also discover UTC time and
IP-geolocated coordinates (cached in NVS namespace `"fl_time"`), gliding the
strip on at civil twilight dusk and dark from dawn to sunset (failing open
until synced, with a `Dusk to Dawn Only` toggle). The optional checkout mode
applies the motion gate to the four-pixel red blink. Other boards and the
browser keep the original FlowRing behavior unless you opt in.

### Parts and power

- Seeed Studio XIAO ESP32-C6, USB-C **data** cable and jumper wires.
- 5 V WS2812B strip, a regulated 5 V supply sized for your strip, fusing and
  wire rated for the current. Use the strip's specified worst-case current
  per pixel times your actual pixel count, not the four-pixel test load.
- 74AHCT125 or equivalent 3.3 V to 5 V data buffer, 330 Ω series resistor,
  0.1 µF bypass capacitor for the buffer and a 1,000 µF capacitor rated at
  least 6.3 V across the strip supply near its input. Observe polarity.
- INMP441 I²S breakout and active-high PIR module with **3.3 V-safe OUT**.

Disconnect power before wiring. Power the XIAO over USB and the strip
from its own 5 V supply, **not** through the XIAO. Tie all grounds together.
Keep the external +5 V off the USB rail and GPIOs. For long strips use
fused power injection along the run as required by the strip manufacturer.

### Wiring

| XIAO label | GPIO | Connect to | Override |
|---|---:|---|---|
| D3 | 21 | LED data buffer input | `PIN_DATA` |
| D10 | 18 | PIR OUT, input only | `FLOWRING_PIR_PIN` |
| D4 | 22 | INMP441 WS / LRCLK | `FLOWRING_I2S_WS` |
| D5 | 23 | INMP441 SCK / BCLK | `FLOWRING_I2S_BCLK` |
| D8 | 19 | INMP441 SD (data **out** of mic) | `FLOWRING_I2S_SD` |
| 3V3 | — | INMP441 VDD and L/R (right slot) | `FLOWRING_MIC_RIGHT=1` |
| GND | — | Mic GND, PIR GND, buffer GND, strip GND and supply negative | — |

1. Connect the buffer VCC to strip +5 V, bypass VCC to GND, and tie the
   selected 74AHCT125 channel's active-low OE to GND. Run its output through
   the resistor to strip **DIN**, following the strip arrows. Do not feed DOUT.
   Tie unused OE pins high and unused data inputs to GND; leave their outputs open.
2. Power the PIR per its module datasheet. If OUT can exceed 3.3 V, level
   shift it first. Keep the lens unobstructed and allow time for warm-up.
3. Keep mic wires short. Do not leave L/R floating: for a left-slot module
   tie it to GND and set `FLOWRING_MIC_RIGHT=0`. L/R is a strap, not WS.
   The sketch requests 16 kHz, with two 32-bit slots (1.024 MHz BCLK).

### Configure and build

Use `hardware.h` for the defaults. Every pin can be changed independently
by a compiler `-D` flag or a `#define` **before** `#include "hardware.h"`
in `FlowRing.ino`. Use actual GPIO numbers, not the digits after D. For
example, to move only the PIR to XIAO D2, use `#define FLOWRING_PIR_PIN 2`.
Use distinct, available pins and check your board's pinout. On another
RMT- and I²S-capable ESP32, set `FLOWRING_KITCHEN=1` and override the five
pins as needed. With Link enabled on the XIAO, reserve GPIO3 and GPIO14
for the antenna switch. The built-in antenna is selected by default; set
`FLOWRING_EXTERNAL_ANTENNA=1` only if an external antenna is connected.
To use the original sketch, disable both `FLOWRING_KITCHEN` and `FLOWRING_LINK`.

**Arduino IDE:** Install the Espressif ESP32 board package (3.3.5 used for
the build) and this FastLED checkout as an Arduino library. Open
`FlowRing.ino` with its sibling files, select **XIAO_ESP32C6**, disable USB
CDC on boot for standalone wall-powered deployments (`ARDUINO_USB_CDC_ON_BOOT=0`),
select a 4 MB flash layout with two OTA slots (Minimal SPIFFS), and pick the
board's USB port. Start with `#define FLOWRING_CHECK 1` and `#define NUM_LEDS 512`
above the hardware include. Replace 512 with your strip's addressable count
(at least four); it is the bench frame length, not a measured strip length.
Verify before uploading. Remove `FLOWRING_CHECK` or set it to 0 and rebuild
for the full effect. Keep your actual `NUM_LEDS` setting in both builds.

**fbuild from the FastLED repository root** (Bash, Git and `uv` installed):
The following creates a separate build folder with the local library, so it
does not overwrite your project configuration. Set `-DNUM_LEDS=512` in the
comment block at the top of `FlowRing.ino` to your actual addressable count
**before either build**. The extraction step below is required: it converts
that comment block into the ini file fbuild reads. Repeat it after changing
flags, and recopy the sources after editing.

```bash
project=$(mktemp -d)
mkdir -p "$project/lib/FastLED" "$project/src"
cp -R src library.json library.properties "$project/lib/FastLED/"
cp examples/FlowRing/*.{ino,h,cpp} "$project/src/"
sed -n '/^\/\/ fbuild:ini begin$/,/^\/\/ fbuild:ini end$/{
  /fbuild:ini/d
  s|^// ||p
}' examples/FlowRing/FlowRing.ino > "$project/platformio.ini"
uv run fbuild build "$project" -e check
uv run fbuild port scan
```

Select the XIAO by its USB serial, especially if several ESP boards are
attached. The next commands **replace the board firmware**. Substitute the
serial reported by the scan, and close other serial monitors first.

```bash
port='ser=REPLACE_WITH_USB_SERIAL'
uv run fbuild deploy "$project" -e check -p "$port"
uv run fbuild monitor "$project" -e check -p "$port"
```

### Verify each subsystem

1. Trigger motion. At 115200 baud, check that only pixels 1–4 blink red, half a second on
   and half a second off. If dark, check DIN, common ground, OE and power.
2. Step away until `PIR=0`, cross the lens, and look for `PIR=1` followed
   by `PIR=0` after the module's hold time. Check the delay/retrigger setting
   if it stays high.
3. Compare `level` in a quiet room with several claps. It is the highest
   RMS level observed since the last report, not calibrated dB. `blocks`
   should keep increasing even after `gain` reaches zero.
   `mic=I2S` alone does not prove sound capture. For a flat signal check the
   slot strap, WS versus BCLK, SD and mic power.
4. Close the monitor. For the full ring, run `uv run fbuild build "$project" -e xiao`
   and `uv run fbuild deploy "$project" -e xiao -p "$port"`. The normal
   effect responds gradually to sound rather than flashing on each clap.

### FastLED Link updates

The inline recipe sets `-DFLOWRING_LINK=1`. For Arduino IDE builds, add
`#define FLOWRING_LINK 1` before `hardware.h` instead. Use a USB deployment
first to install the two-slot `min_spiffs.csv` layout; do not use Huge APP
for OTA. Wi-Fi and device pairing must already be provisioned in the ESP32's
nonvolatile storage. The sketch uses those saved settings; it never needs
a password or pairing code in the source. Logging into fbuild authenticates
the computer, not the controller.

Confirm `wifi=1 claimed=1` in the serial monitor and check the controller
name at [FastLED Link](https://fastled.dev/link). Close the monitor, then:

```bash
uv run fbuild login
uv run fbuild link list
uv run fbuild build "$project" -e xiao
uv run fbuild deploy "$project" -e xiao --ota YOUR_CONTROLLER_NAME
```

Confirm the new image boots and reconnects. Keep Link enabled in later
images for subsequent updates. `wifi=0` means the board has not acquired
an address. With no network, local motion and audio continue working.

## Sizing for your rope

Set `RING_FEET` and `PIXELS_PER_METER` at the top of `FlowRing.ino`.
`PIXELS_PER_METER` counts *addressable pixels*, not LEDs:

| Rope | px/m | 25 ft | 30 ft |
|------|------|-------|-------|
| 5V WS2812B neon, 60 LEDs/m, 1:1 | 60 | 457 | 548 |
| 5V WS2812B neon, 96 LEDs/m, 1:1 | 96 | 731 | 877 |
| 12V WS2811 neon, 60 LEDs/m, 3 LEDs per IC | 20 | 152 | 182 |
| Consumer RGBIC rope (Govee style) | ~14 | 106 | 128 |

Ropes are sold in 5 m (16.4 ft) rolls, so a 25 or 30 ft ring is two rolls
joined. Inject power at both ends. Every mood is resolution independent.

## The ten moods

| # | Mood | Feeling | Engine | What the sound does |
|---|------|---------|--------|---------------------|
| 1 | Tidepool | serene | four layered sine swells, ocean palette | louder music raises the sea-foam crests |
| 2 | Aurora Veil | wonder | ring-seamless 3D noise curtains | mids open the curtains, treble adds fine detail |
| 3 | Molten Glass | sensual | Animartrix `LAVA1` sampled onto the ring | level and beat blooms deepen the glow |
| 4 | Polar Drift | contemplative | Animartrix `POLAR_WAVES` | loudness slowly bends time faster |
| 5 | Moonlit Water | melancholy | Animartrix `WATER` | beat blooms brighten it like glints |
| 6 | Ink in Water | mysterious | stable-fluids solver, Ink colours | beats let beads of ink into a slow current |
| 7 | Nebula Current | dreamy | stable-fluids solver, Aurora colours | level stirs the current around the ring |
| 8 | Heartbeat Ripples | romantic | 2D wave simulation, rose and gold | beats drop ripples; silence lets one fall every few seconds |
| 9 | Twin Currents | balance | warm and cool gradients flowing in opposite directions | bass and a warm mood push the warm side, treble the cool side; beats light the seam |
| 10 | Spectral Halo | joy | slowly turning rainbow with three orbiting lobes | the bass, mid and treble lobes swell with their bands |

The 2D engines render right-sized grids (8×8 for `FluidSim` and `WATER`,
12×12 for `LAVA1` and `POLAR_WAVES`, and 20×20 for `WaveFx`), and
precomputed integer `GridTap` weights bilinearly sample a circle out of them
straight into 8.8 fixed point — hitting 54–63.4 FPS on a 512-LED ESP32-C6
with zero per-pixel software floating point.

## Making sound look elegant

Fast attacks are what make audio-reactive LEDs look twitchy. FlowRing follows
one rule: **audio never moves anything directly.** All sound goes through
`Swell` (`swell.h`), and concepts only see its smoothed outputs:

* **Envelopes, not samples.** Level and the three bands rise with a ~450 ms
  attack and fall with a ~2.2 s release (both are UI sliders). The ring
  breathes up into a chorus and settles slowly after it.
* **Beats become blooms.** Beats closer than 380 ms count as one. Each beat
  adds to a target that decays over ~1.6 s, and the visible bloom follows it
  with a ~260 ms attack. A kick reads as a soft swell of light.
* **Music speeds up time, not position.** Each concept runs on its own clock.
  The clock rate is `pace × (1 + drive)`, where `drive` follows loudness with
  a 2.5 s attack and 4.5 s release. A song building makes the flow quicken,
  and nothing ever jumps.
* **Discrete events stay gentle.** Ink drops and ripples land at golden-ratio
  steps around the ring, at most one per 380 ms, and the medium smooths them
  out.
* **Adaptive gain.** Peak trackers relax over ~15 s, so a quiet room still
  reaches full scale and a loud one does not saturate.
* **Mood colour.** The processor's mood valence tints *Twin Currents* toward
  warm or cool over ~6 s.

**Reactivity** scales every effect at once: at 0 the sketch is an ambient
lamp, and at 1 it responds fully. Turn on **Debug: Print Sound** to watch the
envelopes in the console.

## 8.8 colour pipeline

Slow, dim gradients are where 8-bit maths falls apart. Each 8-bit stage
(palette brightness, scaling, adding, crossfades, global brightness)
rounds again, and the errors stack into visible stair steps. FlowRing does
all colour maths in 8.8 fixed point (`fl::CRGB16`, three `fl::u8x8`
channels) and converts to 8-bit **once**, when the frame goes to the strip
(`hd.h`):

* Palettes use `ColorFromPaletteHD` with a 16-bit position and an 8.8
  brightness.
* The 2D engines draw right-sized 8-bit grids, and the ring samples them
  bilinearly straight into 8.8 via precomputed integer weights (`GridTap`),
  so values between cells keep their fraction instead of flattening into
  8-bit plateaus.
* A 33-entry integer 8.8 perceptual curve (`gamma135_88()`), brightness, and
  `TypicalLEDStrip` colour correction are folded into one 8.8 pass during the
  final conversion. FastLED's own brightness, correction and dither are set
  to neutral, so nothing re-quantizes the frame after it.
* **Dither 8.8 → 8-bit** (on by default) uses two-tier WS2812B low-end
  dithering: values below level `1` round to nearest without dithering (no
  `0↔1` sparkle), levels `1..5` use spatial-only ordered dithering (zero
  temporal shimmer while smoothing WS2812B's coarse low end through a
  diffuser), and levels `>= 6` use spatiotemporal 60+ Hz golden-ratio
  dithering for full 8.8 depth.

Measured on Tidepool's green channel at brightness 160 with
`TypicalLEDStrip` correction, as mean error against the exact value:

| Pipeline | Mean error (8-bit steps) |
|----------|--------------------------|
| Old: 8-bit at every stage, FastLED brightness and correction | 0.98 |
| 8.8, one rounding at the end | 0.19 |
| 8.8 with dither, averaged over 64 frames | 0.05 |

## Files

* `FlowRing.ino`: UI, audio wiring, Link/WorldClock dusk-to-dawn gating, mood selection, showcase and crossfade.
* `hardware.h`: kitchen profile, pin overrides, microphone channel and checkout mode.
* `motion.h`: fail-open PIR motion hold and smooth fade-out helper.
* `swell.h/.cpp`: slow-attack sound model, plus the simulated song.
* `concepts.h/.cpp`: the ten renderers.
* `hd.h`: 8.8 integer colour helpers, `GridTap` sampling, `gamma135_88()`, and two-tier dithered 8-bit conversion.
