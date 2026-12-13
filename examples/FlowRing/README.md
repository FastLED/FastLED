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

The 2D engines render a 32×32 grid, and `Fx2dTo1d` bilinearly samples a
circle out of it. That is the AnimartrixRing technique applied to fluid and
wave simulations too.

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
* The 2D engines draw their usual 8-bit 32×32 grid. The ring samples it
  bilinearly straight into 8.8, so values between cells keep their
  fraction instead of flattening into 8-bit plateaus.
* Brightness and `TypicalLEDStrip` colour correction are folded into one
  8.8 gain during the final conversion. FastLED's own brightness,
  correction and dither are set to neutral, so nothing re-quantizes the
  frame after it.
* **Dither 8.8 → 8-bit** (on by default) rounds each channel at level 8 or
  above up or down on a golden-ratio pattern over LED, channel and frame.
  Over a few frames the LED averages to the true 8.8 value. Darker levels
  round to nearest instead, because toggling 0↔1 or 3↔4 is a big relative
  jump that can flicker at a long strip's frame rate.

Measured on Tidepool's green channel at brightness 160 with
`TypicalLEDStrip` correction, as mean error against the exact value:

| Pipeline | Mean error (8-bit steps) |
|----------|--------------------------|
| Old: 8-bit at every stage, FastLED brightness and correction | 0.98 |
| 8.8, one rounding at the end | 0.19 |
| 8.8 with dither, averaged over 64 frames | 0.05 |

## Files

* `FlowRing.ino`: UI, audio wiring, mood selection, showcase and crossfade.
* `swell.h/.cpp`: slow-attack sound model, plus the simulated song.
* `concepts.h/.cpp`: the ten renderers.
* `hd.h`: 8.8 colour helpers and the single dithered 8-bit conversion.
