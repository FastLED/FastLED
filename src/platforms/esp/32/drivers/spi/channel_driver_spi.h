/// @file channel_driver_spi.h
/// @brief Clockless-over-SPI implementation of ChannelEngine for ESP32
///
/// WARNING: ARCHITECTURE NOTE: This is NOT a general SPI LED driver (e.g., APA102, SK9822)!
///
/// This driver implements CLOCKLESS protocols (WS2812, SK6812, etc.) using SPI hardware
/// as a bit-banging driver. The SPI clock pin is specified for internal timing generation
/// but is NEVER physically connected to the LED strip - only the MOSI/data pin is used.
///
/// How it works:
/// 1. The SPI peripheral generates a clock signal internally
/// 2. This clock controls the precise timing of MOSI bit transitions
/// 3. Each LED bit (0 or 1) expands to 8 SPI bits using wave8 encoding:
///    - LED bit '0' -> wave8 pattern with ~2 HIGH pulses (short high, long low)
///    - LED bit '1' -> wave8 pattern with ~5 HIGH pulses (long high, short low)
/// 4. The LEDs decode these patterns based on pulse width (T0H/T0L vs T1H/T1L)
/// 5. The clock signal itself is ignored by the LEDs (never leaves the ESP32)
///
/// Why use SPI for clockless protocols?
/// - Precise timing: SPI hardware generates exact bit patterns without CPU intervention
/// - DMA support: Large LED buffers transmit without blocking the CPU
///
/// Uses wave8 encoding (8-bit expansion):
/// - Each LED bit expands to 8 SPI bits (1 byte per LED bit)
/// - Each LED byte (8 bits) expands to 8 SPI bytes (64 bits)
/// - SPI clock: ~6.4 MHz for WS2812 (8 pulses per 1250ns bit period)
/// - Wave8 LUT built from chipset T1/T2/T3 timing for any LED protocol

#pragma once

// IWYU pragma: private

#include "fl/stl/compiler_control.h"
#include "platforms/is_platform.h"

// Allow compilation on both ESP32 hardware and stub platforms (for testing)
#if defined(FL_IS_ESP32) || defined(FASTLED_STUB_IMPL)

#ifdef FL_IS_ESP32
#include "platforms/esp/32/feature_flags/enabled.h"
#endif

// On ESP32: Check FASTLED_ESP32_HAS_CLOCKLESS_SPI
// On stub platforms: Always allow compilation (host tests use the mock peripheral)
#if !defined(FL_IS_ESP32) || FASTLED_ESP32_HAS_CLOCKLESS_SPI

#include "fl/channels/driver.h"
#include "fl/channels/data.h"
#include "fl/channels/wave8.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/system/engine_events.h"
#include "fl/stl/array.h"
#include "fl/stl/span.h"
#include "fl/stl/vector.h"
#include "fl/stl/flat_map.h"
#include "fl/stl/chrono.h"
#include "fl/stl/noexcept.h"
#include "platforms/esp/32/drivers/spi/ispi_peripheral.h"

namespace fl {

/// @brief What ChannelEngineSpi does with a strip that needs more than one DMA
/// transfer. The data line pauses between two transfers (#2304, README.md).
enum class LongSpiStrips : u8 {
    SEND,       ///< Send it over SPI
    PREFER_RMT, ///< Hand it to RMT if that is enabled, else send it over SPI
    RMT_ONLY,   ///< Hand it to RMT if that is enabled, else do not show it
};

/// @brief Multi-lane SPI pin configuration
///
/// Configures which GPIO pins to use for dual/quad SPI transmission.
/// The number of lanes is determined by which pins are set (>= 0):
/// - 1 lane: Only data0_pin set
/// - 2 lanes (dual): data0_pin and data1_pin set
/// - 4 lanes (quad): data0_pin, data1_pin, data2_pin, and data3_pin set
///
/// Platform support:
/// - ESP32 classic, S2, S3: Supports 1, 2, or 4 lanes
/// - ESP32-C6, C3, H2: Supports 1 or 2 lanes only (no quad)
struct MultiLanePinConfig {
    int data0_pin;  ///< Data0/MOSI pin (always required)
    int data1_pin;  ///< Data1/MISO pin for dual/quad mode (-1 if unused)
    int data2_pin;  ///< Data2/WP pin for quad mode (-1 if unused, ESP32/S2/S3 only)
    int data3_pin;  ///< Data3/HD pin for quad mode (-1 if unused, ESP32/S2/S3 only)

