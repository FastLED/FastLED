"""RED->GREEN tests for bounded ESP32 USB-Serial-JTAG and TinyUSB CDC writes (#5678).

Compiles the real production implementations:
  - src/platforms/esp/32/drivers/usb_serial_jtag_esp32_idf.hpp
  - src/platforms/esp/32/drivers/usb_cdc_esp32.cpp.hpp
against minimal fake ESP-IDF / FreeRTOS / TinyUSB headers on the host and
executes the resulting binaries to verify headless non-blocking behavior,
fast-drop stall backoff, flush guards, and automatic host-reconnect recovery.
"""

from __future__ import annotations

import shutil
import sys
from pathlib import Path
from typing import cast

import pytest
from running_process import RunningProcess


SRC = Path(__file__).resolve().parents[2] / "src"


def _run_cmd(args: list[str], timeout: int) -> tuple[int, str]:
    res = RunningProcess.run(
        args,
        check=False,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )
    out = cast(str, res.stdout or "")
    return res.returncode, out


def _compiler() -> str:
    compiler = shutil.which("c++") or shutil.which("clang++")
    if compiler is None:
        pytest.skip("C++ compiler required for ESP32 USB TX tests")
    return compiler


def _write_fake_idf_usj_headers(root: Path, idf_major: int, idf_minor: int) -> None:
    (root / "sdkconfig.h").write_text("#define CONFIG_IDF_TARGET_ESP32C6 1\n")
    (root / "esp_idf_version.h").write_text(
        f"#pragma once\n"
        f"#define ESP_IDF_VERSION_VAL(major, minor, patch) (((major) << 16) | ((minor) << 8) | (patch))\n"
        f"#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL({idf_major}, {idf_minor}, 0)\n"
    )
    (root / "esp_err.h").write_text(
        "#pragma once\n"
        "typedef int esp_err_t;\n"
        "#define ESP_OK 0\n"
        "#define ESP_FAIL -1\n"
        "#define ESP_ERR_TIMEOUT 0x107\n"
        "#define ESP_ERR_INVALID_STATE 0x103\n"
    )
    (root / "esp_rom_uart.h").write_text(
        "#pragma once\n"
        'extern "C" int esp_rom_output_tx_one_char(unsigned char c);\n'
        'extern "C" int esp_rom_uart_tx_one_char(unsigned char c);\n'
    )
    (root / "esp_rom_serial_output.h").write_text(
        '#pragma once\nextern "C" int esp_rom_output_tx_one_char(unsigned char c);\n'
    )
    freertos = root / "freertos"
    freertos.mkdir(parents=True, exist_ok=True)
    (freertos / "FreeRTOS.h").write_text(
        "#pragma once\n"
        "typedef unsigned int TickType_t;\n"
        "#define portTICK_PERIOD_MS 1u\n"
        "#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))\n"
        "#define pdTRUE 1\n"
        "#define pdPASS 1\n"
        "#define portMAX_DELAY 0xffffffffu\n"
    )
    (freertos / "task.h").write_text(
        "#pragma once\n"
        '#include "freertos/FreeRTOS.h"\n'
        'extern "C" void vTaskDelay(TickType_t ticks);\n'
        'extern "C" TickType_t xTaskGetTickCount(void);\n'
    )
    (freertos / "semphr.h").write_text(
        "#pragma once\n"
        '#include "freertos/FreeRTOS.h"\n'
        "typedef void* SemaphoreHandle_t;\n"
        "typedef int BaseType_t;\n"
        "typedef struct { int dummy; } StaticSemaphore_t;\n"
        "static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return nullptr; }\n"
        "static inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* s) { return s; }\n"
        "static inline SemaphoreHandle_t xSemaphoreCreateRecursiveMutexStatic(StaticSemaphore_t* s) { return s; }\n"
        "static inline void vSemaphoreDelete(SemaphoreHandle_t) {}\n"
        "static inline BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return pdTRUE; }\n"
        "static inline BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t, TickType_t) { return pdTRUE; }\n"
        "static inline BaseType_t xSemaphoreGive(SemaphoreHandle_t) { return pdTRUE; }\n"
        "static inline BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t) { return pdTRUE; }\n"
    )
    driver = root / "driver"
    driver.mkdir(parents=True, exist_ok=True)
    (driver / "usb_serial_jtag.h").write_text(
        "#pragma once\n"
        '#include "esp_err.h"\n'
        '#include "freertos/FreeRTOS.h"\n'
        "typedef struct { unsigned int tx_buffer_size; unsigned int rx_buffer_size; } usb_serial_jtag_driver_config_t;\n"
        'extern "C" esp_err_t usb_serial_jtag_driver_install(const usb_serial_jtag_driver_config_t* cfg);\n'
        'extern "C" esp_err_t usb_serial_jtag_driver_uninstall(void);\n'
        'extern "C" bool usb_serial_jtag_is_driver_installed(void);\n'
        'extern "C" bool usb_serial_jtag_is_connected(void);\n'
        'extern "C" int usb_serial_jtag_write_bytes(const void* src, __SIZE_TYPE__ size, TickType_t ticks_to_wait);\n'
        'extern "C" int usb_serial_jtag_read_bytes(void* buf, unsigned int length, TickType_t ticks_to_wait);\n'
        'extern "C" esp_err_t usb_serial_jtag_wait_tx_done(TickType_t ticks_to_wait);\n'
    )


