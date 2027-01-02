// IWYU pragma: private

#ifndef __FASTSPI_ARM_NRF52_H
#define __FASTSPI_ARM_NRF52_H

#include "fl/stl/compiler_control.h"
#include "fl/stl/static_assert.h"
#include "fl/system/fastpin_base.h"
#include "fastspi_types.h"
#include "fl/gfx/eorder.h"
#include "fl/system/delay.h"
// IWYU pragma: begin_keep
#include <nrf_spim.h>
#include "fl/stl/noexcept.h"
// IWYU pragma: end_keep

namespace fl {


#ifndef FASTLED_FORCE_SOFTWARE_SPI

    #ifndef FASTLED_ALL_PINS_HARDWARE_SPI
        #define FASTLED_ALL_PINS_HARDWARE_SPI
    #endif


    // NRF52810 has SPIM0: Frequencies from 125kbps to 8Mbps
    // NRF52832 adds SPIM1, SPIM2 (same frequencies)
    // NRF52840 adds SPIM3 (same frequencies), adds SPIM3 that can be @ up to 32Mbps frequency(!)
    #if !defined(FASTLED_NRF52_SPIM)
        #define FASTLED_NRF52_SPIM   NRF_SPIM0
    #endif

    /* This class is slightly simpler than fastpin, as it can rely on fastpin
     * to handle the mapping to the underlying PN.XX board-level pins...
     */

    /// SPI_CLOCK_DIVIDER is number of CPU clock cycles per SPI transmission bit?
    template <u8 _DATA_PIN, u8 _CLOCK_PIN, u32 _SPI_CLOCK_DIVIDER>
    class NRF52HardwareSPIOutput {
    private:
        // static variables -- always using same SPIM instance
        static bool s_InUse;
        static bool s_NeedToWait; // a data transfer was started, and completion event was not cleared.

        /*
        // TODO -- Workaround nRF52840 errata #198, which relates to
        //         contention between SPIM3 and CPU over AHB.
        //         The workaround is to ensure the SPIM TX buffer
        //         is on a different / dedicated RAM block.
        //         This also avoids AHB contention generally, so
        //         should be applied to all supported boards.
        //         
        //         But... how to allocate m_Buffer[] to be at a
        //         specific memory range?  Also, might need to
        //         avoid use of single-transaction writeBytes()
        //         as cannot control where that memory lies....
        */
        static u8  s_BufferIndex;
        static u8  s_Buffer[2][2]; // 2x two-byte buffers, allows one buffer currently being sent, and a second one being prepped to send.

        static constexpr u32 spiClockHz() FL_NO_EXCEPT {
            constexpr u32 divider = (_SPI_CLOCK_DIVIDER == 0) ? 1 : _SPI_CLOCK_DIVIDER;
            return F_CPU / divider;
        }

        static constexpr nrf_spim_frequency_t spimFrequency() FL_NO_EXCEPT {
            constexpr u32 hz = spiClockHz();

            // nRF52 SPIM supports discrete frequencies. Select the fastest
            // standard rate that does not exceed the requested FastLED rate.
            return (hz >= 8000000UL)  ? NRF_SPIM_FREQ_8M :
                   (hz >= 4000000UL)  ? NRF_SPIM_FREQ_4M :
                   (hz >= 2000000UL)  ? NRF_SPIM_FREQ_2M :
                   (hz >= 1000000UL)  ? NRF_SPIM_FREQ_1M :
                   (hz >= 500000UL)   ? NRF_SPIM_FREQ_500K :
                   (hz >= 250000UL)   ? NRF_SPIM_FREQ_250K :
                                        NRF_SPIM_FREQ_125K;
        }

