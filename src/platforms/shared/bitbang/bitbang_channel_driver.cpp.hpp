// IWYU pragma: private

/// @file bitbang_channel_driver.cpp.hpp
/// @brief Implementation of BitBangChannelDriver

#include "platforms/shared/bitbang/bitbang_channel_driver.h"
#include "fl/system/delay.h"
#include "platforms/cpu_frequency.h"
#include "fl/log/log.h"
#include "fl/system/pin.h"
#include "fl/stl/algorithm.h"
#include "platforms/avr/is_avr.h"
#include "fl/stl/noexcept.h"

namespace fl {

BitBangChannelDriver::BitBangChannelDriver()
 FL_NO_EXCEPT : mPinModeGen(detail::pinModeNonOutputGeneration()),
                mNumActiveSlots(0),
                mActiveSlotMask(0) {
    for (int i = 0; i < 256; ++i) {
        mSlotForPin[i] = -1;
    }
    for (int i = 0; i < 8; ++i) {
        mPinForSlot[i] = -1;
        mConfiguredOutputPins[i] = 0;
    }
}

BitBangChannelDriver::~BitBangChannelDriver() = default;

bool BitBangChannelDriver::canHandle(const ChannelDataPtr& /*data*/) const FL_NO_EXCEPT {
    return true;
}

void BitBangChannelDriver::enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT {
    if (channelData) {
        mEnqueuedChannels.push_back(fl::move(channelData));
    }
}

IChannelDriver::DriverState BitBangChannelDriver::poll() FL_NO_EXCEPT {
    return DriverState(DriverState::READY);
}

fl::string BitBangChannelDriver::getName() const FL_NO_EXCEPT {
    // Matches the `fl::Bus::BIT_BANG` enumerator spelling.
    return fl::string::from_literal("BIT_BANG");
}

IChannelDriver::Capabilities BitBangChannelDriver::getCapabilities() const FL_NO_EXCEPT {
    return Capabilities(true, true);
}

void BitBangChannelDriver::ensurePinOutput(int pin) FL_NO_EXCEPT {
    if (pin < 0 || pin >= 256) {
        return;
    }
    const u32 bit = u32(1) << (pin & 31);
    if ((mConfiguredOutputPins[pin >> 5] & bit) == 0) {
        (fl::pinMode)(pin, PinMode::Output);
        mConfiguredOutputPins[pin >> 5] |= bit;
    }
}

void BitBangChannelDriver::rebuildPinConfig(
    fl::span<const ChannelDataPtr> channels) FL_NO_EXCEPT {
    const u32 currentPinModeGen = detail::pinModeNonOutputGeneration();
    if (currentPinModeGen != mPinModeGen) {
        for (int i = 0; i < 8; ++i) {
            mConfiguredOutputPins[i] = 0;
        }
        mPinModeGen = currentPinModeGen;
    }

    int newPinForSlot[8];
    for (int i = 0; i < 8; ++i) {
        newPinForSlot[i] = -1;
    }
    int newNumActiveSlots = 0;
    u8 newActiveSlotMask = 0;

    // Discover unique data pins
    for (fl::size i = 0; i < channels.size(); ++i) {
        const auto& ch = channels[i];
        if (!ch) continue;

        int pin = ch->getPin();
        if (pin < 0 || pin > 255) {
            FL_WARN("BitBangChannelDriver: pin " << pin << " out of range, skipping");
            continue;
        }

        bool alreadyMapped = false;
        for (int s = 0; s < newNumActiveSlots; ++s) {
            if (newPinForSlot[s] == pin) {
                alreadyMapped = true;
                break;
            }
        }
        if (alreadyMapped) {
            continue;
        }

        if (newNumActiveSlots >= 8) {
            FL_WARN("BitBangChannelDriver: more than 8 unique data pins, pin " << pin << " will be skipped");
            continue;
        }

        int slot = newNumActiveSlots++;
        newPinForSlot[slot] = pin;
        newActiveSlotMask = static_cast<u8>(newActiveSlotMask | (1u << slot));

        ensurePinOutput(pin);
    }

    // Also set up clock pins for SPI channels (configure output mode once, park LOW)
    for (fl::size i = 0; i < channels.size(); ++i) {
        const auto& ch = channels[i];
        if (!ch || !ch->isSpi()) continue;

        const auto* spiCfg = ch->getChipset().ptr<SpiChipsetConfig>();
        if (spiCfg && spiCfg->clockPin >= 0) {
            ensurePinOutput(spiCfg->clockPin);
            (fl::digitalWrite)(spiCfg->clockPin, PinValue::Low);
        }
    }

    // Only rebuild slot lookup tables and DigitalMultiWrite8 when active data pins change
    bool slotsChanged = (newNumActiveSlots != mNumActiveSlots);
    if (!slotsChanged) {
        for (int i = 0; i < 8; ++i) {
            if (newPinForSlot[i] != mPinForSlot[i]) {
                slotsChanged = true;
                break;
            }
        }
    }
    if (!slotsChanged) {
        return;
    }

    for (int i = 0; i < mNumActiveSlots; ++i) {
        if (mPinForSlot[i] >= 0) {
            mSlotForPin[mPinForSlot[i]] = -1;
        }
    }
    mNumActiveSlots = newNumActiveSlots;
    mActiveSlotMask = newActiveSlotMask;
    Pins8 pins8;
    for (int i = 0; i < 8; ++i) {
        mPinForSlot[i] = newPinForSlot[i];
        pins8.pins[i] = newPinForSlot[i];
        if (newPinForSlot[i] >= 0) {
            mSlotForPin[newPinForSlot[i]] = i;
        }
    }
    mMultiWriter.init(pins8);
}

void BitBangChannelDriver::transmitClocklessBit(u8 onesMask, u32 t1_ns,
                                                  u32 t2_ns, u32 t3_ns,
                                                  u32 hz) FL_NO_EXCEPT {
    // `hz` is passed in rather than looked up here. The one-argument
    // `delayNanoseconds(ns)` re-derives the CPU frequency on every call, and
    // on ESP32 that is an ESP-IDF call -- three of them per bit, in the
    // hottest loop this driver has (FastLED#4203).
    //
    // Phase 1: ALL active lines HIGH
    mMultiWriter.writeByte(mActiveSlotMask);

    // Phase 2: After T1, '0'-bit lanes go LOW (only '1' lanes stay HIGH)
    fl::delayNanoseconds(t1_ns, hz);
    mMultiWriter.writeByte(onesMask);

    // Phase 3: After T2, ALL lines go LOW
    fl::delayNanoseconds(t2_ns, hz);
    mMultiWriter.writeByte(0x00);

    // Phase 4: Low tail
    fl::delayNanoseconds(t3_ns, hz);
}

void BitBangChannelDriver::transmitClockless(
    fl::span<const ChannelDataPtr> channels) FL_NO_EXCEPT {
    if (channels.empty()) return;

    // Group channels by timing config.
    // For simplicity, process one timing group at a time by iterating and
    // collecting channels that share the same timing.
    fl::vector<bool> processed(channels.size(), false);

    // Once for the whole transmission -- outside the timing-group loop as
    // well as the per-bit one. A strip with two timing configurations is
    // still one transmission, and querying per group would put an ESP-IDF
    // call back on a path that is meant not to have one. See
    // `transmitClocklessBit`.
    const u32 hz = fl::cpuFrequencyHz();

    for (fl::size i = 0; i < channels.size(); ++i) {
        if (processed[i] || !channels[i] || !channels[i]->isClockless()) continue;

        const ChipsetTimingConfig& timing = channels[i]->getTiming();
        u32 t1 = timing.t1_ns;
        u32 t2 = timing.t2_ns;
        u32 t3 = timing.t3_ns;

        // Collect all channels in this timing group
        fl::vector<fl::size> groupIndices;
        groupIndices.push_back(i);
        processed[i] = true;

        for (fl::size j = i + 1; j < channels.size(); ++j) {
            if (processed[j] || !channels[j] || !channels[j]->isClockless())
                continue;
            const ChipsetTimingConfig& otherTiming = channels[j]->getTiming();
            if (otherTiming == timing) {
                groupIndices.push_back(j);
                processed[j] = true;
            }
        }

        // Find max data size in group
        size_t maxBytes = 0;
        for (fl::size gi = 0; gi < groupIndices.size(); ++gi) {
            size_t sz = channels[groupIndices[gi]]->getSize();
            if (sz > maxBytes) maxBytes = sz;
        }

        // Disable interrupts for timing-critical section
#if defined(FL_IS_AVR)
        cli();
#endif

        // Transmit all bytes, all bits
        for (size_t byteIdx = 0; byteIdx < maxBytes; ++byteIdx) {
            // Gather current byte from each lane
            u8 laneBytes[8] = {0};
            for (fl::size gi = 0; gi < groupIndices.size(); ++gi) {
                const auto& ch = channels[groupIndices[gi]];
                int pin = ch->getPin();
                if (pin < 0 || pin > 255) continue;
                int slot = mSlotForPin[pin];
                if (slot < 0) continue;

                const auto& data = ch->getData();
                if (byteIdx < data.size()) {
                    laneBytes[slot] = data[byteIdx];
                }
            }

            // Send 8 bits MSB-first
            for (int bit = 7; bit >= 0; --bit) {
                // Build bitmask: bit i = 1 if lane i's current bit is 1
                u8 onesMask = 0;
                for (int slot = 0; slot < 8; ++slot) {
                    if ((laneBytes[slot] >> bit) & 1) {
                        onesMask |= (1 << slot);
                    }
                }
                transmitClocklessBit(onesMask, t1, t2, t3, hz);
            }
        }

        // Re-enable interrupts
#if defined(FL_IS_AVR)
        sei();
#endif

        // Reset pulse: all LOW for reset_us microseconds
        mMultiWriter.writeByte(0x00);
        if (timing.reset_us > 0) {
            fl::delayMicroseconds(timing.reset_us);
        }
    }
}

void BitBangChannelDriver::transmitSpi(
    fl::span<const ChannelDataPtr> channels) FL_NO_EXCEPT {
    if (channels.empty()) return;

    // Once for the whole transmission; see transmitClockless.
    const u32 hz = fl::cpuFrequencyHz();

    // Group channels by clock pin
    fl::vector<bool> processed(channels.size(), false);

    for (fl::size i = 0; i < channels.size(); ++i) {
        if (processed[i] || !channels[i] || !channels[i]->isSpi()) continue;

        const auto* spiCfg =
            channels[i]->getChipset().ptr<SpiChipsetConfig>();
        if (!spiCfg) continue;

        int clockPin = spiCfg->clockPin;
        // A shared clock must suit every device on it, so the group runs at
        // the slowest rate any of its channels requested (0 = unspecified).
        u32 clockHz = spiCfg->timing.clock_hz;

        // Collect all channels sharing this clock pin
        fl::vector<fl::size> groupIndices;
        groupIndices.push_back(i);
        processed[i] = true;

        for (fl::size j = i + 1; j < channels.size(); ++j) {
            if (processed[j] || !channels[j] || !channels[j]->isSpi()) continue;
            const auto* otherSpi =
                channels[j]->getChipset().ptr<SpiChipsetConfig>();
            if (otherSpi && otherSpi->clockPin == clockPin) {
                groupIndices.push_back(j);
                processed[j] = true;
                const u32 otherHz = otherSpi->timing.clock_hz;
                if (otherHz > 0 && (clockHz == 0 || otherHz < clockHz)) {
                    clockHz = otherHz;
                }
            }
        }
        const u32 halfPeriodNs = (clockHz > 0) ? (500000000u / clockHz) : 500u;

        if (clockPin < 0) continue;  // Nothing to clock; setup skipped this pin too.

        // Resolve each lane once; nothing here changes during the transfer.
        struct SpiLane {
            const u8* bytes;
            size_t size;
            u8 slotMask;
        };
        fl::vector<SpiLane> lanes;
        lanes.reserve(groupIndices.size());
        size_t maxBytes = 0;
        for (fl::size gi = 0; gi < groupIndices.size(); ++gi) {
            const auto& ch = channels[groupIndices[gi]];
            size_t sz = ch->getSize();
            if (sz > maxBytes) maxBytes = sz;

            const auto* chSpi = ch->getChipset().ptr<SpiChipsetConfig>();
            if (!chSpi) continue;
            int pin = chSpi->dataPin;
            if (pin < 0 || pin > 255) continue;
            int slot = mSlotForPin[pin];
            if (slot < 0) continue;
            lanes.push_back({ch->getData().data(), sz, static_cast<u8>(1u << slot)});
        }

        // Bit-bang SPI: MSB-first, data before rising edge (mode 0)
        for (size_t byteIdx = 0; byteIdx < maxBytes; ++byteIdx) {
            // Data masks for all lanes, built once per byte and indexed by bit.
            u8 masks[8] = {0, 0, 0, 0, 0, 0, 0, 0};
            for (fl::size li = 0; li < lanes.size(); ++li) {
                const SpiLane& lane = lanes[li];
                if (byteIdx >= lane.size) continue;  // Short lanes pad with zeros.
                const u8 byte = lane.bytes[byteIdx];
                for (int bit = 0; bit < 8; ++bit) {
                    if ((byte >> bit) & 1) {
                        masks[bit] = static_cast<u8>(masks[bit] | lane.slotMask);
                    }
                }
            }

            for (int bit = 7; bit >= 0; --bit) {
                const u8 dataMask = masks[bit];

                // Set data pins, then hold them for half a period before the
                // rising edge (SPI mode 0 setup time)
                mMultiWriter.writeByte(dataMask);
                fl::delayNanoseconds(halfPeriodNs, hz);

                // Clock rising edge; data stays put while the clock is high
                (fl::digitalWrite)(clockPin, PinValue::High);
                fl::delayNanoseconds(halfPeriodNs, hz);

                // Clock falling edge
                (fl::digitalWrite)(clockPin, PinValue::Low);
            }
        }
    }
}

void BitBangChannelDriver::show() FL_NO_EXCEPT {
    if (mEnqueuedChannels.empty()) return;

    // Move enqueued to transmitting
    mTransmittingChannels = fl::move(mEnqueuedChannels);
    mEnqueuedChannels.clear();

    // Mark all as in-use
    for (fl::size i = 0; i < mTransmittingChannels.size(); ++i) {
        if (mTransmittingChannels[i]) {
            mTransmittingChannels[i]->setInUse(true);
        }
    }

    // Rebuild pin config from current channels
    rebuildPinConfig(mTransmittingChannels);

    // Separate clockless vs SPI
    fl::vector<ChannelDataPtr> clockless;
    fl::vector<ChannelDataPtr> spi;
    for (fl::size i = 0; i < mTransmittingChannels.size(); ++i) {
        const auto& ch = mTransmittingChannels[i];
        if (!ch) continue;
        int pin = ch->getPin();
        if (pin < 0 || pin > 255 || mSlotForPin[pin] < 0) {
            continue;  // skipped (>8 pins)
        }
        if (ch->isClockless()) {
            clockless.push_back(ch);
        } else if (ch->isSpi()) {
            spi.push_back(ch);
        }
    }

    // Clockless first (timing-critical), then SPI
    if (!clockless.empty()) {
        transmitClockless(clockless);
    }
    if (!spi.empty()) {
        transmitSpi(spi);
    }

    // Done â€” clear in-use flags
    for (fl::size i = 0; i < mTransmittingChannels.size(); ++i) {
        if (mTransmittingChannels[i]) {
            mTransmittingChannels[i]->setInUse(false);
        }
    }
    mTransmittingChannels.clear();
}

}  // namespace fl