    /// @brief Default constructor (single-lane mode)
    constexpr MultiLanePinConfig() FL_NO_EXCEPT
        : data0_pin(-1)
        , data1_pin(-1)
        , data2_pin(-1)
        , data3_pin(-1)
    {}

    /// @brief Single-lane constructor
    constexpr explicit MultiLanePinConfig(int data0) FL_NO_EXCEPT
        : data0_pin(data0)
        , data1_pin(-1)
        , data2_pin(-1)
        , data3_pin(-1)
    {}

    /// @brief Dual-lane constructor
    constexpr MultiLanePinConfig(int data0, int data1) FL_NO_EXCEPT
        : data0_pin(data0)
        , data1_pin(data1)
        , data2_pin(-1)
        , data3_pin(-1)
    {}

    /// @brief Quad-lane constructor (ESP32/S2/S3 only)
    constexpr MultiLanePinConfig(int data0, int data1,
                                  int data2, int data3) FL_NO_EXCEPT
        : data0_pin(data0)
        , data1_pin(data1)
        , data2_pin(data2)
        , data3_pin(data3)
    {}

    /// @brief Get number of active lanes
    u8 getLaneCount() const FL_NO_EXCEPT {
        u8 count = (data0_pin >= 0) ? 1 : 0;
        if (data1_pin >= 0) count++;
        if (data2_pin >= 0) count++;
        if (data3_pin >= 0) count++;
        return count;
    }
};

/// @brief SPI timing configuration for clockless LED encoding
///
/// Describes the bit patterns and clock frequency for encoding LED data
/// via SPI hardware. Built from chipset timing (T1/T2/T3) using
/// calculateSpiTiming().
struct SpiTimingConfig {
    enum Protocol { WS2812, SK6812, CUSTOM };

    Protocol protocol;             ///< Protocol type
    u32 clock_hz;                  ///< SPI clock frequency in Hz
    u8 bits_per_led_bit;           ///< Number of SPI bits per LED bit
    u32 reset_time_us;             ///< Reset time in microseconds
    u32 bit0_pattern;              ///< SPI bit pattern for LED bit '0'
    u8 bit0_count;                 ///< Number of valid bits in bit0_pattern
    u32 bit1_pattern;              ///< SPI bit pattern for LED bit '1'
    u8 bit1_count;                 ///< Number of valid bits in bit1_pattern
    u32 achieved_t0h_ns;           ///< Actual T0H timing achieved
    u32 achieved_t0l_ns;           ///< Actual T0L timing achieved
    u32 achieved_t1h_ns;           ///< Actual T1H timing achieved
    u32 achieved_t1l_ns;           ///< Actual T1L timing achieved

    /// @brief Create default WS2812 timing config
    static SpiTimingConfig ws2812(u32 reset_us = 280) FL_NO_EXCEPT {
        SpiTimingConfig cfg = {};
        cfg.protocol = WS2812;
        cfg.clock_hz = 6400000;
        cfg.bits_per_led_bit = 8;
        cfg.reset_time_us = reset_us;
        cfg.bit0_pattern = 0xC0;  // 0b11000000
        cfg.bit0_count = 8;
        cfg.bit1_pattern = 0xFC;  // 0b11111100
        cfg.bit1_count = 8;
        cfg.achieved_t0h_ns = 312;
        cfg.achieved_t0l_ns = 938;
        cfg.achieved_t1h_ns = 938;
        cfg.achieved_t1l_ns = 312;
        return cfg;
    }
};

/// @brief Clockless-over-SPI IChannelDriver implementation
///
/// WARNING: This is a CLOCKLESS LED driver using SPI hardware, NOT a true SPI chipset driver!
///
/// Consolidates clockless LED strip functionality using SPI peripheral as bit-banger:
/// - Implements clockless protocols (WS2812, SK6812, etc.) via SPI bit patterns
/// - Direct ESP-IDF SPI master driver integration
/// - Wave8 encoding (SPI clock from chipset timing, 8:1 bit expansion)
/// - Multi-lane SPI support (dual/quad modes for parallel strip transmission)
/// - Channel persistence between frames (avoid recreation overhead)
/// - On-demand SPI bus allocation with reference counting
/// - DMA support with PSRAM->DRAM buffer copying
///
/// How clockless-over-SPI works:
/// - SPI clock generates precise timing internally (e.g., 2.5MHz = 400ns/bit)
/// - Clock pin is specified but NEVER physically connected to LEDs
/// - Only MOSI/data pin carries signals to the LED strip
/// - Each LED bit expands to multiple SPI bits with specific patterns
/// - LEDs decode based on pulse widths, ignoring the clock signal
///
/// Managed by ChannelManager which handles frame lifecycle events.
class ChannelEngineSpi : public IChannelDriver {
public:
    /// @brief Construct with the platform's default SPI peripheral
    /// (SpiPeripheralESP on ESP32, SpiPeripheralMock on stub builds)
    ChannelEngineSpi() FL_NO_EXCEPT;

