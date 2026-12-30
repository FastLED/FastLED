from typing import cast

import pytest
import yaml

from ci.boards import _BOARD_MAP
from ci.changed_targets import (
    COMMON,
    PLATFORMS,
    SHARED_BOARD,
    affected,
    affects_platform,
    boards_for,
    classify,
)
from ci.release_gate import WORKFLOWS
from ci.util.json_types import (
    JsonValue,
    as_object,
    get_object,
    get_str,
    get_str_list,
)


ROOT = WORKFLOWS.parent.parent


@pytest.mark.parametrize(
    ("paths", "boards"),
    [
        # One platform directory builds its own board and nothing else.
        (["src/platforms/esp/32/drivers/rmt/rmt_5/channel.cpp.hpp"], ["esp32s3"]),
        (["src/platforms/esp/32/drivers/parlio/channel.h"], ["esp32c6"]),
        (["src/platforms/esp/32/drivers/i2s_spi/i2s.h"], ["esp32dev"]),
        # These compile to nothing on the ESP32-S3 (#5802).
        (["src/platforms/esp/32/interrupts/riscv.cpp.hpp"], ["esp32c6"]),
        (["src/platforms/esp/32/simd_riscv.hpp"], ["esp32c6"]),
        (["src/platforms/esp/32/isr_esp32_idf3.hpp"], ["esp32dev_idf33"]),
        (["src/platforms/esp/32/isr_esp32_idf4.hpp"], ["esp32dev_idf44"]),
        (["src/platforms/esp/32/isr_esp32_idf5.hpp"], ["esp32s3"]),
        (
            ["src/platforms/esp/32/drivers/rmt/rmt_4/rmt4_async_driver.h"],
            ["esp32dev_idf44"],
        ),
        (["src/platforms/esp/32/drivers/rmt/rmt_5/idf5_clockless.h"], ["esp32s3"]),
        (
            ["src/platforms/esp/32/drivers/lcd_cam/lcd_rgb_peripheral_esp.h"],
            ["esp32p4"],
        ),
        (["src/platforms/avr/fastpin_avr.h"], ["uno"]),
        (["src/platforms/avr/attiny/math/scale8.h"], ["attiny85"]),
        (["src/platforms/arm/nrf52/clock.h"], ["nrf52840_dk"]),
        # Two platforms build two boards, without the shared one.
        (
            ["src/platforms/esp/8266/io.h", "src/platforms/arm/rp/rp2040/pin.h"],
            ["esp8266", "rp2040"],
        ),
        # Shared code builds one board, whatever its size.
        (["src/fl/math/math.h"], [SHARED_BOARD]),
        (["src/FastLED.h", "src/fl/a.h", "src/third_party/x/y.h"], [SHARED_BOARD]),
        (["src/platforms/shared/spi_pixel_writer.h"], [SHARED_BOARD]),
        (["src/platforms/fastpin.h"], [SHARED_BOARD]),
        (["src/platforms/arm/common/m0clockless.h"], [SHARED_BOARD]),
        (["src/platforms/arm/fastpin_arm.h"], [SHARED_BOARD]),
        (["examples/Blink/Blink.ino"], [SHARED_BOARD]),
        (["src/CMakeLists.txt"], [SHARED_BOARD]),
        (["platformio.ini"], [SHARED_BOARD]),
        # A mix builds the platform's board and the shared one.
        (
            ["src/fl/math/math.h", "src/platforms/esp/32/io.h", "docs/CI_MODES.md"],
            ["esp32s3", SHARED_BOARD],
        ),
        # A path the table does not know is shared code, never nothing.
        (["src/platforms/newchip/io.h"], [SHARED_BOARD]),
        (["src/platforms/arm/kinetis/clock.h"], [SHARED_BOARD]),
        (["src/new_top_level.cpp"], [SHARED_BOARD]),
        # Docs, tests, CI, agent files and host-only code build no firmware.
        (["docs/CI_MODES.md", "README.md", "src/platforms/esp/32/README.md"], []),
        (["ci/native_ci.py", ".github/workflows/build_uno.yml", "AGENTS.md"], []),
        (["tests/unit/fl/math.cpp"], []),
        (["src/platforms/wasm/js.h", "src/platforms/stub/io.h"], []),
        ([], []),
    ],
)
def test_boards_for_a_change(paths: list[str], boards: list[str]) -> None:
    assert boards_for(paths) == boards


