// FL_AGENT_ALLOW_NEW_EXAMPLE
// @filter: (memory is large)

/// @file    AudioEncoder.ino
/// @brief   Record audio to a file while the LEDs keep animating
/// @example AudioEncoder.ino
///
/// Writing audio to flash or an SD card stalls now and then, sometimes for
/// hundreds of milliseconds. fl::AudioEncoder takes the samples and returns at
/// once; on ESP32 a background task compresses and writes them, on the CPU you
/// choose, so the LEDs do not wait for the card.
///
/// It runs with no wiring: five seconds of a generated tune go to
/// /recording.wav in the board's own flash. Set USE_MICROPHONE or USE_SD_CARD
/// for the real thing. Prefer the SD card for long recordings: an ESP32 pauses
/// both CPUs for a moment whenever it writes to its own flash, which no
/// background task can hide.
///
/// LEDs: red while recording, yellow while the file is finished, green when it
/// is complete, purple if something failed (see the serial monitor).

#include <FastLED.h>

#include "fl/codec/audio_encoder.h"
#include "fl/fs/embedded/embedded_fs.h"
#include "fl/fs/fs.h"
#include "fl/math/math.h"

#define USE_MICROPHONE 0 // 1 for an INMP441 on the pins below
#define USE_SD_CARD 0    // 1 to record to an SD card instead of flash

// The board's flash storage must be formatted once. 1 does that if it cannot
// be read, which ERASES anything stored there.
#define FORMAT_FLASH_IF_NEEDED 0

#define DATA_PIN FL_PIN_CLOCKLESS_1
#define NUM_LEDS 60
#define SD_CS_PIN 5
#define MIC_WS_PIN 7
#define MIC_SD_PIN 8
#define MIC_CLK_PIN 4

#if USE_SD_CARD
#include <SD.h> // so that the Arduino builder finds the library
#include <SPI.h>
#endif

const int kSampleRate = 16000;
const int kSeconds = 5;
const char *kPath = "/recording.wav";

CRGB leds[NUM_LEDS];
CRGB statusColor = CRGB::Purple;
fl::FileSystem storage;
fl::AudioEncoder recorder;
fl::u32 samplesRecorded = 0;
fl::u32 longestEncodeUs = 0;
fl::u32 longestFrameMs = 0;
bool reported = false;

#if USE_MICROPHONE
fl::shared_ptr<fl::audio::IInput> microphone;
#endif

void record(fl::span<const fl::i16> samples) {
    const fl::u32 start = fl::micros();
    recorder.encode(samples);
    longestEncodeUs = fl::max(longestEncodeUs, fl::u32(fl::micros() - start));
    samplesRecorded += samples.size();
}

// Hand over whatever audio has arrived since the last frame.
void captureAudio() {
#if USE_MICROPHONE
    while (fl::audio::Sample sample = microphone->read()) {
        record(sample.pcm());
    }
#else
    static const float kNotes[] = {262, 330, 392, 523, 392, 330};
    static fl::u32 startMs = fl::millis();
    static float phase = 0;
    const fl::u32 due = (fl::millis() - startMs) * kSampleRate / 1000;
    fl::i16 block[128];
    while (samplesRecorded + 128 <= due) {
        const float note = kNotes[samplesRecorded / (kSampleRate / 4) % 6];
        for (fl::i16 &sample : block) {
            sample = fl::i16(8000 * fl::sinf(phase));
            phase += 2 * FL_M_PI * note / kSampleRate;
            if (phase > 2 * FL_M_PI) {
                phase -= 2 * FL_M_PI;
            }
        }
        record(block);
    }
#endif
}

bool startRecording() {
#if USE_SD_CARD
    const bool mounted = storage.beginSd(SD_CS_PIN);
#else
    const bool mounted = storage.begin(fl::getEmbeddedFs(FORMAT_FLASH_IF_NEEDED));
#endif
    if (!mounted) {
        Serial.println("No storage. Flash may need FORMAT_FLASH_IF_NEEDED 1.");
        return false;
    }

#if USE_MICROPHONE
    fl::string error;
    microphone = fl::audio::IInput::create(
        fl::audio::Config::CreateInmp441(MIC_WS_PIN, MIC_SD_PIN, MIC_CLK_PIN,
                                         fl::audio::AudioChannel::Right,
                                         kSampleRate),
        &error);
    if (!microphone) {
        Serial.println(error.c_str());
        return false;
    }
    microphone->start();
#endif

    fl::AudioEncoder::Config config;
    config.sampleRate = kSampleRate;
    config.core = 0; // Arduino's loop() runs on core 1 of a dual-core ESP32
    if (!recorder.begin(config, storage.openWrite(kPath))) {
        fl::string why;
        recorder.hasError(&why);
        Serial.println(why.c_str());
        return false;
    }
    return true;
}

// Once, when the recorder is done with the file.
void report() {
    const auto stats = recorder.stats();
    fl::string why;
    if (recorder.hasError(&why)) {
        statusColor = CRGB::Purple;
        Serial.print("Recording failed: ");
        Serial.println(why.c_str());
        return;
    }
    statusColor = CRGB::Green;
    Serial.print("Saved samples: ");
    Serial.println(stats.encodedSamples);
    Serial.print("Dropped samples: ");
    Serial.println(stats.droppedSamples);
    Serial.print("Most samples waiting: ");
    Serial.println(stats.peakBacklogSamples);
    Serial.print("Longest encode() call, microseconds: ");
    Serial.println(longestEncodeUs);
    Serial.print("Longest LED frame, milliseconds: ");
    Serial.println(longestFrameMs);
    Serial.print("File size, bytes: ");
    Serial.println(storage.openRead(kPath).size());
}

void setup() {
    Serial.begin(115200);
    fl::serial_wait(2000);
    FastLED.addLeds<WS2812B, DATA_PIN, GRB>(leds, NUM_LEDS);
    FastLED.setBrightness(64);
    if (startRecording()) {
        statusColor = CRGB::Red;
        Serial.println("Recording");
    } else {
        reported = true;
    }
}

void loop() {
    if (samplesRecorded < fl::u32(kSampleRate) * kSeconds && !reported) {
        captureAudio();
        if (samplesRecorded >= fl::u32(kSampleRate) * kSeconds) {
            recorder.end(); // returns at once; the task finishes the file
            statusColor = CRGB::Yellow;
        }
    }
    static fl::u32 lastFrameMs = fl::millis();
    const fl::u32 now = fl::millis();
    longestFrameMs = fl::max(longestFrameMs, now - lastFrameMs);
    lastFrameMs = now;
    if (!reported && !recorder.isBusy()) {
        report();
        reported = true;
    }

    fadeToBlackBy(leds, NUM_LEDS, 40);
    leds[beatsin16(20, 0, NUM_LEDS - 1)] = statusColor;
    FastLED.show();
}