@pytest.mark.parametrize("idf_major,idf_minor", [(5, 5), (5, 1)])
def test_usj_bounded_write_stall_and_recovery(
    tmp_path: Path, idf_major: int, idf_minor: int
) -> None:
    compiler = _compiler()
    _write_fake_idf_usj_headers(tmp_path, idf_major, idf_minor)

    harness = tmp_path / "harness.cpp"
    harness.write_text(
        """
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "platforms/esp/32/drivers/usb_serial_jtag_esp32_idf.hpp"

namespace fl {
void println(const char*) FL_NO_EXCEPT {}
}  // namespace fl

namespace {
struct FakeUsj {
    bool connected = true;
    bool installed = false;
    int tx_capacity = 0; // bytes host will accept before blocking (0 = full)
    int write_calls = 0;
    int flush_calls = 0;
    TickType_t now_ticks = 100;
    TickType_t total_wait_ticks = 0;
    TickType_t last_wait_ticks = 9999;
    bool abort_on_runaway = true;
    size_t captured_len = 0;
    char captured[8192] = {};
};
FakeUsj g;
}  // namespace

#undef esp_rom_output_tx_one_char
extern "C" {
int esp_rom_output_tx_one_char(unsigned char) { return 0; }
int esp_rom_uart_tx_one_char(unsigned char) { return 0; }
void vTaskDelay(TickType_t ticks) { g.now_ticks += ticks; }
TickType_t xTaskGetTickCount(void) { return g.now_ticks; }

esp_err_t usb_serial_jtag_driver_install(const usb_serial_jtag_driver_config_t*) {
    g.installed = true;
    return ESP_OK;
}
esp_err_t usb_serial_jtag_driver_uninstall(void) {
    g.installed = false;
    return ESP_OK;
}
bool usb_serial_jtag_is_driver_installed(void) { return g.installed; }
bool usb_serial_jtag_is_connected(void) { return g.connected; }
int usb_serial_jtag_read_bytes(void*, unsigned int, TickType_t) { return 0; }
esp_err_t usb_serial_jtag_wait_tx_done(TickType_t ticks_to_wait) {
    ++g.flush_calls;
    g.total_wait_ticks += ticks_to_wait;
    g.now_ticks += ticks_to_wait;
    return ESP_ERR_TIMEOUT;
}
int usb_serial_jtag_write_bytes(const void* src, __SIZE_TYPE__ size, TickType_t ticks_to_wait) {
    ++g.write_calls;
    g.last_wait_ticks = ticks_to_wait;
    if (g.abort_on_runaway && g.write_calls > 16) {
        std::fprintf(stderr, "FAIL: infinite retry loop detected (write_calls=%d)\\n", g.write_calls);
        std::exit(42);
    }
    if (g.tx_capacity <= 0) {
        g.total_wait_ticks += ticks_to_wait;
        g.now_ticks += ticks_to_wait;
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 3, 0)
        // Real ESP-IDF 5.1 usb_serial_jtag_write_bytes() returned `size` even
        // when xRingbufferSend() timed out.
        return static_cast<int>(size);
#else
        return 0;
#endif
    }
    int n = static_cast<int>(size);
    if (n > g.tx_capacity) n = g.tx_capacity;
    if (g.captured_len + static_cast<size_t>(n) <= sizeof(g.captured)) {
        std::memcpy(g.captured + g.captured_len, src, static_cast<size_t>(n));
        g.captured_len += static_cast<size_t>(n);
    }
    g.tx_capacity -= n;
    return n;
}
}  // extern "C"

#define CHECK(cond, msg) do { \\
    if (!(cond)) { \\
        std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\\n", __FILE__, __LINE__, msg); \\
        return 1; \\
    } \\
} while (0)

int main() {
    fl::UsbSerialJtagEsp32 usj;
    CHECK(usj.isBuffered(), "driver should be buffered");

    // 1. Stalled host (FIFO full): must NOT infinite-loop and must bound wait <= 20ms.
    g.connected = true;
    g.tx_capacity = 0;
    g.write_calls = 0;
    g.total_wait_ticks = 0;
    const fl::u8 payload[64] = {'A'};
    size_t w1 = usj.write(payload, sizeof(payload));
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0)
    CHECK(w1 == 0, "stalled write should return 0");
    CHECK(g.write_calls == 1, "stalled write should not spin");
    CHECK(g.total_wait_ticks <= 20, "first stall should be bounded to <= 20ms");

    // 2. Subsequent writes while stalled must fast-drop with 0ms wait.
    g.write_calls = 0;
    g.total_wait_ticks = 0;
    usj.write("hello world");
    usj.writeln("line two");
    CHECK(g.total_wait_ticks == 0, "subsequent stalled writes must drop in 0ms");

    // 3. flush() while stalled must return false immediately without calling wait_tx_done.
    g.flush_calls = 0;
    CHECK(!usj.flush(1000), "flush while stalled should return false");
    CHECK(g.flush_calls == 0, "flush while stalled must not block in wait_tx_done");
#else
    // ESP-IDF < 5.3 returns requested size even on FIFO timeout; verify we
    // preserve the positive result without spinning and still bound wait <= 20ms
    // (including across a multi-chunk payload).
    CHECK(w1 == sizeof(payload), "IDF < 5.3 preserves SDK positive return");
    CHECK(g.write_calls == 1, "IDF < 5.3 write must not spin");
    CHECK(g.total_wait_ticks <= 20, "IDF < 5.3 write wait must be bounded to <= 20ms");

    g.write_calls = 0;
    g.total_wait_ticks = 0;
    fl::u8 multi[1200] = {};
    usj.write(multi, sizeof(multi));
    CHECK(g.total_wait_ticks <= 20, "IDF < 5.3 multi-chunk write shares one <= 20ms deadline");
#endif

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0)
    // Empty lines must probe with zero wait and recover when the host drains.
    g.captured_len = 0;
    g.tx_capacity = 2048;
    usj.writeln("");
    CHECK(g.last_wait_ticks == 0, "empty-line recovery must use a zero-wait probe");
    CHECK(g.captured_len == 1 && g.captured[0] == '\\n', "empty line must recover");
    g.tx_capacity = 0;
    usj.write("stall again");
#endif

    // 4. Host reconnects / drains FIFO: next write must self-heal and send >512B intact.
    g.tx_capacity = 2048;
    g.write_calls = 0;
    g.total_wait_ticks = 0;
    g.captured_len = 0;
    char big[700];
    std::memset(big, 'Z', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\\0';
    usj.writeln(big);
    CHECK(g.captured_len == 700, "self-healed writeln must deliver full 699B + newline");
    CHECK(g.captured[699] == '\\n', "newline must be delivered");

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
    // 4b. Unstalled flush(1000) when host stops draining (ringbuffer had space
    // for write() so mTxStalled is still false) must clamp to mTxState.timeoutMs()
    // (20ms default), NOT block for the 1000ms UART default (#5681 hardware find).
    g.connected = true;
    g.flush_calls = 0;
    g.total_wait_ticks = 0;
    CHECK(!usj.flush(1000), "unstalled flush on closed monitor returns false");
    CHECK(g.flush_calls == 1, "unstalled flush invokes wait_tx_done once");
    CHECK(g.total_wait_ticks <= 20, "unstalled flush(1000) must clamp to <= 20ms TX timeout");
    // Second flush immediately sees mTxStalled == true and skips wait_tx_done in 0ms.
    g.flush_calls = 0;
    g.total_wait_ticks = 0;
    CHECK(!usj.flush(1000), "stalled flush returns false immediately");
    CHECK(g.flush_calls == 0, "stalled flush must skip wait_tx_done");
    // Re-heal before disconnected test.
    g.tx_capacity = 64;
    CHECK(usj.write(payload, 4) == 4, "re-heal write succeeds");
#else
    // IDF < 5.4 flush() clamps vTaskDelay to min(effectiveTimeoutMs, 10) and skips when 0.
    g.now_ticks = 1000;
    CHECK(usj.flush(1000), "IDF < 5.4 flush(1000) returns true");
    CHECK(g.now_ticks - 1000 == 10, "IDF < 5.4 flush(1000) caps delay at 10ms");
    g.now_ticks = 1000;
    CHECK(usj.flush(4), "IDF < 5.4 flush(4) returns true");
    CHECK(g.now_ticks - 1000 == 4, "IDF < 5.4 flush(4) honors shorter timeout");
    usj.setTxTimeoutMs(0);
    g.now_ticks = 1000;
    CHECK(usj.flush(1000), "IDF < 5.4 zero-timeout flush returns true");
    CHECK(g.now_ticks == 1000, "IDF < 5.4 zero-timeout flush skips vTaskDelay");
    usj.setTxTimeoutMs(20);
#endif

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0)
    // 5. Disconnected USB: 0 write calls and 0 flush calls.
    g.connected = false;
    g.tx_capacity = 2048;
    g.write_calls = 0;
    g.flush_calls = 0;
    CHECK(usj.write(payload, sizeof(payload)) == 0, "disconnected write returns 0");
    CHECK(g.write_calls == 0, "disconnected write must not call driver");
    CHECK(!usj.flush(1000), "disconnected flush returns false");
    CHECK(g.flush_calls == 0, "disconnected flush must not call wait_tx_done");
#endif

    return 0;
}
"""
    )

    exe_suffix = ".exe" if sys.platform == "win32" else ""
    exe = tmp_path / f"usj_test{exe_suffix}"
    rc, out = _run_cmd(
        [
            compiler,
            "-std=c++17",
            "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",
            "-DESP32=1",
            f"-I{tmp_path}",
            f"-I{SRC}",
            str(harness),
            "-o",
            str(exe),
        ],
        timeout=30,
    )
    assert rc == 0, out

    run_rc, run_out = _run_cmd([str(exe)], timeout=10)
    assert run_rc == 0, run_out