    /// @brief Construct with an explicit peripheral (mock injection for tests)
    explicit ChannelEngineSpi(detail::ISpiPeripheral& peripheral) FL_NO_EXCEPT;

    /// @brief Construct with an explicit peripheral and long-strip rule (tests)
    ChannelEngineSpi(detail::ISpiPeripheral& peripheral, LongSpiStrips longStrips) FL_NO_EXCEPT;

    ~ChannelEngineSpi() override;

    /// @brief Configure multi-lane SPI pins for a specific data pin
    /// @param pinConfig Multi-lane pin configuration
    ///
    /// Example usage:
    /// @code
    /// // Dual-lane SPI (2x throughput)
    /// driver.configureMultiLanePins(MultiLanePinConfig(23, 19));
    ///
    /// // Quad-lane SPI (4x throughput, ESP32/S2/S3 only)
    /// driver.configureMultiLanePins(MultiLanePinConfig(23, 19, 18, 5));
    /// @endcode
    void configureMultiLanePins(const MultiLanePinConfig& pinConfig) FL_NO_EXCEPT;

    // IChannelDriver interface implementation
    void enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT override;
    void show() FL_NO_EXCEPT override;
    DriverState poll() FL_NO_EXCEPT override;

    /// @brief Get the driver name for affinity binding
    /// @return "SPI"
    fl::string getName() const FL_NO_EXCEPT override { return fl::string::from_literal("SPI"); }

    /// @brief Get driver capabilities (CLOCKLESS protocols only)
    /// @return Capabilities with supportsClockless=true, supportsSpi=false
    /// @note This is a clockless-over-SPI driver, not a true SPI LED driver
    Capabilities getCapabilities() const FL_NO_EXCEPT override {
        return Capabilities(true, false);  // Clockless only
    }

    /// @brief Check if this driver can handle the given channel data
    /// @param data Channel data to check
    /// @return true for CLOCKLESS chipsets (WS2812, SK6812, etc.), false for true SPI chipsets
    ///
    /// This driver is a CLOCKLESS-over-SPI driver:
    ///   - Returns true for clockless protocols (WS2812, SK6812, etc.)
    ///   - Returns false for true SPI protocols (APA102, SK9822, etc.)
    bool canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT override;

private:
    /// @brief Begin LED data transmission with internal batching (internal helper)
    /// @param channelData Span of channel data to transmit
    ///
    /// Groups channels by timing compatibility and batches them when N > K,
    /// where N = number of channels with compatible timings and K = available lanes.
    void beginBatchedTransmission(fl::span<const ChannelDataPtr> channelData) FL_NO_EXCEPT;

    /// @brief Begin LED data transmission for all channels (internal helper)
    /// @param channelData Span of channel data to transmit
    void beginTransmission(fl::span<const ChannelDataPtr> channelData) FL_NO_EXCEPT;

    /// @brief Determine maximum parallel transmission capacity
    /// @param channels Channels in a timing group (unused, for future extension)
    /// @return Number of SPI hosts available (2 for ESP32/S2/S3/P4, 1 for ESP32-C3)
    u8 determineLaneCapacity(fl::span<const ChannelDataPtr> channels) FL_NO_EXCEPT;
    /// @brief SPI channel state (per-pin tracking)
    struct SpiChannelState {
        int spi_host;                      ///< Acquired SPI host (kSpiHost), or kNoSpiHost
        bool hasDevice;                    ///< Device attached via ISpiPeripheral::addDevice()
        int pin;                           ///< Output GPIO pin (data0/MOSI)
        ChipsetTimingConfig timing;        ///< Clockless timing configuration
        volatile bool transmissionComplete; ///< Set when all encoding/transmission complete
        bool inUse;                        ///< Channel active flag
        bool useDMA;                       ///< DMA enabled for this channel

