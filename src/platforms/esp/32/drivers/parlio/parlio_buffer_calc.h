/// @file parlio_buffer_calc.h
/// @brief Buffer size calculations for PARLIO DMA buffers
///
/// Provides unified calculations for PARLIO buffer sizing, LED boundary alignment,
/// and reset time padding. All calculations are pure math with no hardware dependencies.

#pragma once

// IWYU pragma: private

#include "platforms/esp/is_esp.h"

#include "fl/stl/compiler_control.h"
#include "fl/stl/static_assert.h"
#include "fl/log/log.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

// Total DMA ring buffer memory cap (all 3 ring buffers combined)
// Prevents OOM on constrained platforms while allowing streaming for large LED counts
// Override via build flags: -DFASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES=<bytes>
#ifndef FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES
  #if defined(FL_IS_ESP_32C6) || defined(FL_IS_ESP_32S3)
    // ESP32-C6/S3: 256 KB total (fits in ~512 KB SRAM, leaves room for other allocations)
    #define FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES (256UL * 1024UL)
  #elif defined(FL_IS_ESP_32P4)
    // ESP32-P4: 512 KB total (better performance, larger SRAM available)
    #define FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES (512UL * 1024UL)
  #else
    // Conservative default for unknown platforms
    #define FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES (256UL * 1024UL)
  #endif
#endif

// Minimum cap validation (supports at least 1 LED × 16 lanes)
FL_STATIC_ASSERT(FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES >= 12UL * 1024UL,
              "FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES too small (minimum 12 KB)");

// PSRAM ring buffer memory cap (used when PSRAM is available at runtime)
// Much larger than internal SRAM cap since PSRAM provides ~8MB on ESP32-P4
// Override via build flags: -DFASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM=<bytes>
#ifndef FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM
  #if defined(FL_IS_ESP_32P4)
    // ESP32-P4: 2 MB (has ~8MB PSRAM, generous allocation for 5+ channels)
    #define FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM (2UL * 1024UL * 1024UL)
  #else
    // Other platforms: 1 MB (conservative default)
    #define FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM (1UL * 1024UL * 1024UL)
  #endif
#endif

/// LEDs (3 bytes each) one ring buffer holds when a frame has to be streamed.
/// FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL, if the user defines it, also caps the
/// single buffer a whole frame would otherwise get.
#ifdef FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL
constexpr size_t kParlioRingLeds = FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL;
#else
constexpr size_t kParlioRingLeds = 300;
#endif

/// Lane bytes to size the DMA buffers for, given the frame's real lane bytes.
inline size_t parlioSizedLaneBytes(size_t laneBytes) FL_NO_EXCEPT {
#ifdef FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL
    const size_t cap = kParlioRingLeds * 3;
    return laneBytes < cap ? laneBytes : cap;
#else
    return laneBytes;
#endif
}

//=============================================================================
// Buffer Size Calculator - Unified DMA Buffer Size Calculations
//=============================================================================

/// @brief Unified calculator for PARLIO buffer sizes
///
/// Consolidates all buffer size calculations into a single, tested utility.
/// Wave8 expands each input byte to 64 pulses (8 bits × 8 pulses per bit).
/// Transposition packs pulses into bytes based on data_width.
struct ParlioBufferCalculator {
    size_t mDataWidth;
    bool mUseWave3;
    u32 mClockFreqHz;
    bool mSpi = false; ///< Clocked output: clock and data on a 2-bit bus

    /// @brief Calculator for clocked (SPI) output
    static ParlioBufferCalculator forSpi() FL_NO_EXCEPT {
        ParlioBufferCalculator calc{2};
        calc.mSpi = true;
        return calc;
    }

    /// @brief Construct for wave8 mode (default, backward compatible)
    explicit ParlioBufferCalculator(size_t dataWidth) FL_NO_EXCEPT
        : mDataWidth(dataWidth), mUseWave3(false), mClockFreqHz(8000000) {}

    /// @brief Construct with explicit wave mode and clock frequency
    ParlioBufferCalculator(size_t dataWidth, bool useWave3, u32 clockFreqHz) FL_NO_EXCEPT
        : mDataWidth(dataWidth), mUseWave3(useWave3), mClockFreqHz(clockFreqHz) {}

