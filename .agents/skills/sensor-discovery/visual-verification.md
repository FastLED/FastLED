# Visual verification for installed sensors

Use the [shared discovery procedure](SKILL.md) for permissions, pin safety,
evidence and recovery. Confirm that the indicator, output pin, supply,
pixel protocol, length and current limit match the installation. Use a known
onboard indicator or host trace when the strip is unavailable. Never convert
an unknown sensor input to an output for this test.

## Prove the display independently

1. Start dark. Show a dim test pixel independent of sensor state. Verify red,
   green and blue order, the first address and the far end. Ask the operator
   what appeared. A firmware hash alone cannot prove light output.
2. For speed, compute position from elapsed time. For a one-second pass of
   800 pixels, a point moves about 20 positions per frame at 40 fps. Paint
   the intervening addresses as a dim trail if every address must light.
3. For isolation, clear the previous frame and advance exactly one index
   per submitted frame, wrapping after the final address. Disable other
   overlays during this test. For 800 RGB WS2812 pixels on one wire,
   800 × 24 bits at 800 kbit/s takes 24 ms plus latch time per full frame.
   At 40 fps, an isolated pass takes 20 seconds. Measure submitted frame
   count and elapsed time over the same boot. Report dropped frames separately.
4. Use unsigned elapsed time from a monotonic clock. When a frame is due,
   render once and return to polling. Never delay, spin until a deadline or
   run catch-up bursts. Service sensors and OTA on every loop. The driver
   can block during transmission. Use hardware capture for short pulses.

## Assign groups before the trial

Use one-based physical labels. An unknown installation gets groups by
**candidate pin** first. Publish that legend and keep it stable. Once
verified, use these role defaults. Clear expired groups on every redraw.

| Pixels | Color | Positive trial | Quiet or negative control |
| --- | --- | --- | --- |
| 1–5 | Red for PIR | Cross the field after warm-up | Remain still beyond the module hold time |
| 6–10 | Green for IR range | Move a target between two known distances | Hold it outside the threshold, with the PIR shielded |
| 11–15 | Blue for sound | Make two separated claps | Record room noise first and leave the target still |
| 16 onward | Five per additional sensor | Apply one known stimulus | Remove it and reproduce the baseline |

Use a documented range threshold with hysteresis and valid readings only.
Record near and far values and units. Reject invalid, stale and out-of-range
samples. A digital proximity output provides a threshold crossing only.
An IR remote receiver needs a remote burst test instead. For sound log the
envelope or peak against the noise floor. For each new sensor define its
raw measurement, validity, trigger, release and visible hold time. Repeat
independent trials twice, with other sources quiet. Require matching raw
events, visible onset and release. Treat simultaneous responses as ambiguous.
If the strip is short, page through groups or test one source at a time.

## Optional display helper

Include `ci/sensor_boards/feedback.h` in an authorized diagnostic. Keep one
`sensor_feedback::Activity traffic;` alive for the display. After a successful
application send or receive, pass the signed byte count to
`traffic.onNetworkActivity(bytes);`. In the main render loop, after clearing
the diagnostic buffer, use the following with a span of pixels and validated
application states.

```cpp
sensor_feedback::group(strip, 0, motion, fl::CRGB(32, 0, 0));
sensor_feedback::group(strip, 1, nearTarget, fl::CRGB(0, 32, 0));
sensor_feedback::group(strip, 2, sound, fl::CRGB(0, 0, 32));
traffic.overlay(strip, nowMs);
FastLED.show();
```

An 80 ms white pulse temporarily overrides pixel 1. The other four PIR
pixels remain red. Redraw the base layer before each overlay. Bursts
coalesce and continuous traffic may keep white lit. Disable the overlay
when measuring the strip or if self-generated telemetry masks the signal.
Verify with idle, a known transfer and idle again. A successful local send
does not establish remote delivery.

## Why use onNetworkActivity

FastLED's `EngineEvents::Listener` handles frame and lifecycle callbacks
in `src/fl/system/engine_events.h`. A network worker must never walk that
listener list or call show. `Link::onStatus` and `Link::onProgress` cover
connection state and OTA progress. `NetworkDetector` checks radio state.
None sees all payload transfers. Arduino NetworkEvents covers lifecycle
changes. Linux's [netdev LED trigger](https://github.com/torvalds/linux/blob/master/drivers/leds/trigger/ledtrig-netdev.c)
also separates link state from transmit and receive activity.

Use the local hook now. It records only instrumented I/O. On ESP32 the
producer sets an atomic flag. The render loop consumes it once per frame.
On targets without real atomics keep both calls on the same thread.
Keep `onNetworkEvent` for a future typed lifecycle API. If several transports
need shared reporting, feed successful sends and receives into a common
pending RX/TX mask and dispatch once on the application thread before
rendering. Test background delivery, idle cost and duplicate accounting
before changing the core listener interface.