        // Multi-lane SPI support (dual/quad modes)
        u8 numLanes;                       ///< Number of active data lanes
        int data1_pin;                     ///< Data1/MISO pin for dual/quad mode (-1, unused)
        int data2_pin;                     ///< Data2/WP pin for quad mode (-1, unused)
        int data3_pin;                     ///< Data3/HD pin for quad mode (-1, unused)

        // Cache coherence control (ESP32-S3/C6 workaround)
        bool cacheSyncDisabled;            ///< Set when esp_cache_msync() returns ESP_ERR_INVALID_ARG

        // Staging buffers (4KB each for DMA efficiency)
        // Double-buffered: encode into one while DMA transmits the other.
        u8* stagingA;                      ///< Staging buffer A (DMA-capable memory)
        u8* stagingB;                      ///< Staging buffer B (DMA-capable memory, for double-buffering)
        u8* currentStaging;                ///< Points to active encoding buffer
        size_t stagingOffset;              ///< Current write position in staging buffer
        size_t stagingCapacity;            ///< Size of each staging buffer (4096 bytes)

        // LED source data
        u8* ledSourceBuffer;               ///< Internal SRAM copy of LED data (DMA-capable)
        size_t ledSourceBufferSize;        ///< Size of ledSourceBuffer allocation
        const u8* ledSource;          ///< Current position in source LED data
        size_t ledBytesRemaining;          ///< LED bytes left to encode
        ChannelDataPtr sourceData;         ///< Reference to source ChannelData for cleanup

        // Transactions (double-buffered). Each one's user field points at
        // itself, so a completion identifies which buffer finished.
        detail::SpiTransaction transA;     ///< Transaction for buffer A
        detail::SpiTransaction transB;     ///< Transaction for buffer B
        volatile bool transAInFlight;      ///< Transaction A in progress flag
        volatile bool transBInFlight;      ///< Transaction B in progress flag

        // Wave8 encoding LUT (built once from chipset timing)
        Wave8BitExpansionLut wave8Lut;     ///< Wave8 expansion lookup table (64 bytes)
        bool wave8LutInitialized;          ///< LUT has been built from timing

        // ISR coordination flags
        volatile bool hasNewData;          ///< Set by post-transaction callback to trigger encoding
        volatile bool isShuttingDown;      ///< Set during teardown to prevent ISR access

        // Debug capture (diagnostics)
        bool debugTxCaptured;              ///< First TX buffer bytes captured for diagnostics
        u8 debugTxBuffer[8];               ///< Captured first 8 bytes of TX buffer
        u32 pinRouting;                    ///< Pin routing captured at init (FastLED#4907)
    };

    /// @brief DMA pipeline state for poll()-driven async transmission
    ///
    /// Phase 3: No FreeRTOS worker task. show() starts the first DMA transaction
    /// and returns immediately. poll() advances the pipeline by checking DMA
    /// completion and encoding/queueing the next chunk.
    struct DmaPipelineState {
        enum Phase {
            IDLE,           ///< No transmission in progress
            STREAMING,      ///< DMA in flight, encoding pipeline active
            RESET_DELAY,    ///< Waiting for inter-batch reset delay
            COMPLETING,     ///< Final DMA in flight, no more encoding needed
        };

        Phase mPhase;
        SpiChannelState* mActiveChannel;
        int mEncodeIdx;
        bool mDmaInFlight;

        size_t mCurrentBatchIdx;
        size_t mCurrentChannelInBatch;
        size_t mCurrentTimingGroup;

        struct TimingGroupInfo {
            ChipsetTimingConfig timing;
            fl::vector<ChannelDataPtr> channels;
            u8 laneCapacity;
        };
        fl::vector<TimingGroupInfo> mTimingGroups;

        u32 mResetDelayStartUs;
        u32 mResetDelayDurationUs;

        DmaPipelineState() FL_NO_EXCEPT
            : mPhase(IDLE)
            , mActiveChannel(nullptr)
            , mEncodeIdx(0)
            , mDmaInFlight(false)
            , mCurrentBatchIdx(0)
            , mCurrentChannelInBatch(0)
            , mCurrentTimingGroup(0)
            , mResetDelayStartUs(0)
            , mResetDelayDurationUs(0)
        {}
    };

    /// @brief Advance the DMA pipeline state machine (called from poll())
    DriverState advancePipeline() FL_NO_EXCEPT;