        // This allows saving the configuration of the SPIM instance
        // upon select(), and restoring the configuration upon release().
        struct spim_config {
            u32 enable;
            u32 inten;
            u32 shorts;
            u32 sck_pin;
            u32 mosi_pin;
            u32 miso_pin;
            u32 frequency;
            // data pointers, RX/TX counts not saved as would only hide bugs
            u32 config; // mode & bit order
            u32 orc;

#if false // additional configuration to save/restore for SPIM3
            u32 csn_pin;
            u32 csn_polarity; // CSNPOL
            u32 csn_duration; // IFTIMING.CSNDUR
            u32 rx_delay;     // IFTIMING.RXDELAY
            u32 dcx_pin;      // PSELDCX
            u32 dcx_config;   // DCXCNT
#endif

        } m_SpiSavedConfig;
        void saveSpimConfig() FL_NO_EXCEPT {
            m_SpiSavedConfig.enable         = FASTLED_NRF52_SPIM->ENABLE;
            m_SpiSavedConfig.inten          = FASTLED_NRF52_SPIM->INTENSET;
            m_SpiSavedConfig.shorts         = FASTLED_NRF52_SPIM->SHORTS;
            m_SpiSavedConfig.sck_pin        = FASTLED_NRF52_SPIM->PSEL.SCK;
            m_SpiSavedConfig.mosi_pin       = FASTLED_NRF52_SPIM->PSEL.MOSI;
            m_SpiSavedConfig.miso_pin       = FASTLED_NRF52_SPIM->PSEL.MISO;
            m_SpiSavedConfig.frequency      = FASTLED_NRF52_SPIM->FREQUENCY;
            m_SpiSavedConfig.config         = FASTLED_NRF52_SPIM->CONFIG;
            m_SpiSavedConfig.orc            = FASTLED_NRF52_SPIM->ORC;

#if false // additional configuration to save/restore for SPIM3
            m_SpiSavedConfig.csn_pin        = FASTLED_NRF52_SPIM->PSEL.CSN;
            m_SpiSavedConfig.csn_polarity   = FASTLED_NRF52_SPIM->CSNPOL;
            m_SpiSavedConfig.csn_duration   = FASTLED_NRF52_SPIM->IFTIMING.CSNDUR;
            m_SpiSavedConfig.dcx_pin        = FASTLED_NRF52_SPIM->PSELDCX;
            m_SpiSavedConfig.dcx_config     = FASTLED_NRF52_SPIM->DCXCNT;
#endif
        }
        void restoreSpimConfig() FL_NO_EXCEPT {
            // SPIM must be disabled before modifying PSEL/CONFIG/FREQUENCY
            // registers per nRF52840 PS (#5919).
            nrf_spim_disable(FASTLED_NRF52_SPIM);

            FASTLED_NRF52_SPIM->INTENCLR        = 0xFFFFFFFF;
            FASTLED_NRF52_SPIM->INTENSET        = m_SpiSavedConfig.inten;
            FASTLED_NRF52_SPIM->SHORTS          = m_SpiSavedConfig.shorts;
            FASTLED_NRF52_SPIM->PSEL.SCK        = m_SpiSavedConfig.sck_pin;
            FASTLED_NRF52_SPIM->PSEL.MOSI       = m_SpiSavedConfig.mosi_pin;
            FASTLED_NRF52_SPIM->PSEL.MISO       = m_SpiSavedConfig.miso_pin;
            FASTLED_NRF52_SPIM->FREQUENCY       = m_SpiSavedConfig.frequency;
            FASTLED_NRF52_SPIM->CONFIG          = m_SpiSavedConfig.config;
            FASTLED_NRF52_SPIM->ORC             = m_SpiSavedConfig.orc;

#if false // additional configuration to save/restore for SPIM3
            FASTLED_NRF52_SPIM->PSEL.CSN        = m_SpiSavedConfig.csn_pin;
            FASTLED_NRF52_SPIM->CSNPOL          = m_SpiSavedConfig.csn_polarity;
            FASTLED_NRF52_SPIM->IFTIMING.CSNDUR = m_SpiSavedConfig.csn_duration;
            FASTLED_NRF52_SPIM->PSELDCX         = m_SpiSavedConfig.dcx_pin;
            FASTLED_NRF52_SPIM->DCXCNT          = m_SpiSavedConfig.dcx_config;
#endif
            FASTLED_NRF52_SPIM->ENABLE          = m_SpiSavedConfig.enable;
        }

