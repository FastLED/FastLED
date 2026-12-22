"""Host compile+link+run tests for ESP32 USB-CDC TX timeout startup cap and config forwarding (#5679).

Compiles the real FastLED headers/implementations against tiny fake Arduino-ESP32
and ESP-IDF archives with `-ffunction-sections -fdata-sections -Wl,--gc-sections`
so we verify both:
  1. Runtime behavior across Arduino-ESP32 2.0.x, 3.3.x (lazy-Serial0 & USBCDC),
     4.0.0 (IDF 6), and native ESP-IDF USB-Serial-JTAG / TinyUSB CDC.
  2. Linker archive-extraction behavior: sketches that never use `Serial` do NOT
     extract `HWCDC` or `USBCDC` from the core archive.
"""

from __future__ import annotations

import shutil
import sys
from pathlib import Path
from typing import cast

import pytest
from running_process import RunningProcess


ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src"
EXE_SUFFIX = ".exe" if sys.platform == "win32" else ""


def _tool(name: str) -> str:
    found = shutil.which(name)
    if found is None:
        pytest.skip(f"{name} required for host link tests")
    return found


def _compiler() -> str:
    found = shutil.which("g++") or shutil.which("c++") or shutil.which("clang++")
    if found is None:
        pytest.skip("C++ compiler required for ESP32 USB-CDC TX timeout tests")
    return found


