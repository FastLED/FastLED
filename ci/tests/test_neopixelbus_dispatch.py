"""Regression contracts for opt-in NeoPixelBus clockless dispatch (#4780)."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
CHIPSETS_HEADER = ROOT / "src" / "chipsets.h"
IMPL_HEADER = ROOT / "src" / "fl" / "chipsets" / "clockless_controller_impl.h"
ADAPTER_HEADER = ROOT / "src" / "platforms" / "neopixelbus" / "clockless.h"


def test_chipsets_includes_neopixelbus_opt_in_and_impl_dispatches() -> None:
    chipsets = CHIPSETS_HEADER.read_text(encoding="utf-8")
    opt_in = chipsets.index(
        "#if defined(FASTLED_USE_NEOPIXEL_BUS) && FASTLED_USE_NEOPIXEL_BUS"
    )
    platform_dispatch = chipsets.index('#include "platforms/clockless.h"')
    assert opt_in < platform_dispatch
    assert (
        '#include "platforms/neopixelbus/clockless.h"'
        in chipsets[opt_in:platform_dispatch]
    )

    impl = IMPL_HEADER.read_text(encoding="utf-8")
    neo_branch = impl.index(
        "#if defined(FASTLED_USE_NEOPIXEL_BUS) && FASTLED_USE_NEOPIXEL_BUS"
    )
    stub_branch = impl.index("#elif defined(FASTLED_CLOCKLESS_STUB_DEFINED)")
    assert neo_branch < stub_branch
    assert (
        "using ClocklessControllerImpl = NeoPixelBusClocklessController<"
        in impl[neo_branch:stub_branch]
    )


def test_neopixelbus_uses_distinct_controller_name_without_clockless_collision() -> (
    None
):
    source = ADAPTER_HEADER.read_text(encoding="utf-8")
    assert "class NeoPixelBusClocklessController" in source
    assert "class ClocklessController" not in source
    assert "using ClocklessController =" not in source
    assert "#define FL_CLOCKLESS_CONTROLLER_DEFINED 1" in source