    public:
        NRF52HardwareSPIOutput() {}

        // Low frequency GPIO is for signals with a frequency up to 10 kHz.  Lowest speed SPIM is 125kbps.
        FL_STATIC_ASSERT(!Nrf52HwPin<_DATA_PIN>::LowSpeedOnlyRecommended(),  "Invalid (low-speed only) pin specified");
        FL_STATIC_ASSERT(!Nrf52HwPin<_CLOCK_PIN>::LowSpeedOnlyRecommended(), "Invalid (low-speed only) pin specified");
        // An invalid pin's Nrf52HwPin resolves to P0.00, and this driver never
        // constructs FastPin, so no runtime warning would fire (#5190).
        FL_STATIC_ASSERT(nrf52_pin_routable<_DATA_PIN>(),  "This pin is marked invalid in the nRF52 variant table; the SPIM driver would drive P0.00 instead. Use a different pin.");
        FL_STATIC_ASSERT(nrf52_pin_routable<_CLOCK_PIN>(), "This pin is marked invalid in the nRF52 variant table; the SPIM driver would drive P0.00 instead. Use a different pin.");

        /// initialize the SPI subssytem
        void init() FL_NO_EXCEPT {
            // 0. Ensure SPIM is disabled before modifying PSEL/FREQUENCY/CONFIG
            nrf_spim_disable(FASTLED_NRF52_SPIM);

            // 1. set pins to output/H0H1 drive/etc.
            Nrf52HwPin<_DATA_PIN>::setOutput();
            Nrf52HwPin<_CLOCK_PIN>::setOutput();
            // writeBit pulses from the latch once SPIM releases the pin, so it must idle low.
            Nrf52HwPin<_CLOCK_PIN>::lo();

            // 2. Configure SPIMx
            nrf_spim_configure(
                FASTLED_NRF52_SPIM,
                NRF_SPIM_MODE_0,
                NRF_SPIM_BIT_ORDER_MSB_FIRST
                );
            nrf_spim_frequency_set(
                FASTLED_NRF52_SPIM,
                spimFrequency()
                );
            nrf_spim_pins_set(
                FASTLED_NRF52_SPIM,
                Nrf52HwPin<_CLOCK_PIN>::nrf_pin(),
                Nrf52HwPin<_DATA_PIN>::nrf_pin(),
                NRF_SPIM_PIN_NOT_CONNECTED
                );

            // 4. Ensure events are cleared
            nrf_spim_event_clear(FASTLED_NRF52_SPIM, NRF_SPIM_EVENT_END);
            nrf_spim_event_clear(FASTLED_NRF52_SPIM, NRF_SPIM_EVENT_STARTED);

            // 5. Enable the SPIM instance
            nrf_spim_enable(FASTLED_NRF52_SPIM);
        }

        /// latch the CS select
        void select() FL_NO_EXCEPT {
            //ASSERT(!s_InUse);
            saveSpimConfig();
            s_InUse = true;
            init();
        }

        /// release the CS select
        void release() FL_NO_EXCEPT {
            //ASSERT(s_InUse);
            waitFully();
            s_InUse = false;
            restoreSpimConfig();
        }

        void endTransaction() FL_NO_EXCEPT {
            waitFully();
            release();
        }