    /// @brief Start transmitting the next channel in the pipeline
    bool startNextChannel() FL_NO_EXCEPT;

    /// @brief Start the first DMA transaction for the active channel
    void startFirstDma() FL_NO_EXCEPT;

    /// @brief Poll channel states for cleanup
    DriverState pollChannels() FL_NO_EXCEPT;

    /// @brief Pending channel data waiting for hardware availability
    struct PendingChannel {
        ChannelDataPtr data;
        int pin;
        ChipsetTimingConfig timing;
        int retry_count = 0;  ///< Number of failed acquisition attempts
    };

    /// @brief SPI host allocation tracking (global across all channels)
    struct SpiHostTracking {
        int refCount;  ///< Reference counting (multiple channels can share a bus)
        bool initialized; ///< Bus has been initialized
        u8 activeLanes; ///< Number of lanes in use (0=unused, 1=single, 2=dual, 4=quad)
    };

    /// @brief Hash function for ChipsetTimingConfig (timing group key)
    struct TimingHash {
        size_t operator()(const ChipsetTimingConfig& t) const FL_NO_EXCEPT {
            size_t hash = 2166136261u;
            hash = (hash ^ t.t1_ns) * 16777619u;
            hash = (hash ^ t.t2_ns) * 16777619u;
            hash = (hash ^ t.t3_ns) * 16777619u;
            hash = (hash ^ t.reset_us) * 16777619u;
            return hash;
        }
    };

    /// @brief Equality function for ChipsetTimingConfig (hash map key)
    struct TimingEqual {
        bool operator()(const ChipsetTimingConfig& a, const ChipsetTimingConfig& b) const FL_NO_EXCEPT {
            return a == b;
        }
    };

    /// @brief Less-than comparator for ChipsetTimingConfig (flat_map key)
    struct TimingLess {
        bool operator()(const ChipsetTimingConfig& a, const ChipsetTimingConfig& b) const FL_NO_EXCEPT {
            if (a.t1_ns != b.t1_ns) return a.t1_ns < b.t1_ns;
            if (a.t2_ns != b.t2_ns) return a.t2_ns < b.t2_ns;
            if (a.t3_ns != b.t3_ns) return a.t3_ns < b.t3_ns;
            return a.reset_us < b.reset_us;
        }
    };

    /// @brief Acquire a channel for given pin and timing
    /// @param dataSize Size of LED data in bytes
    /// @return Pointer to channel state, or nullptr if no hardware available
    SpiChannelState* acquireChannel(int pin, const ChipsetTimingConfig& timing, size_t dataSize) FL_NO_EXCEPT;

    /// @brief Release a channel (marks as available for reuse)
    void releaseChannel(SpiChannelState* channel) FL_NO_EXCEPT;

    /// @brief Create new SPI channel with given configuration
    /// @param state Channel state to initialize
    /// @param pin GPIO pin
    /// @param timing Clockless timing configuration (T1/T2/T3)
    /// @param dataSize Size of LED data in bytes
    /// @return true if channel created successfully
    bool createChannel(SpiChannelState* state, int pin, const ChipsetTimingConfig& timing, size_t dataSize) FL_NO_EXCEPT;

    /// @brief Lightweight SPI bus + device re-initialization for reused channels.
    /// Only sets up SPI bus and device; staging buffers and timer ISR are kept.
    bool reinitSpiHardware(SpiChannelState* state, int pin, size_t dataSize) FL_NO_EXCEPT;

    /// @brief Encode one chunk of LED data into a staging buffer
    /// @param channel Channel state with LED data to encode
    /// @param output Output buffer to write encoded SPI bytes into
    /// @param output_capacity Size of the output buffer in bytes
    /// @return Number of SPI bytes written to the output buffer
    ///
    /// Used by transmitStreaming() for double-buffered DMA pipeline.
    /// Advances channel->ledSource and decrements channel->ledBytesRemaining.
    /// Appends reset zeros after the last chunk.
    size_t encodeChunk(SpiChannelState* channel, u8* output, size_t output_capacity) FL_NO_EXCEPT;

    /// @brief Double-buffered streaming transmission
    /// @param channel Channel state with LED data to transmit
    ///
    /// Overlaps DMA transfer with CPU encoding using ping-pong buffers:
    ///   1. Encode chunk into buffer A
    ///   2. Queue buffer A for DMA, encode chunk into buffer B
    ///   3. Wait for A to complete, queue B, encode into A
    ///   ... until all LED data is transmitted.
    void transmitStreaming(SpiChannelState* channel) FL_NO_EXCEPT;