    /// @brief Calculate output bytes per input byte after wave encoding + transpose
    /// @return Output bytes per input byte
    size_t outputBytesPerInputByte() const FL_NO_EXCEPT {
        if (mSpi) {
            return 4; // 8 bits x 2 clock phases x 2 lines
        }
        if (mUseWave3) {
            // Wave3: 8 LED bits × 3 ticks = 24 bits = 3 bytes per input byte per lane
            return 3 * mDataWidth;
        }
        if (mDataWidth <= 8) {
            // Wave8 bit-packed: 64 pulses packed into (8 / mDataWidth) ticks per byte
            size_t ticksPerByte = 8 / mDataWidth;
            return (64 + ticksPerByte - 1) / ticksPerByte;
        } else if (mDataWidth == 16) {
            // 16-bit mode: 64 pulses × 2 bytes per pulse = 128 bytes
            return 128;
        }
        return 8; // Fallback
    }

    /// @brief Idle-low bytes sent before the first LED bit of a frame
    ///
    /// On an ESP32-C6 the first tick of a 16-bit wide transfer stays on the
    /// pins about 300 ns too long and corrupts the first LED bit (measured on
    /// lane 0). One wave unit of zeros gives that tick nothing to stretch.
    /// 1- to 8-bit buses do not show it, so they send no lead-in.
    size_t FL_IRAM frontPaddingBytes() const FL_NO_EXCEPT {
        return mDataWidth == 16 ? transposeBlockSize() : 0;
    }

    /// @brief Bytes of zeros sent around the LED data (lead-in plus trailer)
    ///
    /// The trailer is one wave unit per lane; transmission is not stable
    /// without it.
    size_t boundaryPaddingBytes() const FL_NO_EXCEPT {
        if (mSpi) {
            return 0; // the protocol has its own start and end frames
        }
        const size_t back_padding = (mUseWave3 ? 3 : 8) * mDataWidth;
        return frontPaddingBytes() + back_padding;
    }

    /// @brief Calculate DMA buffer size for given input bytes (includes boundary + reset padding)
    /// @param inputBytes Number of input bytes to transmit
    /// @param reset_us Reset time in microseconds (default: 0)
    /// @return Total DMA buffer size in bytes (front_pad + pixel data + back_pad + reset_pad)
    size_t dmaBufferSize(size_t inputBytes, u32 reset_us = 0) const FL_NO_EXCEPT {
        size_t front_back_padding = boundaryPaddingBytes();
        size_t pixel_bytes = inputBytes * outputBytesPerInputByte();
        size_t reset_padding = resetPaddingBytes(reset_us);
        return front_back_padding + pixel_bytes + reset_padding;
    }

    /// @brief Calculate transpose output block size for populateDmaBuffer
    /// @return Block size in bytes for transpose operation
    size_t FL_IRAM transposeBlockSize() const FL_NO_EXCEPT {
        if (mUseWave3) {
            // Wave3: 3 bytes per input byte per lane
            return 3 * mDataWidth;
        }
        if (mDataWidth <= 8) {
            size_t ticksPerByte = 8 / mDataWidth;
            size_t pulsesPerByte = 64;
            return (pulsesPerByte + ticksPerByte - 1) / ticksPerByte;
        } else if (mDataWidth == 16) {
            return 128; // 64 pulses × 2 bytes per pulse
        }
        return 8; // Fallback
    }

    /// @brief Calculate additional bytes needed for reset time padding
    /// @param reset_us Reset time in microseconds
    /// @return Bytes to append for reset padding (all-zero bytes)
    ///
    /// Calculation uses mClockFreqHz to compute time per wave unit:
    /// - Wave8: 64 ticks per Wave8Byte. At 8MHz (125ns/tick): 8µs per Wave8Byte.
    /// - Wave3: 24 ticks per Wave3Byte. At 2.4MHz (416.7ns/tick): 10µs per Wave3Byte.
    /// - Formula: us_per_unit = (ticks_per_unit * 1,000,000) / mClockFreqHz
    /// - Padding bytes = ceil(reset_us / us_per_unit) × bytes_per_unit × mDataWidth
    size_t resetPaddingBytes(u32 reset_us) const FL_NO_EXCEPT {
        if (reset_us == 0) {
            return 0;
        }

        // Ticks and bytes per wave unit depend on encoding mode
        size_t ticks_per_unit;
        size_t bytes_per_unit;
        if (mUseWave3) {
            ticks_per_unit = 24;  // 8 LED bits × 3 ticks per bit
            bytes_per_unit = 3;   // 1 Wave3Byte = 3 bytes
        } else {
            ticks_per_unit = 64;  // 8 LED bits × 8 ticks per bit
            bytes_per_unit = 8;   // 1 Wave8Byte = 8 bytes
        }

        // Calculate microseconds per wave unit: (ticks × 1,000,000) / clock_hz
        // Use u64 to avoid overflow
        u32 us_per_unit = static_cast<u32>(
            (static_cast<u64>(ticks_per_unit) * 1000000ULL + mClockFreqHz - 1) / mClockFreqHz);
        if (us_per_unit == 0) {
            us_per_unit = 1;  // Safety floor
        }

        // Calculate number of wave units needed (round up)
        size_t num_units = (reset_us + us_per_unit - 1) / us_per_unit;

        // Convert to byte count (bytes_per_unit per wave unit)
        return num_units * bytes_per_unit;
    }

