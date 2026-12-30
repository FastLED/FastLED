#pragma once

#if !defined(ARDUINO_XIAO_ESP32S3) && !defined(ARDUINO_SEEED_XIAO_ESP32S3)
#error "This sensor profile requires the Seeed XIAO ESP32-S3 variant"
#endif

#include "sensor_rpc.h"

namespace sensor_rpc {
// Keep this ceiling in sync with xiao_esp32s3.py. The application must select
// a subset already configured as inputs. Neither storage nor RPC enables pins.
struct XiaoEsp32s3 {
    fl::string device;
    fl::u32 reviewed;
    bool allowed(int gpio) const {
        switch (gpio) {
        case 1: case 2: case 5: case 6: case 7: case 8: case 9:
            return (reviewed & (1u << gpio)) != 0;
        default:
            return false;
        }
    }
    int level(int gpio) const;
    fl::u32 uptime() const;
    bool load(fl::string& text) const;
    bool save(const fl::string& text) const;
};
} // namespace sensor_rpc