        /// wait until all queued up data has been written
        static void waitFully() FL_NO_EXCEPT {
            if (!s_NeedToWait) return;
            // else, need to wait for END event
            while(!FASTLED_NRF52_SPIM->EVENTS_END) {};
            s_NeedToWait = 0;
            // only use two events in this code...
            nrf_spim_event_clear(FASTLED_NRF52_SPIM, NRF_SPIM_EVENT_END);
            nrf_spim_event_clear(FASTLED_NRF52_SPIM, NRF_SPIM_EVENT_STARTED);
            return;
        }
        // wait only until we can add a new transaction into the registers
        // (caller must still waitFully() before actually starting this next transaction)
        static void wait() FL_NO_EXCEPT {
            if (!s_NeedToWait) return;
            while (!FASTLED_NRF52_SPIM->EVENTS_STARTED) {};
            // leave the event set here... caller must waitFully() and start next transaction
            return;
        }

        /// write a byte out via SPI (returns immediately on writing register)
        static void writeByte(u8 b) FL_NO_EXCEPT {
            wait();
            // cannot use pointer to stack, so copy to m_buffer[]
            u8 i = (s_BufferIndex ? 1u : 0u);
            s_BufferIndex = !s_BufferIndex; // 1 <==> 0 swap

            s_Buffer[i][0u] = b; // cannot use the stack location, so copy to a more permanent buffer...
            nrf_spim_tx_buffer_set(
                FASTLED_NRF52_SPIM,
                &(s_Buffer[i][0u]),
                1
                );

            waitFully();
            s_NeedToWait = true;
            nrf_spim_task_trigger(
                FASTLED_NRF52_SPIM,
                NRF_SPIM_TASK_START
                );
            return;
        }

        /// write a word out via SPI (returns immediately on writing register)
        static void writeWord(u16 w) FL_NO_EXCEPT {
            wait();
            // cannot use pointer to stack, so copy to m_buffer[]
            u8 i = (s_BufferIndex ? 1u : 0u);
            s_BufferIndex = !s_BufferIndex; // 1 <==> 0 swap

            s_Buffer[i][0u] = (w >> 8u); // cannot use the stack location, so copy to a more permanent buffer...
            s_Buffer[i][1u] = (w & 0xFFu); // cannot use the stack location, so copy to a more permanent buffer...
            nrf_spim_tx_buffer_set(
                FASTLED_NRF52_SPIM,
                &(s_Buffer[i][0u]),
                2
                );

            waitFully();
            s_NeedToWait = true;
            nrf_spim_task_trigger(
                FASTLED_NRF52_SPIM,
                NRF_SPIM_TASK_START
                );
            return;
        }

        /// A raw set of writing byte values, assumes setup/init/waiting done elsewhere (static for use by adjustment classes)
        static void writeBytesValueRaw(u8 value, int len) FL_NO_EXCEPT {
            while (len--) { writeByte(value); }
        }

        /// A full cycle of writing a value for len bytes, including select, release, and waiting
        void writeBytesValue(u8 value, int len) FL_NO_EXCEPT {
            select();
            writeBytesValueRaw(value, len);
            waitFully();
            release();
        }

        /// A full cycle of writing a raw block of data out, including select, release, and waiting
        void writeBytes(u8 *data, int len) FL_NO_EXCEPT {
            // This is a special-case, with no adjustment of the bytes... write them directly...
            select();
            wait();
            nrf_spim_tx_buffer_set(
                FASTLED_NRF52_SPIM,
                data,
                len
                );
            waitFully();
            s_NeedToWait = true;
            nrf_spim_task_trigger(
                FASTLED_NRF52_SPIM,
                NRF_SPIM_TASK_START
                );
            waitFully();
            release();
        }

        /// A full cycle of writing a raw block of data out, including select, release, and waiting
        template<class D> void writeBytes(u8 *data, int len) FL_NO_EXCEPT {
            u8 * end = data + len;
            select();
            wait();
            while(data != end) {
                writeByte(D::adjust(*data++));
            }
            D::postBlock(len);
            waitFully();
            release();
        }
        /// specialization for DATA_NOP ...
        //template<DATA_NOP> void writeBytes(uint8_t * data, int len) {
        //    writeBytes(data, len);
        //}