@pytest.mark.parametrize("idf_major,idf_minor", [(5, 5), (5, 1)])
def test_usj_flush_floor_tick_conversion_at_100hz(
    tmp_path: Path, idf_major: int, idf_minor: int
) -> None:
    """At 100 Hz (portTICK_PERIOD_MS == 10), flush() must never round above its cap."""
    compiler = _compiler()
    _write_fake_idf_usj_headers(tmp_path, idf_major, idf_minor)
    (tmp_path / "freertos" / "FreeRTOS.h").write_text(
        "#pragma once\n"
        "typedef unsigned int TickType_t;\n"
        "#define portTICK_PERIOD_MS 10u\n"
        "#define pdMS_TO_TICKS(ms) ((TickType_t)((ms) / 10u))\n"
        "#define pdTRUE 1\n"
        "#define pdPASS 1\n"
        "#define portMAX_DELAY 0xffffffffu\n"
    )
    harness = tmp_path / "flush_100hz.cpp"
    harness.write_text(
        """
#include <cstdio>
#include "platforms/esp/32/drivers/usb_serial_jtag_esp32_idf.hpp"

namespace fl { void println(const char*) FL_NO_EXCEPT {} }

namespace {
struct State {
    TickType_t now = 100;
    TickType_t last_wait = 9999;
    int wait_calls = 0;
    int delay_calls = 0;
} g;
}  // namespace

#undef esp_rom_output_tx_one_char
extern "C" {
int esp_rom_output_tx_one_char(unsigned char) { return 0; }
int esp_rom_uart_tx_one_char(unsigned char) { return 0; }
void vTaskDelay(TickType_t ticks) { ++g.delay_calls; g.now += ticks; }
TickType_t xTaskGetTickCount(void) { return g.now; }
esp_err_t usb_serial_jtag_driver_install(const usb_serial_jtag_driver_config_t*) { return ESP_OK; }
esp_err_t usb_serial_jtag_driver_uninstall(void) { return ESP_OK; }
bool usb_serial_jtag_is_driver_installed(void) { return true; }
bool usb_serial_jtag_is_connected(void) { return true; }
int usb_serial_jtag_read_bytes(void*, unsigned int, TickType_t) { return 0; }
int usb_serial_jtag_write_bytes(const void*, __SIZE_TYPE__ n, TickType_t) { return static_cast<int>(n); }
esp_err_t usb_serial_jtag_wait_tx_done(TickType_t ticks) {
    ++g.wait_calls;
    g.last_wait = ticks;
    g.now += ticks;
    return ESP_ERR_TIMEOUT;
}
}  // extern "C"

#define CHECK(c, m) do { if (!(c)) { std::fprintf(stderr, "FAIL: %s\\n", m); return 1; } } while (0)

int main() {
    fl::UsbSerialJtagEsp32 usj;
    CHECK(usj.isBuffered(), "buffered");
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
    // 5ms < 10ms tick -> 0 ticks (does not exceed 5ms cap or latch stalled)
    usj.setTxTimeoutMs(5);
    CHECK(!usj.flush(1000), "5ms flush times out cleanly");
    CHECK(g.last_wait == 0, "5ms at 100Hz floors to 0 ticks");
    // Not stalled after 0-tick flush: next 15ms flush still invokes wait_tx_done with 1 tick (10ms <= 15ms)
    usj.setTxTimeoutMs(15);
    CHECK(!usj.flush(1000), "15ms flush times out cleanly");
    CHECK(g.last_wait == 1, "15ms at 100Hz floors to 1 tick (10ms <= 15ms)");
#else
    // IDF < 5.4: 5ms sub-tick budget skips vTaskDelay and returns false (did not wait)
    usj.setTxTimeoutMs(5);
    g.delay_calls = 0;
    CHECK(!usj.flush(1000), "IDF < 5.4 sub-tick budget returns false without oversleeping");
    CHECK(g.delay_calls == 0, "IDF < 5.4 sub-tick budget skips vTaskDelay");
    // 0ms explicit budget skips vTaskDelay and returns true
    usj.setTxTimeoutMs(0);
    CHECK(usj.flush(1000), "IDF < 5.4 zero budget returns true");
    CHECK(g.delay_calls == 0, "IDF < 5.4 zero budget skips vTaskDelay");
    // 15ms budget caps to 10ms = 1 tick and returns true
    usj.setTxTimeoutMs(15);
    const TickType_t t0 = g.now;
    CHECK(usj.flush(1000), "IDF < 5.4 15ms budget sleeps 1 tick");
    CHECK(g.now - t0 == 1, "IDF < 5.4 15ms sleeps exactly 1 tick (10ms)");
#endif
    return 0;
}
"""
    )
    exe_suffix = ".exe" if sys.platform == "win32" else ""
    exe = tmp_path / f"flush_100hz{exe_suffix}"
    rc, out = _run_cmd(
        [
            compiler,
            "-std=c++17",
            "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",
            "-DESP32=1",
            f"-I{tmp_path}",
            f"-I{SRC}",
            str(harness),
            "-o",
            str(exe),
        ],
        timeout=30,
    )
    assert rc == 0, out
    run_rc, run_out = _run_cmd([str(exe)], timeout=10)
    assert run_rc == 0, run_out


