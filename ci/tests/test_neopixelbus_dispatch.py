"""Regression contracts for opt-in NeoPixelBus clockless dispatch (#4780)."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
DISPATCH_HEADER = ROOT / "src" / "platforms" / "clockless.h"
ADAPTER_HEADER = ROOT / "src" / "platforms" / "neopixelbus" / "clockless.h"


def test_neopixelbus_opt_in_precedes_platform_clockless_dispatch() -> None:
    source = DISPATCH_HEADER.read_text(encoding="utf-8")
    opt_in = source.index(
        "#if defined(FASTLED_USE_NEOPIXEL_BUS) && FASTLED_USE_NEOPIXEL_BUS"
    )
    esp_branch = source.index('#include "platforms/esp/clockless.h"')
    stub_branch = source.index('#include "platforms/stub/clockless_stub.h"')
    wasm_branch = source.index('#include "platforms/wasm/clockless.h"')
    assert opt_in < wasm_branch
    assert opt_in < stub_branch
    assert opt_in < esp_branch
    assert '#include "platforms/neopixelbus/clockless.h"' in source[opt_in:wasm_branch]
    assert (
        "#define FL_NEOPIXELBUS_SELECT_DEFAULT_CLOCKLESS 1"
        in source[opt_in:wasm_branch]
    )
    assert (
        "#undef FL_NEOPIXELBUS_SELECT_DEFAULT_CLOCKLESS" in source[opt_in:wasm_branch]
    )


def test_neopixelbus_exposes_distinct_controller_and_guards_default_alias() -> None:
    source = ADAPTER_HEADER.read_text(encoding="utf-8")
    assert "class NeoPixelBusClocklessController" in source
    assert "class ClocklessController :" not in source
    guard = (
        "#if defined(FL_NEOPIXELBUS_SELECT_DEFAULT_CLOCKLESS) || "
        "!defined(FL_CLOCKLESS_CONTROLLER_DEFINED)"
    )
    assert guard in source
    guard_body = source[source.index(guard) :]
    guard_body = guard_body[: guard_body.index("#endif\n\n/// RGBW")]
    assert "using ClocklessController =" in guard_body
    assert "NeoPixelBusClocklessController<" in guard_body
    assert "#define FL_CLOCKLESS_CONTROLLER_DEFINED 1" in guard_body