def _run(cmd: list[str], cwd: Path | None = None) -> tuple[int, str]:
    res = RunningProcess.run(
        cmd,
        cwd=cwd,
        check=False,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    return res.returncode, cast(str, res.stdout or "")


def _write_fake_arduino_sdk(
    sdk: Path,
    *,
    major: int,
    minor: int,
    patch: int,
    usb_mode: int,
    usb_cdc_on_boot: int,
    target: str = "ESP32C6",
) -> None:
    """Create minimal Arduino-ESP32 + ESP-IDF headers in `sdk`."""
    (sdk / "soc").mkdir(parents=True, exist_ok=True)
    (sdk / "freertos").mkdir(parents=True, exist_ok=True)
    (sdk / "esp_private").mkdir(parents=True, exist_ok=True)

    # Emulate ESP-IDF's ESP_SYSTEM_INIT_FN registry across all 3 SDK generations:
    #   - Arduino 3.1+ / 4.x (IDF 5.3+ / 6.x): 4-arg staged form returning esp_err_t
    #   - Arduino 3.0.x (IDF 5.1 / 5.2):       3-arg priority form returning esp_err_t
    #   - Arduino 2.0.x (IDF 4.4):             2-arg void form
    # Real ESP-IDF runs these in start_cpu0_default() AFTER __init_array global
    # constructors (including USBCDC USBSerial(0)) and BEFORE app_main().
    if (major, minor) >= (3, 1):
        idf_ver = (6, 0, 0) if major >= 4 else (5, 5, 0)
        startup_hdr = (
            "#pragma once\n"
            "typedef int esp_err_t;\n"
            "#define ESP_OK 0\n"
            "#define ESP_SYSTEM_INIT_STAGE_CORE 0\n"
            "#define ESP_SYSTEM_INIT_STAGE_SECONDARY 1\n"
            'extern "C" void fl_test_register_sys_init_fn(esp_err_t (*fn)(void), int stage);\n'
            "#define ESP_SYSTEM_INIT_FN(f, stage_, c, priority, ...) \\\n"
            "    static esp_err_t __esp_sys_init_fn_##f(void); \\\n"
            "    static struct __fl_reg_##f { \\\n"
            "        __fl_reg_##f() { fl_test_register_sys_init_fn(__esp_sys_init_fn_##f, ESP_SYSTEM_INIT_STAGE_##stage_); } \\\n"
            "    } __fl_reg_inst_##f; \\\n"
            "    static esp_err_t __esp_sys_init_fn_##f(void)\n"
        )
    elif major == 3 and minor == 0:
        idf_ver = (5, 1, 4)
        startup_hdr = (
            "#pragma once\n"
            "typedef int esp_err_t;\n"
            "#define ESP_OK 0\n"
            'extern "C" void fl_test_register_sys_init_fn(esp_err_t (*fn)(void), int stage);\n'
            "#define ESP_SYSTEM_INIT_FN(f, c, priority, ...) \\\n"
            "    static esp_err_t __esp_sys_init_fn_##f(void); \\\n"
            "    static struct __fl_reg_##f { \\\n"
            "        __fl_reg_##f() { fl_test_register_sys_init_fn(__esp_sys_init_fn_##f, 1); } \\\n"
            "    } __fl_reg_inst_##f; \\\n"
            "    static esp_err_t __esp_sys_init_fn_##f(void)\n"
        )
    else:
        idf_ver = (4, 4, 7)
        startup_hdr = (
            "#pragma once\n"
            'extern "C" void fl_test_register_sys_init_fn_v4(void (*fn)(void));\n'
            "#define ESP_SYSTEM_INIT_FN(f, c, ...) \\\n"
            "    static void __esp_sys_init_fn_##f(void); \\\n"
            "    static struct __fl_reg_##f { \\\n"
            "        __fl_reg_##f() { fl_test_register_sys_init_fn_v4(__esp_sys_init_fn_##f); } \\\n"
            "    } __fl_reg_inst_##f; \\\n"
            "    static void __esp_sys_init_fn_##f(void)\n"
        )
    (sdk / "esp_private/startup_internal.h").write_text(startup_hdr, encoding="utf-8")
    (sdk / "esp_idf_version.h").write_text(
        "#pragma once\n"
        "#define ESP_IDF_VERSION_VAL(ma, mi, pa) (((ma) << 16) | ((mi) << 8) | (pa))\n"
        f"#define ESP_IDF_VERSION_MAJOR {idf_ver[0]}\n"
        f"#define ESP_IDF_VERSION_MINOR {idf_ver[1]}\n"
        f"#define ESP_IDF_VERSION_PATCH {idf_ver[2]}\n"
        f"#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL({idf_ver[0]}, {idf_ver[1]}, {idf_ver[2]})\n",
        encoding="utf-8",
    )

    (sdk / "sdkconfig.h").write_text(
        f"#pragma once\n"
        f"#define CONFIG_IDF_TARGET_{target} 1\n"
        f"#define CONFIG_AUTOSTART_ARDUINO 1\n"
        f"#define CONFIG_TINYUSB_CDC_ENABLED {1 if usb_mode == 0 else 0}\n",
        encoding="utf-8",
    )
    (sdk / "esp_arduino_version.h").write_text(
        "#pragma once\n"
        "#define ESP_ARDUINO_VERSION_VAL(ma, mi, pa) (((ma) << 16) | ((mi) << 8) | (pa))\n"
        f"#define ESP_ARDUINO_VERSION ESP_ARDUINO_VERSION_VAL({major}, {minor}, {patch})\n",
        encoding="utf-8",
    )
    (sdk / "soc/soc_caps.h").write_text(
        "#pragma once\n"
        f"#define SOC_USB_SERIAL_JTAG_SUPPORTED {1 if usb_mode == 1 else 0}\n"
        f"#define SOC_USB_OTG_SUPPORTED {1 if usb_mode == 0 else 0}\n",
        encoding="utf-8",
    )
    (sdk / "soc/rtc.h").write_text("#pragma once\n", encoding="utf-8")
    (sdk / "soc/uart_pins.h").write_text(
        "#pragma once\n#define U0RXD_GPIO_NUM 20\n#define U0TXD_GPIO_NUM 21\n",
        encoding="utf-8",
    )
    (sdk / "esp32-hal.h").write_text(
        "#pragma once\n"
        "#include <soc/soc_caps.h>\n"
        "#define ARDUINO_RUNNING_CORE 0\n"
        "#define ARDUHAL_LOG_LEVEL 0\n"
        "#define ARDUHAL_LOG_LEVEL_DEBUG 4\n"
        "typedef void* TaskHandle_t;\n"
        'extern "C" {\n'
        "void delay(__UINT32_TYPE__ ms);\n"
        "__UINT64_TYPE__ millis(void);\n"
        "void xTaskCreateUniversal(void (*fn)(void*), const char* name, __UINT32_TYPE__ stack,\n"
        "                          void* param, int prio, TaskHandle_t* handle, int core);\n"
        "}\n",
        encoding="utf-8",
    )
    (sdk / "esp32-hal-uart.h").write_text("#pragma once\n", encoding="utf-8")
    (sdk / "chip-debug-report.h").write_text(
        "#pragma once\n"
        'extern "C" {\n'
        "void printBeforeSetupInfo(void);\n"
        "void printAfterSetupInfo(void);\n"
        "}\n",
        encoding="utf-8",
    )
    (sdk / "io_pin_remap.h").write_text("#pragma once\n", encoding="utf-8")
    (sdk / "esp_task_wdt.h").write_text(
        '#pragma once\nextern "C" void esp_task_wdt_reset(void);\n',
        encoding="utf-8",
    )
    (sdk / "freertos/FreeRTOS.h").write_text(
        "#pragma once\ntypedef void* TaskHandle_t;\n",
        encoding="utf-8",
    )
    (sdk / "freertos/task.h").write_text("#pragma once\n", encoding="utf-8")

    # Core HWCDC/USBCDC class declarations matching real Arduino-ESP32 ABI
    if major >= 3:
        hwcdc_global = "HWCDCSerial"
        usbcdc_global = "USBSerial"
        serial_macro = "HWCDCSerial" if usb_mode == 1 else "USBSerial"
    else:
        hwcdc_global = "Serial"
        usbcdc_global = "Serial"
        serial_macro = "Serial"

    (sdk / "HWCDC.h").write_text(
        "#pragma once\n"
        "class HWCDC {\n"
        "public:\n"
        "    void begin(unsigned long baud = 0);\n"
        "    int available();\n"
        "    __SIZE_TYPE__ setRxBufferSize(__SIZE_TYPE__);\n"
        "    __SIZE_TYPE__ setTxBufferSize(__SIZE_TYPE__);\n"
        "    void setTxTimeoutMs(__UINT32_TYPE__ timeout);\n"
        "    __UINT32_TYPE__ getTxTimeoutMsForTest() const;\n"
        "};\n"
        f"extern HWCDC {hwcdc_global};\n",
        encoding="utf-8",
    )
    (sdk / "USBCDC.h").write_text(
        "#pragma once\n"
        "class USBCDC {\n"
        "public:\n"
        "    explicit USBCDC(__UINT8_TYPE__ itf = 0);\n"
        "    void begin(unsigned long baud = 0);\n"
        "    __SIZE_TYPE__ setRxBufferSize(__SIZE_TYPE__);\n"
        "    __SIZE_TYPE__ setTxBufferSize(__SIZE_TYPE__);\n"
        "    void setTxTimeoutMs(__UINT32_TYPE__ timeout);\n"
        "    __UINT32_TYPE__ getTxTimeoutMsForTest() const { return tx_timeout_ms; }\n"
        "private:\n"
        "    __UINT32_TYPE__ tx_timeout_ms;\n"
        "};\n"
        f"extern USBCDC {usbcdc_global};\n",
        encoding="utf-8",
    )
    include_cdc = "#include <HWCDC.h>\n" if usb_mode == 1 else "#include <USBCDC.h>\n"
    if usb_cdc_on_boot:
        define_serial = (
            f"#define Serial {serial_macro}\n" if serial_macro != "Serial" else ""
        )
    else:
        define_serial = (
            "class HardwareSerial {\n"
            "public:\n"
            "    __SIZE_TYPE__ setRxBufferSize(__SIZE_TYPE__);\n"
            "    __SIZE_TYPE__ setTxBufferSize(__SIZE_TYPE__);\n"
            "};\n"
            "extern HardwareSerial Serial0;\n"
            "#define Serial Serial0\n"
        )
    (sdk / "Arduino.h").write_text(
        "#pragma once\n"
        "#include <esp32-hal.h>\n"
        f"{include_cdc}"
        f"{define_serial}"
        'extern "C" {\n'
        "void init(void);\n"
        "void initVariant(void);\n"
        "void initArduino(void);\n"
        "}\n",
        encoding="utf-8",
    )


def _build_and_run_arduino_case(
    tmp_path: Path,
    *,
    major: int,
    minor: int,
    patch: int,
    usb_mode: int,
    usb_cdc_on_boot: int,
    sketch_body: str,
    sketch_defines: list[str] | None = None,
    extra_flags: list[str] | None = None,
    extra_sketch_tus: list[str] | None = None,
    expect_cdc_linked: bool = True,
    expect_cap_symbol: bool | None = None,
) -> str:
    """Compile fake core archive + real FastLED startup files + sketch, then execute."""
    if sys.platform != "linux":
        pytest.skip("ELF weak-symbol archive tests require Linux ELF toolchain")
    compiler = _compiler()
    ar = _tool("ar")
    nm = _tool("nm")

    sdk = tmp_path / "sdk"
    _write_fake_arduino_sdk(
        sdk,
        major=major,
        minor=minor,
        patch=patch,
        usb_mode=usb_mode,
        usb_cdc_on_boot=usb_cdc_on_boot,
    )

    hwcdc_global = "HWCDCSerial" if major >= 3 else "Serial"
    usbcdc_global = "USBSerial" if major >= 3 else "Serial"

    # Separate archive members matching Arduino-ESP32 libFrameworkArduino.a
    (tmp_path / "hwcdc_core.cpp").write_text(
        "#include <HWCDC.h>\n"
        "static __UINT32_TYPE__ tx_timeout_ms = 100;\n"
        "void HWCDC::begin(unsigned long) {}\n"
        "int HWCDC::available() { return 0; }\n"
        "void HWCDC::setTxTimeoutMs(__UINT32_TYPE__ timeout) { tx_timeout_ms = timeout; }\n"
        "__UINT32_TYPE__ HWCDC::getTxTimeoutMsForTest() const { return tx_timeout_ms; }\n"
        f"HWCDC {hwcdc_global};\n",
        encoding="utf-8",
    )
    (tmp_path / "usbcdc_core.cpp").write_text(
        "#include <USBCDC.h>\n"
        "USBCDC::USBCDC(__UINT8_TYPE__) : tx_timeout_ms(250) {}\n"
        "void USBCDC::begin(unsigned long) {}\n"
        "void USBCDC::setTxTimeoutMs(__UINT32_TYPE__ timeout) { tx_timeout_ms = timeout; }\n"
        f"USBCDC {usbcdc_global}(0);\n",
        encoding="utf-8",
    )
    (tmp_path / "misc_core.cpp").write_text(
        "#include <esp32-hal.h>\n"
        "#include <chip-debug-report.h>\n"
        "#include <esp_task_wdt.h>\n"
        "static int (*g_sys_init_v5[8])(void);\n"
        "static int g_sys_init_v5_count = 0;\n"
        "static void (*g_sys_init_v4[8])(void);\n"
        "static int g_sys_init_v4_count = 0;\n"
        'extern "C" {\n'
        "void fl_test_register_sys_init_fn(int (*fn)(void), int stage) {\n"
        "    if (stage == 1 && g_sys_init_v5_count < 8) {\n"
        "        g_sys_init_v5[g_sys_init_v5_count++] = fn;\n"
        "    }\n"
        "}\n"
        "void fl_test_register_sys_init_fn_v4(void (*fn)(void)) {\n"
        "    if (g_sys_init_v4_count < 8) {\n"
        "        g_sys_init_v4[g_sys_init_v4_count++] = fn;\n"
        "    }\n"
        "}\n"
        "void fl_test_run_sys_init_fns(void) {\n"
        "    for (int i = 0; i < g_sys_init_v5_count; ++i) { g_sys_init_v5[i](); }\n"
        "    for (int i = 0; i < g_sys_init_v4_count; ++i) { g_sys_init_v4[i](); }\n"
        "}\n"
        "void init(void) __attribute__((weak));\n"
        "void init(void) {}\n"
        "void initVariant(void) __attribute__((weak));\n"
        "void initVariant(void) {}\n"
        "void initArduino(void) { init(); initVariant(); }\n"
        "void delay(__UINT32_TYPE__) {}\n"
        "__UINT64_TYPE__ millis(void) { return 0; }\n"
        "void printBeforeSetupInfo(void) {}\n"
        "void printAfterSetupInfo(void) {}\n"
        "void esp_task_wdt_reset(void) {}\n"
        "void xTaskCreateUniversal(void (*fn)(void*), const char*, __UINT32_TYPE__,\n"
        "                          void* param, int, TaskHandle_t*, int) {\n"
        "    fn(param);\n"
        "}\n"
        "}\n",
        encoding="utf-8",
    )
    # Stock core main.cpp: runs when sketch weak app_main is NOT active.
    (tmp_path / "stock_main.cpp").write_text(
        "#include <Arduino.h>\n"
        "void setup(void);\n"
        "void loop(void);\n"
        'extern "C" void app_main(void) {\n'
        "#if ARDUINO_USB_CDC_ON_BOOT && !ARDUINO_USB_MODE\n"
        "    Serial.begin();\n"
        "#endif\n"
        "    initArduino();\n"
        "    setup();\n"
        "    loop();\n"
        "}\n",
        encoding="utf-8",
    )
    # FastLED library unity TU containing esp32_lazy_serial0_main.cpp.hpp
    (tmp_path / "fastled_lib.cpp").write_text(
        "#define FL_BUILDING_FASTLED_LIBRARY 1\n"
        '#include "platforms/esp/32/esp32_lazy_serial0_main.h"\n'
        '#include "platforms/esp/32/esp32_usb_cdc_tx_timeout.h"\n'
        '#include "platforms/arduino/esp32_lazy_serial0_main.cpp.hpp"\n',
        encoding="utf-8",
    )
    # Sketch TU + C entry main() driving app_main()
    define_lines = "\n".join(sketch_defines or [])
    (tmp_path / "sketch.cpp").write_text(
        f"{define_lines}\n"
        'extern "C" int printf(const char*, ...);\n'
        'extern "C" void exit(int);\n'
        "#include <Arduino.h>\n"
        '#include "platforms/esp/32/esp32_lazy_serial0_main.h"\n'
        '#include "platforms/esp/32/esp32_usb_cdc_tx_timeout.h"\n'
        '#include "fl/system/serial_config.h"\n'
        f"{sketch_body}\n"
        'extern "C" void fl_test_run_sys_init_fns(void);\n'
        # The lazy header already defines app_main with FL_NO_EXCEPT.
        "#if !FL_ESP32_ARDUINO_LAZY_SERIAL0\n"
        'extern "C" void app_main(void);\n'
        "#endif\n"
        "int main(void) {\n"
        "    fl_test_run_sys_init_fns();\n"
        "    app_main();\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )

    common = [
        "-std=c++11",
        "-fexceptions",
        "-ffunction-sections",
        "-fdata-sections",
        "-DARDUINO=10819",
        "-DARDUINO_ARCH_ESP32=1",
        "-DESP32=1",
        f"-DARDUINO_USB_MODE={usb_mode}",
        f"-DARDUINO_USB_CDC_ON_BOOT={usb_cdc_on_boot}",
        f"-I{sdk}",
        f"-I{SRC}",
        *(extra_flags or []),
    ]

    core_objs: list[str] = []
    for name in (
        "hwcdc_core.cpp",
        "usbcdc_core.cpp",
        "misc_core.cpp",
        "stock_main.cpp",
    ):
        if name == "hwcdc_core.cpp" and usb_mode == 0:
            continue
        if name == "usbcdc_core.cpp" and usb_mode == 1:
            continue
        obj = tmp_path / f"{name}.o"
        rc, out = _run([compiler, *common, "-c", str(tmp_path / name), "-o", str(obj)])
        assert rc == 0, f"compile {name} failed:\n{out}"
        core_objs.append(str(obj))

    core_a = tmp_path / "libcore.a"
    rc, out = _run([ar, "rcs", str(core_a), *core_objs])
    assert rc == 0, out

    lib_obj = tmp_path / "fastled_lib.o"
    rc, out = _run(
        [compiler, *common, "-c", str(tmp_path / "fastled_lib.cpp"), "-o", str(lib_obj)]
    )
    assert rc == 0, f"compile fastled_lib.cpp failed:\n{out}"
    fastled_a = tmp_path / "libfastled.a"
    rc, out = _run([ar, "rcs", str(fastled_a), str(lib_obj)])
    assert rc == 0, out

    sketch_obj = tmp_path / "sketch.o"
    rc, out = _run(
        [compiler, *common, "-c", str(tmp_path / "sketch.cpp"), "-o", str(sketch_obj)]
    )
    assert rc == 0, f"compile sketch.cpp failed:\n{out}"

    sketch_objs = [str(sketch_obj)]
    for idx, tu_code in enumerate(extra_sketch_tus or []):
        tu_src = tmp_path / f"extra_tu_{idx}.cpp"
        tu_src.write_text(tu_code, encoding="utf-8")
        tu_obj = tmp_path / f"extra_tu_{idx}.o"
        rc, out = _run([compiler, *common, "-c", str(tu_src), "-o", str(tu_obj)])
        assert rc == 0, f"compile extra_tu_{idx}.cpp failed:\n{out}"
        sketch_objs.append(str(tu_obj))

    exe = tmp_path / f"test_bin{EXE_SUFFIX}"
    rc, out = _run(
        [
            compiler,
            "-Wl,--gc-sections",
            *sketch_objs,
            str(core_a),
            str(fastled_a),
            str(core_a),
            "-o",
            str(exe),
        ]
    )
    assert rc == 0, f"link failed:\n{out}"

    rc, nm_out = _run([nm, "--defined-only", str(exe)])
    assert rc == 0, nm_out
    cdc_symbol = "setTxTimeoutMs"
    is_linked = cdc_symbol in nm_out
    assert is_linked is expect_cdc_linked, (
        f"expected CDC linked={expect_cdc_linked}, got {is_linked}\n"
        + "\n".join(
            line for line in nm_out.splitlines() if "CDC" in line or "Serial" in line
        )
    )
    if expect_cap_symbol is not None:
        has_cap = "fl_esp32_arduino_cap_usb_cdc_tx_timeout" in nm_out
        assert has_cap is expect_cap_symbol, (
            f"expected cap symbol={expect_cap_symbol}, got {has_cap}"
        )

    rc, run_out = _run([str(exe)])
    assert rc == 0, f"binary failed (rc={rc}):\n{run_out}"
    return run_out


def test_lazy_serial0_hwcdc_auto_caps_before_setup(tmp_path: Path) -> None:
    """Arduino-ESP32 3.3.11 + HWCDC: raw Serial.begin() gets 20 ms cap before setup()."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=3,
        minor=3,
        patch=11,
        usb_mode=1,
        usb_cdc_on_boot=1,
        sketch_body="""
void setup() {
    printf("before_begin=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
    Serial.begin(115200);
    printf("after_begin=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
    fl::serial_set_tx_timeout_ms(0);
    printf("after_zero=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
    fl::serial_set_tx_timeout_ms(100);
    printf("after_hundred=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    lines = out.splitlines()
    assert "before_begin=20" in lines, out
    assert "after_begin=20" in lines, out
    assert "after_zero=0" in lines, out
    assert "after_hundred=100" in lines, out


def test_lazy_serial0_macro_override_in_sketch(tmp_path: Path) -> None:
    """Sketch-level FL_ESP32_USB_CDC_TX_TIMEOUT_MS=0 overrides the 20 ms default."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=3,
        minor=3,
        patch=11,
        usb_mode=1,
        usb_cdc_on_boot=1,
        sketch_defines=["#define FL_ESP32_USB_CDC_TX_TIMEOUT_MS 0"],
        sketch_body="""
void setup() {
    Serial.begin(115200);
    printf("timeout=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    assert "timeout=0" in out.splitlines(), out


def test_lazy_serial0_blink_does_not_link_hwcdc(tmp_path: Path) -> None:
    """Sketch not using Serial must NOT extract HWCDC from libcore.a."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=3,
        minor=3,
        patch=11,
        usb_mode=1,
        usb_cdc_on_boot=1,
        sketch_body="""
void setup() { printf("blink_ok=1\\n"); }
void loop() { exit(0); }
""",
        expect_cdc_linked=False,
    )
    assert "blink_ok=1" in out.splitlines(), out


def test_usbcdc_outside_lazy_serial0_auto_caps_before_setup(tmp_path: Path) -> None:
    """ESP32-S2/S3 USBCDC (ARDUINO_USB_MODE=0): caps 250 ms -> 20 ms after USBSerial(0) ctor."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=3,
        minor=3,
        patch=11,
        usb_mode=0,
        usb_cdc_on_boot=1,
        sketch_body="""
void setup() {
    printf("before_begin=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
    Serial.begin(115200);
    printf("after_begin=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
    fl::serial_set_tx_timeout_ms(0);
    printf("after_zero=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    lines = out.splitlines()
    assert "before_begin=20" in lines, out
    assert "after_begin=20" in lines, out
    assert "after_zero=0" in lines, out


def test_arduino_4_0_hwcdc_auto_caps_and_stays_lazy_on_blink(tmp_path: Path) -> None:
    """Arduino-ESP32 4.0.0 (IDF 6): auto-caps when Serial used; zero HWCDC extraction on Blink."""
    serial_dir = tmp_path / "serial"
    serial_dir.mkdir()
    out = _build_and_run_arduino_case(
        serial_dir,
        major=4,
        minor=0,
        patch=0,
        usb_mode=1,
        usb_cdc_on_boot=1,
        sketch_body="""
void setup() {
    Serial.begin(115200);
    printf("idf6_timeout=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    assert "idf6_timeout=20" in out.splitlines(), out

    blink_dir = tmp_path / "blink"
    blink_dir.mkdir()
    out_blink = _build_and_run_arduino_case(
        blink_dir,
        major=4,
        minor=0,
        patch=0,
        usb_mode=1,
        usb_cdc_on_boot=1,
        sketch_body="""
void setup() { printf("idf6_blink=1\\n"); }
void loop() { exit(0); }
""",
        expect_cdc_linked=False,
    )
    assert "idf6_blink=1" in out_blink.splitlines(), out_blink


@pytest.mark.parametrize("usb_mode", [1, 0])
def test_arduino_3_0_idf51_startup_fn_auto_caps(tmp_path: Path, usb_mode: int) -> None:
    """Arduino-ESP32 3.0.7 (IDF 5.1): 3-arg prioritized ESP_SYSTEM_INIT_FN caps HWCDC & USBCDC."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=3,
        minor=0,
        patch=7,
        usb_mode=usb_mode,
        usb_cdc_on_boot=1,
        sketch_body="""
void setup() {
    Serial.begin(115200);
    printf("idf51_timeout=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    assert "idf51_timeout=20" in out.splitlines(), out


@pytest.mark.parametrize("usb_mode", [1, 0])
def test_arduino_2_0_legacy_serial_auto_caps(tmp_path: Path, usb_mode: int) -> None:
    """Arduino-ESP32 2.0.17 (IDF 4.4): caps legacy `Serial` for both HWCDC and USBCDC."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=2,
        minor=0,
        patch=17,
        usb_mode=usb_mode,
        usb_cdc_on_boot=1,
        sketch_body="""
void setup() {
    Serial.begin(115200);
    printf("idf4_timeout=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    assert "idf4_timeout=20" in out.splitlines(), out


def test_stock_arduino_main_opt_out_still_caps_via_init(tmp_path: Path) -> None:
    """FL_ESP32_STOCK_ARDUINO_MAIN=1 on 3.3.11 + HWCDC falls back to weak init()."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=3,
        minor=3,
        patch=11,
        usb_mode=1,
        usb_cdc_on_boot=1,
        extra_flags=["-DFL_ESP32_STOCK_ARDUINO_MAIN=1"],
        sketch_body="""
void setup() {
    Serial.begin(115200);
    printf("stock_timeout=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    assert "stock_timeout=20" in out.splitlines(), out


def test_same_tu_user_init_compiles_and_runs_alongside_auto_cap(tmp_path: Path) -> None:
    """A sketch defining its own init() in the same TU compiles with NO opt-out macro and still gets the 20 ms cap."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=4,
        minor=0,
        patch=0,
        usb_mode=1,
        usb_cdc_on_boot=1,
        sketch_body="""
extern "C" void init(void) {
    printf("user_init_ran=1\\n");
}
void setup() {
    Serial.begin(115200);
    printf("timeout=%u\\n", (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    lines = out.splitlines()
    assert "user_init_ran=1" in lines, out
    assert "timeout=20" in lines, out


def test_multi_tu_sketch_links_without_duplicate_weak_symbols(tmp_path: Path) -> None:
    """Two sketch TUs including esp32_usb_cdc_tx_timeout.h link cleanly without ODR errors."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=4,
        minor=0,
        patch=0,
        usb_mode=1,
        usb_cdc_on_boot=1,
        extra_sketch_tus=[
            """
#include <Arduino.h>
#include "platforms/esp/32/esp32_lazy_serial0_main.h"
#include "platforms/esp/32/esp32_usb_cdc_tx_timeout.h"
int helper_tu_value() { return 42; }
"""
        ],
        sketch_body="""
int helper_tu_value();
void setup() {
    Serial.begin(115200);
    printf("multi_tu=%d timeout=%u\\n", helper_tu_value(),
           (unsigned)Serial.getTxTimeoutMsForTest());
}
void loop() { exit(0); }
""",
        expect_cdc_linked=True,
    )
    assert "multi_tu=42 timeout=20" in out.splitlines(), out


def test_cdc_off_boot_emits_zero_cap_hooks(tmp_path: Path) -> None:
    """ARDUINO_USB_CDC_ON_BOOT=0 must emit neither CDC symbols nor cap hook."""
    out = _build_and_run_arduino_case(
        tmp_path,
        major=3,
        minor=3,
        patch=11,
        usb_mode=1,
        usb_cdc_on_boot=0,
        sketch_body="""
void setup() { printf("cdc_off_ok=1\\n"); }
void loop() { exit(0); }
""",
        expect_cdc_linked=False,
        expect_cap_symbol=False,
    )
    assert "cdc_off_ok=1" in out.splitlines(), out


@pytest.mark.parametrize(
    "backend_flag",
    [
        "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",
        "-DFL_ESP_USE_TINYUSB_CDC=1",
    ],
)
def test_serial_set_tx_timeout_ms_forwards_to_native_esp32_usb_console(
    tmp_path: Path, backend_flag: str
) -> None:
    """fl::serial_set_tx_timeout_ms() configures native UsbSerialJtagEsp32 / UsbCdcEsp32."""
    compiler = _compiler()
    sdk = tmp_path / "sdk"
    (sdk / "driver").mkdir(parents=True, exist_ok=True)
    (sdk / "freertos").mkdir(parents=True, exist_ok=True)
    (sdk / "fl/log").mkdir(parents=True, exist_ok=True)
    (sdk / "fl/log/log.h").write_text(
        "#pragma once\n#define FL_PRINT(x) ((void)0)\n", encoding="utf-8"
    )
    (sdk / "sdkconfig.h").write_text(
        "#define CONFIG_IDF_TARGET_ESP32S3 1\n", encoding="utf-8"
    )
    (sdk / "esp_idf_version.h").write_text(
        "#define ESP_IDF_VERSION_VAL(ma, mi, pa) (((ma) << 16) | ((mi) << 8) | (pa))\n"
        "#define ESP_IDF_VERSION_MAJOR 5\n"
        "#define ESP_IDF_VERSION_MINOR 5\n"
        "#define ESP_IDF_VERSION_PATCH 0\n"
        "#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(5, 5, 0)\n",
        encoding="utf-8",
    )
    (sdk / "driver/usb_serial_jtag.h").write_text("#pragma once\n", encoding="utf-8")
    (sdk / "freertos/FreeRTOS.h").write_text(
        "#pragma once\ntypedef void* TaskHandle_t;\ntypedef unsigned int TickType_t;\n"
        "#define portMAX_DELAY 0xffffffffu\n",
        encoding="utf-8",
    )
    (sdk / "freertos/task.h").write_text(
        "#pragma once\n"
        "#define taskSCHEDULER_RUNNING 2\n"
        "inline void vTaskDelay(unsigned int) {}\n"
        "inline TaskHandle_t xTaskGetCurrentTaskHandle(void) { return nullptr; }\n"
        "inline int xTaskGetSchedulerState(void) { return taskSCHEDULER_RUNNING; }\n",
        encoding="utf-8",
    )
    (sdk / "freertos/semphr.h").write_text(
        "#pragma once\n#include <freertos/FreeRTOS.h>\n"
        "typedef void* SemaphoreHandle_t;\n"
        "typedef struct { int dummy; } StaticSemaphore_t;\n"
        "inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return nullptr; }\n"
        "inline void vSemaphoreDelete(SemaphoreHandle_t) {}\n"
        "inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* s) { return s; }\n"
        "inline int xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return 1; }\n"
        "inline int xSemaphoreGive(SemaphoreHandle_t) { return 1; }\n",
        encoding="utf-8",
    )

    harness = tmp_path / "native_timeout_test.cpp"
    harness.write_text(
        """
extern "C" int printf(const char*, ...);
#include "platforms/esp/32/io_esp_idf.hpp"
#include "fl/system/serial_config.h"

namespace fl {
namespace libc_impl {
size_t strlen(const char*) FL_NO_EXCEPT { return 0; }
void* memcpy(void* d, const void*, size_t) FL_NO_EXCEPT { return d; }
}
memory_resource* default_memory_resource() FL_NO_EXCEPT { return nullptr; }
vector_basic::~vector_basic() = default;
void vector_basic::resize_impl(fl::size) FL_NO_EXCEPT {}
namespace detail {
size_t tryConsoleWrite(const u8*, size_t) FL_NO_EXCEPT { return static_cast<size_t>(-1); }
}
void println(const char*) FL_NO_EXCEPT {}
void print(const char*) FL_NO_EXCEPT {}

// Minimal stubs for the selected native driver class so we exercise the real
// EspIO + io_esp_idf.hpp + fl::serial_set_tx_timeout_ms() forwarding path.
UsbSerialJtagEsp32::UsbSerialJtagEsp32(const UsbSerialJtagConfig& cfg) FL_NO_EXCEPT
    : mConfig(cfg), mBuffered(true), mInstalledDriver(false), mHasPeek(false),
      mPeekByte(0), mInitOutcome(InitOutcome::kInstalledOk), mInitError(0),
      mRxCacheRead(0), mRxCacheCount(0), mTxState(cfg.txTimeoutMs) {}
UsbSerialJtagEsp32::~UsbSerialJtagEsp32() = default;
void UsbSerialJtagEsp32::write(const char*) FL_NO_EXCEPT {}
size_t UsbSerialJtagEsp32::write(const u8*, size_t n) FL_NO_EXCEPT { return n; }
void UsbSerialJtagEsp32::writeln(const char*) FL_NO_EXCEPT {}
int UsbSerialJtagEsp32::available() FL_NO_EXCEPT { return 0; }
int UsbSerialJtagEsp32::read() FL_NO_EXCEPT { return -1; }
bool UsbSerialJtagEsp32::flush(u32) FL_NO_EXCEPT { return true; }
bool UsbSerialJtagEsp32::isConnected() const FL_NO_EXCEPT { return true; }

UsbCdcEsp32::UsbCdcEsp32() FL_NO_EXCEPT : mTxMutex(nullptr), mInitialized(true) {}
int UsbCdcEsp32::available() FL_NO_EXCEPT { return 0; }
int UsbCdcEsp32::peek() FL_NO_EXCEPT { return -1; }
int UsbCdcEsp32::read() FL_NO_EXCEPT { return -1; }
size_t UsbCdcEsp32::write(const u8*, size_t n) FL_NO_EXCEPT { return n; }
void UsbCdcEsp32::write(const char*) FL_NO_EXCEPT {}
void UsbCdcEsp32::writeln(const char*) FL_NO_EXCEPT {}
bool UsbCdcEsp32::flush(u32) FL_NO_EXCEPT { return true; }
bool UsbCdcEsp32::isConnected() const FL_NO_EXCEPT { return true; }

UartEsp32::UartEsp32() FL_NO_EXCEPT : mPortInt(0), mBuffered(true), mEventQueue(nullptr) {}
UartEsp32::~UartEsp32() = default;
size_t UartEsp32::write(const u8*, size_t n) FL_NO_EXCEPT { return n; }
int UartEsp32::available() FL_NO_EXCEPT { return 0; }
int UartEsp32::read() FL_NO_EXCEPT { return -1; }
bool UartEsp32::flush(u32) FL_NO_EXCEPT { return true; }
bool UartEsp32::setBaudRate(u32) FL_NO_EXCEPT { return true; }
size_t UartEsp32::writeRom(const u8*, size_t n) FL_NO_EXCEPT { return n; }
void UartEsp32::waitRomIdle() FL_NO_EXCEPT {}
}  // namespace fl

int main() {
    auto& io = fl::platforms::EspIO::instance();
#if FL_ESP_IO_USE_TINYUSB_CDC
    auto& drv = io.getUsbCdc();
#else
    auto& drv = io.getUsbSerialJtag();
#endif
    printf("initial=%u\\n", static_cast<unsigned>(drv.txTimeoutMs()));
    fl::serial_set_tx_timeout_ms(0);
    printf("zero=%u\\n", static_cast<unsigned>(drv.txTimeoutMs()));
    fl::serial_set_tx_timeout_ms(100);
    printf("hundred=%u\\n", static_cast<unsigned>(drv.txTimeoutMs()));
    return 0;
}
""",
        encoding="utf-8",
    )
    exe = tmp_path / f"native_timeout{EXE_SUFFIX}"
    rc, out = _run(
        [
            compiler,
            "-std=c++11",
            "-DESP32=1",
            "-DARDUINO_USB_CDC_ON_BOOT=0",
            backend_flag,
            f"-I{sdk}",
            f"-I{SRC}",
            str(harness),
            "-o",
            str(exe),
        ]
    )
    assert rc == 0, f"compile failed:\n{out}"
    rc, run_out = _run([str(exe)])
    assert rc == 0, f"run failed:\n{run_out}"
    lines = run_out.splitlines()
    assert "initial=20" in lines, run_out
    assert "zero=0" in lines, run_out
    assert "hundred=100" in lines, run_out


def test_serial_set_tx_timeout_ms_uart0_is_noop_without_constructing_espio(
    tmp_path: Path,
) -> None:
    """UART0 builds must not construct EspIO or link UART driver on serial_set_tx_timeout_ms()."""
    compiler = _compiler()
    sdk = tmp_path / "sdk"
    (sdk / "freertos").mkdir(parents=True, exist_ok=True)
    (sdk / "fl/log").mkdir(parents=True, exist_ok=True)
    (sdk / "fl/log/log.h").write_text(
        "#pragma once\n#define FL_PRINT(x) ((void)0)\n", encoding="utf-8"
    )
    (sdk / "sdkconfig.h").write_text(
        "#define CONFIG_IDF_TARGET_ESP32S3 1\n", encoding="utf-8"
    )
    (sdk / "esp_idf_version.h").write_text(
        "#define ESP_IDF_VERSION_VAL(ma, mi, pa) (((ma) << 16) | ((mi) << 8) | (pa))\n"
        "#define ESP_IDF_VERSION_MAJOR 5\n"
        "#define ESP_IDF_VERSION_MINOR 5\n"
        "#define ESP_IDF_VERSION_PATCH 0\n"
        "#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(5, 5, 0)\n",
        encoding="utf-8",
    )
    (sdk / "freertos/FreeRTOS.h").write_text(
        "#pragma once\ntypedef void* TaskHandle_t;\ntypedef unsigned int TickType_t;\n"
        "#define portMAX_DELAY 0xffffffffu\n",
        encoding="utf-8",
    )
    (sdk / "freertos/task.h").write_text(
        "#pragma once\n"
        "#define taskSCHEDULER_RUNNING 2\n"
        "inline void vTaskDelay(unsigned int) {}\n"
        "inline TaskHandle_t xTaskGetCurrentTaskHandle(void) { return nullptr; }\n"
        "inline int xTaskGetSchedulerState(void) { return taskSCHEDULER_RUNNING; }\n",
        encoding="utf-8",
    )
    (sdk / "freertos/semphr.h").write_text(
        "#pragma once\n#include <freertos/FreeRTOS.h>\n"
        "typedef void* SemaphoreHandle_t;\n"
        "typedef struct { int dummy; } StaticSemaphore_t;\n"
        "inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return nullptr; }\n"
        "inline void vSemaphoreDelete(SemaphoreHandle_t) {}\n"
        "inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* s) { return s; }\n"
        "inline int xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return 1; }\n"
        "inline int xSemaphoreGive(SemaphoreHandle_t) { return 1; }\n",
        encoding="utf-8",
    )

    harness = tmp_path / "uart_noop_test.cpp"
    harness.write_text(
        """
extern "C" int printf(const char*, ...);
#include "platforms/esp/32/io_esp_idf.hpp"
#include "fl/system/serial_config.h"

static int gUartConstructed = 0;

namespace fl {
namespace libc_impl {
size_t strlen(const char*) FL_NO_EXCEPT { return 0; }
void* memcpy(void* d, const void*, size_t) FL_NO_EXCEPT { return d; }
}
memory_resource* default_memory_resource() FL_NO_EXCEPT { return nullptr; }
vector_basic::~vector_basic() = default;
void vector_basic::resize_impl(fl::size) FL_NO_EXCEPT {}
namespace detail {
size_t tryConsoleWrite(const u8*, size_t) FL_NO_EXCEPT { return static_cast<size_t>(-1); }
}
UartEsp32::UartEsp32() FL_NO_EXCEPT : mPortInt(0), mBuffered(true), mEventQueue(nullptr) {
    ++gUartConstructed;
}
UartEsp32::~UartEsp32() = default;
size_t UartEsp32::write(const u8*, size_t n) FL_NO_EXCEPT { return n; }
int UartEsp32::available() FL_NO_EXCEPT { return 0; }
int UartEsp32::read() FL_NO_EXCEPT { return -1; }
bool UartEsp32::flush(u32) FL_NO_EXCEPT { return true; }
bool UartEsp32::setBaudRate(u32) FL_NO_EXCEPT { return true; }
size_t UartEsp32::writeRom(const u8*, size_t n) FL_NO_EXCEPT { return n; }
void UartEsp32::waitRomIdle() FL_NO_EXCEPT {}
}  // namespace fl

int main() {
    fl::serial_set_tx_timeout_ms(0);
    fl::serial_set_tx_timeout_ms(100);
    printf("uart_constructed=%d\\n", gUartConstructed);
    return 0;
}
""",
        encoding="utf-8",
    )
    exe = tmp_path / f"uart_noop{EXE_SUFFIX}"
    rc, out = _run(
        [
            compiler,
            "-std=c++11",
            "-DESP32=1",
            "-DARDUINO_USB_CDC_ON_BOOT=0",
            f"-I{sdk}",
            f"-I{SRC}",
            str(harness),
            "-o",
            str(exe),
        ]
    )
    assert rc == 0, f"compile failed:\n{out}"
    rc, run_out = _run([str(exe)])
    assert rc == 0, f"run failed:\n{run_out}"
    assert "uart_constructed=0" in run_out.splitlines(), run_out
