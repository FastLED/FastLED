#include "xiao_esp32s3.h"

#include <driver/gpio.h>
#include <esp_timer.h>
#include <nvs.h>

namespace sensor_rpc {
int XiaoEsp32s3::level(int gpio) const {
    return gpio_get_level(static_cast<gpio_num_t>(gpio));
}

fl::u32 XiaoEsp32s3::uptime() const {
    return static_cast<fl::u32>(esp_timer_get_time() / 1000);
}

bool XiaoEsp32s3::load(fl::string& text) const {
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

bool XiaoEsp32s3::save(const fl::string& text) const {
    nvs_handle_t handle = 0;
    if (nvs_open("fl_sensor", NVS_READWRITE, &handle) != ESP_OK) return false;
    const bool ok = nvs_set_str(handle, "config", text.c_str()) == ESP_OK &&
                    nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

} // namespace sensor_rpc
