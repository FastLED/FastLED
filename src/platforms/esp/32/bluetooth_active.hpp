#pragma once

// IWYU pragma: private

#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
// IWYU pragma: begin_keep
#include <sdkconfig.h>
#include <soc/soc_caps.h>
// IWYU pragma: end_keep

#if SOC_BT_SUPPORTED && defined(CONFIG_BT_ENABLED)
// IWYU pragma: begin_keep
#include <esp_bt.h>
// IWYU pragma: end_keep
FL_EXTERN_C_BEGIN
FL_LINK_WEAK esp_bt_controller_status_t esp_bt_controller_get_status(void);
FL_EXTERN_C_END
#endif

namespace fl {
namespace platforms {

inline bool bluetoothControllerEnabled() FL_NO_EXCEPT {
#if SOC_BT_SUPPORTED && defined(CONFIG_BT_ENABLED)
    return esp_bt_controller_get_status != nullptr &&
           esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED;
#else
    return false;
#endif
}

} // namespace platforms
} // namespace fl