        /// write a single bit out, which bit from the passed in byte is determined by template parameter
        template <u8 BIT> inline static void writeBit(u8 b) FL_NO_EXCEPT {
            // SPIM instance must be finished transmitting and then disabled
            waitFully();
            nrf_spim_disable(FASTLED_NRF52_SPIM);
            // set the data pin to appropriate state
            if (b & (1 << BIT)) {
                Nrf52HwPin<_DATA_PIN>::hi();
            } else {
                Nrf52HwPin<_DATA_PIN>::lo();
            }
            // delay 1/2 cycle per SPI bit
            fl::delaycycles<_SPI_CLOCK_DIVIDER/2>();
            Nrf52HwPin<_CLOCK_PIN>::hi();
            fl::delaycycles<_SPI_CLOCK_DIVIDER/2>();
            Nrf52HwPin<_CLOCK_PIN>::lo();
            // re-enable the SPIM instance
            nrf_spim_enable(FASTLED_NRF52_SPIM);
        }

        /// Finalize transmission (no-op for NRF52 SPI)
        /// This method exists for compatibility with other SPI implementations
        /// that may need to flush buffers or perform post-transmission operations
        static void finalizeTransmission() { }

        /// write out pixel data from the given PixelController object, including select, release, and waiting
        template <u8 FLAGS, class D, EOrder RGB_ORDER> void writePixels(PixelController<RGB_ORDER> pixels, void* context = nullptr) FL_NO_EXCEPT {
            select();
            int len = pixels.mLen;
            // TODO: If user indicates a pre-allocated double-buffer,
            //       then process all the pixels at once into that buffer,
            //       then use the non-templated WriteBytes(data, len) function
            //       to write the entire buffer as a single SPI transaction.
            while (pixels.has(1)) {
                if (FLAGS & FLAG_START_BIT) {
                    writeBit<0>(1);
                }
                writeByte(D::adjust(pixels.loadAndScale0()));
                writeByte(D::adjust(pixels.loadAndScale1()));
                writeByte(D::adjust(pixels.loadAndScale2()));
                pixels.advanceData();
                pixels.stepDithering();
            }
            D::postBlock(len);
            waitFully();
            release();
        }
    };

    // Static member definition and initialization using templates.
    // see https://stackoverflow.com/questions/3229883/static-member-initialization-in-a-class-template#answer-3229919
    template <u8 _DATA_PIN, u8 _CLOCK_PIN, u32 _SPI_CLOCK_DIVIDER>
    bool NRF52HardwareSPIOutput<_DATA_PIN, _CLOCK_PIN, _SPI_CLOCK_DIVIDER>::s_InUse = false;
    template <u8 _DATA_PIN, u8 _CLOCK_PIN, u32 _SPI_CLOCK_DIVIDER>
    bool NRF52HardwareSPIOutput<_DATA_PIN, _CLOCK_PIN, _SPI_CLOCK_DIVIDER>::s_NeedToWait = false;
    template <u8 _DATA_PIN, u8 _CLOCK_PIN, u32 _SPI_CLOCK_DIVIDER>
    u8 NRF52HardwareSPIOutput<_DATA_PIN, _CLOCK_PIN, _SPI_CLOCK_DIVIDER>::s_BufferIndex = 0;
    template <u8 _DATA_PIN, u8 _CLOCK_PIN, u32 _SPI_CLOCK_DIVIDER>
    u8 NRF52HardwareSPIOutput<_DATA_PIN, _CLOCK_PIN, _SPI_CLOCK_DIVIDER>::s_Buffer[2][2] = {{0,0},{0,0}};

#endif // #ifndef FASTLED_FORCE_SOFTWARE_SPI




}  // namespace fl
#endif // __FASTSPI_ARM_NRF52_H
