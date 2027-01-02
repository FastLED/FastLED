# Simple Audio Visualization

Note: the code is in `simple.h` (with `fx_audio.h`), which `Audio.ino` does not include; include it from your own sketch to run it.

It draws audio data into a 128x128 framebuffer that scrolls upward, then downscales it to a 64x64 matrix.

## Hardware

- Output: 64x64 LEDs (4,096), `NEOPIXEL` on data pin 3 (`PIN_DATA`)
- Audio input: `fl::UIAudio` (microphone or audio file in the web compiler)
- Memory: a 128x128 framebuffer (49,152 bytes) plus the 64x64 output buffer (12,288 bytes)

## UI Controls

### Visualization
- **Enable volume visualization** - green dot that follows the peak sample
- **Enable RMS visualization** - blue dot that follows the RMS level
- **Enable FFT visualization** - frequency bins colored with `HeatColors_p` (on by default)
- **Enable pitch detection** - magenta dot for the detected MIDI note

A yellow dot showing the smoothed (attack/decay) level is always drawn.

### Audio Processing
- **Fade time Seconds** - how quickly the tracked level decays (0 to 4)
- **Attack time Seconds** - how quickly it rises (0 to 4)
- **outputTimeSec** - output smoothing (0 to 2)

### General
- **Freeze frame** - pause the visualization
- **Advance frame** - step while frozen
- **Fade to black by** - trail fade per frame (0 to 20)
