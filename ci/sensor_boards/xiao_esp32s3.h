#pragma once

#if !defined(ARDUINO_XIAO_ESP32S3) && !defined(ARDUINO_SEEED_XIAO_ESP32S3)
#error "This sensor profile requires the Seeed XIAO ESP32-S3 variant"
#endif

#include "sensor_rpc.h"
#include <driver/gpio.h>
#include <esp_timer.h>
#include <nvs.h>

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
    int level(int gpio) const {
        return gpio_get_level(static_cast<gpio_num_t>(gpio));
    }
    fl::u32 uptime() const {
        return static_cast<fl::u32>(esp_timer_get_time() / 1000);
    }
    bool load(fl::string& text) const {
        text.clear();
        nvs_handle_t handle = 0;
        esp_err_t err = nvs_open("fl_sensor", NVS_READONLY, &handle);
        if (err == ESP_ERR_NVS_NOT_FOUND) return true;
        if (err != ESP_OK) return false;
        char buf[128] = {};
        size_t len = sizeof(buf);
        err = nvs_get_str(handle, "config", buf, &len);
        nvs_close(handle);
        if (err == ESP_ERR_NVS_NOT_FOUND) return true;
        if (err != ESP_OK || len < 2 || len > sizeof(buf)) return false;
        text = buf;
        return text.size() + 1 == len;
    }
    bool save(const fl::string& text) const {
        nvs_handle_t handle = 0;
        if (nvs_open("fl_sensor", NVS_READWRITE, &handle) != ESP_OK) return false;
        const bool ok = nvs_set_str(handle, "config", text.c_str()) == ESP_OK &&
                        nvs_commit(handle) == ESP_OK;
        nvs_close(handle);
        return ok;
    }
};
} // namespace sensor_rpc
