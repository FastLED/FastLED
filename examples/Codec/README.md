# FastLED Codec Examples

This example decodes embedded JPEG, GIF and MPEG1 data and shows the result on a 32x32 LED matrix.

## Overview

The FastLED codec module decodes images and video through per-format headers (`fl/codec/jpeg.h`, `fl/codec/gif.h` and `fl/codec/mpeg1.h`). All three decoders are software implementations (JPEG uses TJpgDec); `fl::Jpeg::isSupported()` and `fl::Mpeg1::isSupported()` return true on every platform, subject to available memory.

## Files

| File | Purpose |
|------|---------|
| `Codec.ino` | UI buttons for JPEG, GIF and MPEG1, LED setup (data pin 3, `WS2812B`, `GRB`) |
| `codec_processor.{h,cpp}` | Decodes each format and copies the frame to the LEDs |
| `inlined_data.{h,cpp}` | Small sample media embedded in the sketch |

The sketch is filtered to boards with large memory (`// @filter: (memory is large)`).

## Basic Usage Pattern

`data` below is a `fl::span<const fl::u8>` holding the encoded bytes.

### JPEG Decoding
```cpp
#include "fl/codec/jpeg.h"

fl::JpegConfig config;
config.format = fl::PixelFormat::RGB888;
config.quality = fl::JpegConfig::Medium;

fl::string error_msg;
fl::FramePtr frame = fl::Jpeg::decode(config, data, &error_msg);
if (frame && frame->isValid()) {
    // frame->rgb() holds frame->size() CRGB pixels,
    // frame->getWidth() x frame->getHeight()
}
```

### MPEG1 Video Playback
```cpp
#include "fl/codec/mpeg1.h"
#include "fl/stl/detail/memory_file_handle.h"

fl::Mpeg1Config config;
config.mode = fl::Mpeg1Config::Streaming;
config.targetFps = 25;
config.skipAudio = true;

auto decoder = fl::Mpeg1::createDecoder(config);

auto stream = fl::make_shared<fl::memorybuf>(data.size());
stream->write(data);

if (decoder && decoder->begin(stream)) {
    const fl::u32 frameMs = 1000 / config.targetFps;
    fl::u32 frameStart = fl::millis();
    while (decoder->hasMoreFrames() &&
           decoder->decode() == fl::DecodeResult::Success) {
        fl::Frame frame = decoder->getCurrentFrame();
        displayFrame(frame);  // your function

        // targetFps does not pace playback, so wait out the rest of the frame
        const fl::u32 elapsed = fl::millis() - frameStart;
        if (elapsed < frameMs) {
            delay(frameMs - elapsed);
        }
        frameStart = fl::millis();
    }
    decoder->end();
}
```

## Performance Modes

### Immediate Mode (Default - Recommended for Real-Time)
- **Enabled by default**: `config.immediateMode = true`
- **Benefits**:
  - Minimal latency - frames available immediately after decode
  - Lower memory usage - no frame buffer vector allocation
  - Simpler code path - direct frame access
- **Best for**: Real-time LED applications, live video streaming

### Buffered Mode (Legacy)
- **Enable with**: `config.immediateMode = false`
- **Benefits**:
  - Multiple frame lookahead capability
  - Smoother playback for high-frame-rate content
- **Drawbacks**:
  - Adds frame buffering latency
  - Higher memory usage
- **Best for**: Non-real-time applications where smooth playback matters more than latency

## Memory Considerations

### Frame Buffer Sizes
- **RGB565**: 2 bytes per pixel
- **RGB888**: 3 bytes per pixel
- **RGBA8888**: 4 bytes per pixel

### Example Memory Usage
- 64x64 RGB888 frame: 12KB
- 32x32 RGB565 frame: 2KB
- MPEG1 streaming (2 buffers): 2x frame size

### Optimization Tips
1. Reduce matrix resolution for video playback
2. Keep `immediateMode` enabled to avoid extra frame buffers

## Error Handling

```cpp
fl::string error_msg;
if (!decoder->begin(stream)) {
    decoder->hasError(&error_msg);
    Serial.println(error_msg.c_str());
}
```

## Troubleshooting

**Memory allocation failures**
- Reduce frame resolution
- Decrease buffer frame count

**Poor video performance**
- Lower target FPS
- Reduce LED matrix size
- Check for memory fragmentation

**JPEG decode failures**
- Verify JPEG data integrity
- Check supported JPEG format (baseline only)
- Ensure adequate memory

## Further Reading

- [Common codec types](../../src/fl/codec/common.h)