def _write_fake_tinyusb_headers(root: Path) -> None:
    (root / "sdkconfig.h").write_text("#define CONFIG_IDF_TARGET_ESP32S3 1\n")
    (root / "esp_err.h").write_text(
        "#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n"
    )
    (root / "esp_mac.h").write_text(
        "#pragma once\n"
        '#include "esp_err.h"\n'
        'extern "C" esp_err_t esp_efuse_mac_get_default(unsigned char* mac);\n'
    )
    esp_priv = root / "esp_private"
    esp_priv.mkdir(parents=True, exist_ok=True)
    (esp_priv / "usb_phy.h").write_text(
        "#pragma once\n"
        '#include "esp_err.h"\n'
        "typedef void* usb_phy_handle_t;\n"
        "typedef enum { USB_PHY_CTRL_OTG = 0 } usb_phy_controller_t;\n"
        "typedef enum { USB_PHY_TARGET_INT = 0, USB_PHY_TARGET_UTMI = 1 } usb_phy_target_t;\n"
        "typedef enum { USB_OTG_MODE_DEVICE = 0 } usb_otg_mode_t;\n"
        "typedef enum { USB_PHY_SPEED_FULL = 0, USB_PHY_SPEED_HIGH = 1 } usb_phy_speed_t;\n"
        "typedef struct { usb_phy_controller_t controller; usb_phy_target_t target; usb_otg_mode_t otg_mode; usb_phy_speed_t otg_speed; } usb_phy_config_t;\n"
        'extern "C" esp_err_t usb_new_phy(const usb_phy_config_t*, usb_phy_handle_t*);\n'
        'extern "C" esp_err_t usb_del_phy(usb_phy_handle_t);\n'
    )
    freertos = root / "freertos"
    freertos.mkdir(parents=True, exist_ok=True)
    (freertos / "FreeRTOS.h").write_text(
        "#pragma once\n"
        "typedef unsigned int TickType_t;\n"
        "typedef int BaseType_t;\n"
        "typedef unsigned int UBaseType_t;\n"
        "#define portTICK_PERIOD_MS 1u\n"
        "#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))\n"
        "#define pdTRUE 1\n"
        "#define pdPASS 1\n"
        "#define portMAX_DELAY 0xffffffffu\n"
        "#define configMAX_PRIORITIES 25\n"
    )
    (freertos / "semphr.h").write_text(
        "#pragma once\n"
        '#include "freertos/FreeRTOS.h"\n'
        "typedef void* SemaphoreHandle_t;\n"
        'extern "C" SemaphoreHandle_t xSemaphoreCreateMutex(void);\n'
        'extern "C" void vSemaphoreDelete(SemaphoreHandle_t);\n'
        'extern "C" BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t);\n'
        'extern "C" BaseType_t xSemaphoreGive(SemaphoreHandle_t);\n'
    )
    (freertos / "task.h").write_text(
        "#pragma once\n"
        '#include "freertos/FreeRTOS.h"\n'
        "typedef void* TaskHandle_t;\n"
        "typedef void (*TaskFunction_t)(void*);\n"
        'extern "C" BaseType_t xTaskCreate(TaskFunction_t, const char*, unsigned int, void*, UBaseType_t, TaskHandle_t*);\n'
        'extern "C" void vTaskDelete(TaskHandle_t);\n'
        'extern "C" void xTaskNotifyGive(TaskHandle_t);\n'
        'extern "C" unsigned int ulTaskNotifyTake(BaseType_t, TickType_t);\n'
        'extern "C" void vTaskDelay(TickType_t);\n'
        'extern "C" TickType_t xTaskGetTickCount(void);\n'
    )
    (root / "tusb.h").write_text(
        "#pragma once\n"
        "#define CFG_TUD_CDC 1\n"
        "#define CFG_TUD_CDC_TX_BUFSIZE 512\n"
        "#define CFG_TUD_ENDPOINT0_SIZE 64\n"
        "#define CFG_TUD_HID 0\n"
        "#define CFG_TUD_ECM_RNDIS 0\n"
        "#define CFG_TUD_NCM 0\n"
        "#define CFG_TUD_DFU_RUNTIME 0\n"
        "#define CFG_TUD_DFU 0\n"
        "#define CFG_TUD_MSC 0\n"
        "#define TUSB_VERSION_MAJOR 0\n"
        "#define TUSB_VERSION_MINOR 15\n"
        "#define TUSB_DESC_DEVICE 1\n"
        "#define TUSB_DESC_STRING 3\n"
        "#define TUSB_CLASS_MISC 0xef\n"
        "#define MISC_SUBCLASS_COMMON 2\n"
        "#define MISC_PROTOCOL_IAD 1\n"
        "#define TUD_CONFIG_DESC_LEN 9\n"
        "#define TUD_CDC_DESC_LEN 66\n"
        "#define TUD_CONFIG_DESCRIPTOR(a,b,c,d,e,f) 0,0,0,0,0,0,0,0,0\n"
        "#define TUD_CDC_DESCRIPTOR(a,b,c,d,e,f,g) 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0\n"
        "typedef enum { TUSB_SPEED_FULL = 0, TUSB_SPEED_HIGH = 1 } tusb_speed_t;\n"
        "typedef struct { unsigned char a,b; unsigned short c; unsigned char d,e,f,g; unsigned short h,i,j; unsigned char k,l,m,n; } tusb_desc_device_t;\n"
        'extern "C" bool tud_inited(void);\n'
        'extern "C" bool tud_init(unsigned char rhport);\n'
        'extern "C" void tud_task(void);\n'
        'extern "C" tusb_speed_t tud_speed_get(void);\n'
        'extern "C" bool tud_cdc_n_connected(unsigned char itf);\n'
        'extern "C" unsigned int tud_cdc_n_available(unsigned char itf);\n'
        'extern "C" bool tud_cdc_n_peek(unsigned char itf, unsigned char* ch);\n'
        'extern "C" unsigned int tud_cdc_n_read(unsigned char itf, void* buf, unsigned int bufsize);\n'
        'extern "C" unsigned int tud_cdc_n_write_available(unsigned char itf);\n'
        'extern "C" unsigned int tud_cdc_n_write(unsigned char itf, const void* buf, unsigned int bufsize);\n'
        'extern "C" unsigned int tud_cdc_n_write_flush(unsigned char itf);\n'
    )