def test_a_deleted_file_builds_like_an_edited_one() -> None:
    # The table reads paths only, so the file need not exist any more.
    path = "src/platforms/esp/32/this_file_was_deleted.h"
    assert not (ROOT / path).exists()
    assert boards_for([path]) == ["esp32s3"]


def test_every_row_names_a_real_directory_and_a_known_board() -> None:
    for directory, platform in PLATFORMS.items():
        assert (ROOT / "src" / "platforms" / directory).is_dir(), directory
        assert platform.boards, directory
        assert set(platform.boards) <= set(_BOARD_MAP), directory
    assert SHARED_BOARD in _BOARD_MAP


def test_one_required_job_builds_the_boards_for_every_trigger() -> None:
    text = (WORKFLOWS / "ci-labels.yml").read_text(encoding="utf-8")
    data = as_object(cast(JsonValue, yaml.load(text, Loader=yaml.BaseLoader)))
    assert {"pull_request", "merge_group", "push"} <= set(get_object(data, "on"))
    jobs = get_object(data, "jobs")
    boards = get_object(jobs, "boards")
    assert get_str(boards, "needs") == "validate"
    assert get_str(boards, "uses") == "./.github/workflows/build_template.yml"
    # A failing board fails the required check; a skipped one does not hang it.
    summary = get_object(jobs, "ci-summary")
    assert "boards" in get_str_list(summary, "needs")
    assert get_str(summary, "name") == "CI summary"
    assert "always()" in get_str(summary, "if")


def test_platform_directories_select_their_family() -> None:
    assert classify("src/platforms/esp/8266/fastpin_esp8266.h") == "esp8266"
    assert classify("src/platforms/esp/32/rmt/rmt_5.h") == "esp32"
    assert classify("src/platforms/avr/fastpin_avr.h") == "avr"
    assert classify("src/platforms/arm/teensy/fastpin_teensy.h") == "teensy"
    assert classify("src/platforms/arm/rp/rp2040/fastpin_rp2040.h") == "rp"
    assert classify("src/platforms/arm/nrf52/clock.h") == "nrf52"
    assert classify("src/platforms/arm/stm32/clock.h") == "stm32"


def test_shared_esp_headers_affect_both_esp_families() -> None:
    assert classify("src/platforms/esp/clockless.h") == "esp"


def test_common_code_covers_dispatchers_shared_and_libraries() -> None:
    assert classify("src/fl/chipsets/apa102.h") == COMMON
    assert classify("src/third_party/minimp3/minimp3.h") == COMMON
    assert classify("src/platforms/spi_output_template.h") == COMMON
    assert classify("src/platforms/shared/spi_pixel_writer.h") == COMMON
    # An unrecognized platform directory is measured rather than skipped.
    assert classify("src/platforms/arm/kinetis/clock.h") == COMMON


def test_stub_and_wasm_are_ignored() -> None:
    assert classify("src/platforms/wasm/fastpin_wasm.h") is None
    assert classify("src/platforms/stub/led_sysdefs_stub.h") is None


def test_affected_splits_common_from_platforms() -> None:
    assert affected(["src/platforms/esp/8266/fastpin_esp8266.h"]) == (
        False,
        frozenset({"esp8266"}),
    )
    common, platforms = affected(
        ["src/fl/chipsets/apa102.h", "src/platforms/arm/teensy/fastpin_teensy.h"]
    )
    assert common is True
    assert platforms == frozenset({"teensy"})
    assert affected(["src/platforms/wasm/x.h"]) == (False, frozenset())


def test_affects_platform_counts_common_code() -> None:
    assert affects_platform(["src/platforms/esp/8266/fastpin_esp8266.h"], "esp8266")
    assert not affects_platform(["src/platforms/esp/8266/fastpin_esp8266.h"], "esp32")
    # Common code can move any platform's image.
    assert affects_platform(["src/fl/chipsets/apa102.h"], "esp32")
    assert not affects_platform(["src/platforms/wasm/x.h"], "esp32")


def test_shared_esp_header_affects_both_esp_platforms() -> None:
    shared = ["src/platforms/esp/clockless.h"]
    assert affects_platform(shared, "esp32")
    assert affects_platform(shared, "esp8266")
    assert not affects_platform(shared, "rp")