    /// @brief Blocking polled transmission of pre-encoded staging buffer
    /// @param channel Channel state with encoded data in staging buffer
    void transmitBlockingPolled(SpiChannelState* channel) FL_NO_EXCEPT;

    /// @brief Encode LED data into SPI buffer using dynamic timing config
    /// @param ledData Input LED data bytes
    /// @param spiBuffer Output SPI buffer (resized internally)
    /// @param timing SPI timing configuration
    /// @return true if encoding succeeded
    bool encodeLedData(const fl::span<const u8>& ledData,
                       fl::vector<u8>& spiBuffer,
                       const SpiTimingConfig& timing) FL_NO_EXCEPT;

    /// @brief Encode a single LED byte into SPI bit patterns
    /// @param data LED byte to encode
    /// @param buf Output buffer
    /// @param timing SPI timing configuration
    /// @param output_bit_offset Bit offset into output buffer
    /// @return Number of bits written
    u32 encodeLedByte(u8 data, u8* buf,
                      const SpiTimingConfig& timing,
                      u32 output_bit_offset) FL_NO_EXCEPT;

    /// @brief Calculate SPI timing from chipset timing configuration
    /// @param chipsetTiming Chipset timing (T1/T2/T3)
    /// @return SPI timing configuration
    static SpiTimingConfig calculateSpiTiming(const ChipsetTimingConfig& chipsetTiming) FL_NO_EXCEPT;

    /// @brief Get SPI timing from channel data
    /// @param data Channel data
    /// @return SPI timing configuration
    static SpiTimingConfig getSpiTimingFromChannel(const ChannelDataPtr& data) FL_NO_EXCEPT;

    /// @brief The only SPI host this driver uses (SPI2_HOST); the peripheral
    /// owns the actual host selection
    static constexpr int kSpiHost = 1;

    /// @brief "No host held" marker for SpiChannelState::spi_host
    static constexpr int kNoSpiHost = -1;

    /// @brief Acquire SPI host for new channel
    /// @return kSpiHost, or kNoSpiHost when it is in use
    int acquireSpiHost() FL_NO_EXCEPT;

    /// @brief Release SPI host when channel is destroyed (frees the bus on last release)
    void releaseSpiHost(int host) FL_NO_EXCEPT;

    /// @brief Process pending channels that couldn't be started earlier
    void processPendingChannels() FL_NO_EXCEPT;

    /// @brief Apply mLongStrips to a strip that needs several DMA transfers
    /// @return true if SPI must not send the strip
    bool rerouteLongStrip(const ChannelDataPtr& channelData) FL_NO_EXCEPT;

    /// @brief SPI peripheral (real hardware or mock)
    detail::ISpiPeripheral& mPeripheral;

    /// @brief All SPI channels (active and idle)
    fl::vector_inlined<SpiChannelState, 16> mChannels;

    /// @brief Pending channels waiting for available hardware
    fl::vector_inlined<PendingChannel, 16> mPendingChannels;

    /// @brief SPI host usage tracking (static for global coordination)
    static SpiHostTracking sSpiHostUsage;

    /// @brief Track allocation failures to avoid hammering the driver
    bool mAllocationFailed;

    /// @brief What to do with a strip that needs more than one DMA transfer
    const LongSpiStrips mLongStrips;

    /// @brief Track last frame number to allow retry once per frame
    u32 mLastRetryFrame;

    /// @brief Multi-lane pin configurations (keyed by data0_pin)
    fl::flat_map<int, MultiLanePinConfig> mMultiLaneConfigs;  // fl-lint: int-template-ok ESP-IDF GPIO pin numbers are int (ESP32-only)

    // IChannelDriver state management
    /// @brief Channels enqueued via enqueue(), waiting for show()
    fl::vector_inlined<ChannelDataPtr, 16> mEnqueuedChannels;

    /// @brief Channels currently transmitting (tracked by poll() for cleanup)
    fl::vector_inlined<ChannelDataPtr, 16> mTransmittingChannels;

    /// @brief DMA pipeline state (Phase 3: poll()-driven async show())
    DmaPipelineState mPipeline;
};

} // namespace fl

#endif // FASTLED_ESP32_HAS_CLOCKLESS_SPI or FASTLED_STUB_IMPL

#endif // FL_IS_ESP32 or FASTLED_STUB_IMPL