    /// @brief Bytes to allocate per DMA buffer for a frame
    /// @param laneBytes LED data bytes per lane
    /// @param reset_us Reset time in microseconds (for padding calculation)
    /// @param numRingBuffers Number of ring buffers used when streaming
    /// @param totalCapBytes Memory cap for all ring buffers together
    ///
    /// A frame that fits one DMA transfer gets one buffer holding all of it.
    /// Between two transfers the line idles LOW until an interrupt starts the
    /// next one, and a long enough gap latches the strip mid-frame. Only a
    /// frame above that limit is streamed.
    size_t calculateRingBufferCapacity(size_t laneBytes, u32 reset_us, size_t numRingBuffers = 3,
                                       size_t totalCapBytes = FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES) const FL_NO_EXCEPT {
        if (fullFrameFitsOneBuffer(laneBytes, reset_us, numRingBuffers, totalCapBytes)) {
            return dmaBufferSize(laneBytes, reset_us) + kRingSafetyMargin;
        }
        return streamingBufferCapacity(laneBytes, reset_us, numRingBuffers, totalCapBytes);
    }

    /// @brief Bytes to allocate per DMA buffer when a frame is streamed
    ///
    /// Holds kParlioRingLeds LEDs, or a third of that on buses so wide that
    /// they do not fit one transfer, but never more than the frame needs.
    size_t streamingBufferCapacity(size_t laneBytes, u32 reset_us, size_t numRingBuffers = 3,
                                   size_t totalCapBytes = FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES) const FL_NO_EXCEPT {
        // Buffers split on 3-byte boundaries, so the last one can take up to
        // 5 bytes more than an even share.
        auto share = [numRingBuffers](size_t bytes) { return (bytes / numRingBuffers / 3 + 2) * 3; };

        size_t bufferBytes = kParlioRingLeds * 3;
        if (!fullFrameFitsOneBuffer(bufferBytes, reset_us, numRingBuffers, totalCapBytes)) {
            bufferBytes = share(bufferBytes);
        }
        if (bufferBytes > share(laneBytes)) {
            bufferBytes = share(laneBytes);
        }

        size_t capacity = dmaBufferSize(bufferBytes, reset_us);
        const size_t perBufferCap = totalCapBytes / numRingBuffers;
        if (capacity > perBufferCap) {
            FL_LOG_PARLIO("PARLIO: Ring buffer capped at " << perBufferCap << " bytes/buffer (uncapped: " << capacity << ", total cap: " << totalCapBytes << " bytes)");
            capacity = perBufferCap;
        }
        return capacity + kRingSafetyMargin;
    }

    /// @brief Number of ring buffers a frame of this size actually uses
    /// @return 1 when one buffer holds the whole frame, otherwise numRingBuffers
    ///
    /// A frame that fits in one buffer is always encoded into ring slot 0 and
    /// sent as a single DMA transfer, so the other slots would never be
    /// written (FastLED#5161).
    size_t ringBufferCount(size_t laneBytes, u32 reset_us, size_t numRingBuffers = 3,
                           size_t totalCapBytes = FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES) const FL_NO_EXCEPT {
        return fullFrameFitsOneBuffer(laneBytes, reset_us, numRingBuffers, totalCapBytes)
                   ? 1
                   : numRingBuffers;
    }

    /// @brief True when the whole frame fits one ring buffer and one transfer
    bool fullFrameFitsOneBuffer(size_t laneBytes, u32 reset_us, size_t numRingBuffers,
                                size_t totalCapBytes) const FL_NO_EXCEPT {
        const size_t perBufferCap = totalCapBytes / numRingBuffers;
        const size_t fullFrameDmaSize = dmaBufferSize(laneBytes, reset_us);
        return fullFrameDmaSize <= kMaxTransferBytes &&
               fullFrameDmaSize + kRingSafetyMargin <= perBufferCap;
    }

    /// Largest single transfer. The PARLIO TX bit counter allows 65,535 bytes
    /// (PARLIO_LL_TX_MAX_BYTES_PER_FRAME); 16-bit buses need an even count.
    static constexpr size_t kMaxTransferBytes = 65534;

    /// Slack added to each ring buffer for boundary checks.
    static constexpr size_t kRingSafetyMargin = 128;
};

} // namespace detail
} // namespace fl