def test_tinyusb_cdc_bounded_write_stall_and_recovery(tmp_path: Path) -> None:
    compiler = _compiler()
    _write_fake_tinyusb_headers(tmp_path)

    harness = tmp_path / "cdc_harness.cpp"
    harness.write_text(
        """
#include <cstdio>
#include <cstring>

#include "platforms/esp/32/drivers/usb_cdc_esp32.cpp.hpp"

namespace {
struct FakeCdc {
    bool connected = true;
    uint32_t tx_avail = 0;
    TickType_t now_ticks = 500;
    size_t captured_len = 0;
    char captured[4096] = {};
    int mutex_dummy = 0;
};
FakeCdc g;
}  // namespace

extern "C" {
esp_err_t esp_efuse_mac_get_default(unsigned char* mac) { std::memset(mac, 0x11, 6); return ESP_OK; }
esp_err_t usb_new_phy(const usb_phy_config_t*, usb_phy_handle_t* out) { *out = &g.mutex_dummy; return ESP_OK; }
esp_err_t usb_del_phy(usb_phy_handle_t) { return ESP_OK; }
SemaphoreHandle_t xSemaphoreCreateMutex(void) { return &g.mutex_dummy; }
void vSemaphoreDelete(SemaphoreHandle_t) {}
BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t) { return pdTRUE; }
BaseType_t xTaskCreate(TaskFunction_t, const char*, unsigned int, void*, UBaseType_t, TaskHandle_t* out) { *out = &g.mutex_dummy; return pdPASS; }
void vTaskDelete(TaskHandle_t) {}
void xTaskNotifyGive(TaskHandle_t) {}
unsigned int ulTaskNotifyTake(BaseType_t, TickType_t) { return 1; }
void vTaskDelay(TickType_t ticks) { g.now_ticks += ticks; }
TickType_t xTaskGetTickCount(void) { return g.now_ticks; }
bool tud_inited(void) { return false; }
bool tud_init(unsigned char) { return true; }
void tud_task(void) {}
tusb_speed_t tud_speed_get(void) { return TUSB_SPEED_FULL; }
bool tud_cdc_n_connected(unsigned char) { return g.connected; }
unsigned int tud_cdc_n_available(unsigned char) { return 0; }
bool tud_cdc_n_peek(unsigned char, unsigned char*) { return false; }
unsigned int tud_cdc_n_read(unsigned char, void*, unsigned int) { return 0; }
unsigned int tud_cdc_n_write_available(unsigned char) { return g.tx_avail; }
unsigned int tud_cdc_n_write(unsigned char, const void* buf, unsigned int bufsize) {
    unsigned int n = bufsize < g.tx_avail ? bufsize : g.tx_avail;
    if (g.captured_len + n <= sizeof(g.captured)) {
        std::memcpy(g.captured + g.captured_len, buf, n);
        g.captured_len += n;
    }
    g.tx_avail -= n;
    return n;
}
unsigned int tud_cdc_n_write_flush(unsigned char) { return 0; }
}  // extern "C"

#define CHECK(cond, msg) do { \\
    if (!(cond)) { \\
        std::fprintf(stderr, "CHECK FAILED (%s:%d): %s\\n", __FILE__, __LINE__, msg); \\
        return 1; \\
    } \\
} while (0)

int main() {
    fl::UsbCdcEsp32 cdc;
    CHECK(cdc.isBuffered(), "TinyUSB CDC should initialize");

    // 1. Stalled host (DTR high, tx_avail == 0): must bound delay to <= 20ms, NOT 1000ms.
    g.connected = true;
    g.tx_avail = 0;
    TickType_t t0 = g.now_ticks;
    const fl::u8 msg[32] = {'B'};
    CHECK(cdc.write(msg, sizeof(msg)) == 0, "stalled CDC write should return 0");
    TickType_t dt1 = g.now_ticks - t0;
    CHECK(dt1 <= 20, "first CDC stall must be bounded to <= 20ms");

    // 2. Subsequent write while stalled must drop in 0ms.
    t0 = g.now_ticks;
    CHECK(cdc.write(msg, sizeof(msg)) == 0, "second stalled CDC write should drop");
    CHECK(g.now_ticks - t0 == 0, "subsequent stalled CDC write must drop in 0ms");

    // 3. flush() while stalled returns false in 0ms.
    t0 = g.now_ticks;
    CHECK(!cdc.flush(1000), "flush while stalled must return false");
    CHECK(g.now_ticks - t0 == 0, "flush while stalled must take 0ms");

    // Empty lines must probe with zero wait and recover when the host drains.
    g.captured_len = 0;
    t0 = g.now_ticks;
    cdc.writeln("");
    CHECK(g.now_ticks == t0 && g.captured_len == 0, "full CDC FIFO must drop empty lines immediately");
    g.tx_avail = 1024;
    cdc.writeln("");
    CHECK(g.captured_len == 1 && g.captured[0] == '\\n', "empty line must recover");
    g.tx_avail = 0;
    cdc.write("stall again");

    // 4. Host drains again -> automatic self-heal delivers full payload.
    g.tx_avail = 1024;
    g.captured_len = 0;
    cdc.writeln("recovered");
    CHECK(g.captured_len == 10, "self-healed CDC writeln must deliver 10 bytes");
    CHECK(std::memcmp(g.captured, "recovered\\n", 10) == 0, "payload must match");

    // 5. Unstalled flush(1000) when ringbuffer partially filled (tx_avail < BUFSIZE)
    // must clamp to configured TX timeout (20ms), NOT block 1000ms (#5681).
    g.tx_avail = 128; // < CFG_TUD_CDC_TX_BUFSIZE (512), host stopped draining
    t0 = g.now_ticks;
    CHECK(!cdc.flush(1000), "unstalled CDC flush on stopped host returns false");
    CHECK(g.now_ticks - t0 <= 20, "unstalled CDC flush(1000) must clamp to <= 20ms");

    return 0;
}
"""
    )

    exe_suffix = ".exe" if sys.platform == "win32" else ""
    exe = tmp_path / f"cdc_test{exe_suffix}"
    rc, out = _run_cmd(
        [
            compiler,
            "-std=c++17",
            "-DFL_ESP_USE_TINYUSB_CDC=1",
            "-DUSB_VID=0x303A",
            "-DUSB_PID=0x1001",
            "-DESP32=1",
            f"-I{tmp_path}",
            f"-I{SRC}",
            str(harness),
            "-o",
            str(exe),
        ],
        timeout=30,
    )
    assert rc == 0, out

    run_rc, run_out = _run_cmd([str(exe)], timeout=10)
    assert run_rc == 0, run_out
