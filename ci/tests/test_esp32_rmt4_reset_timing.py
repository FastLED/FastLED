"""Regression contracts for ESP32 RMT4 interrupt and reset/latch timing."""

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
HEADER = (
    ROOT
    / "src"
    / "platforms"
    / "esp"
    / "32"
    / "drivers"
    / "rmt"
    / "rmt_4"
    / "channel_driver_rmt4.h"
)
IMPLEMENTATION = HEADER.with_suffix(".cpp.hpp")
CLOCKLESS = HEADER.parent / "idf4_clockless_rmt_esp32.h"


def test_rmt4_sdk_interrupt_defers_while_flash_cache_is_disabled() -> None:
    # IDF 4 shares the first installed channel's ISR. Either TX or RX can
    # install it first, and TX refill can call flash-resident atomics (#5524).
    drivers = HEADER.parents[2]
    for source in (
        HEADER.parent / "rmt4_peripheral_esp.cpp.hpp",
        drivers / "rmt_rx/rmt_rx_4/rmt_rx_channel_4.cpp.hpp",
    ):
        code = re.sub(
            r"//[^\n]*|/\*.*?\*/", "", source.read_text(encoding="utf-8"), flags=re.S
        )
        flags = re.findall(
            r"\brmt_driver_install\s*\([^,;]+,[^,;]+,\s*([^)]+?)\s*\)", code
        )
        assert flags == ["ESP_INTR_FLAG_LEVEL3"], source


def test_rmt4_keeps_idle_low_until_chipset_reset_time_elapses() -> None:
    header = HEADER.read_text(encoding="utf-8")
    implementation = IMPLEMENTATION.read_text(encoding="utf-8")
    poll = implementation[implementation.index("ChannelEngineRMT4Impl::poll()") :]
    completion = poll[
        poll.index("if (!state.resetWaitStarted") : poll.index(
            "#if FASTLED_RMT4_TRANSMISSION_TIMEOUT_MS"
        )
    ]

    assert "resetStartTimeUs" in header
    assert "resetDurationUs" in header
    assert "gpio_matrix_out" not in completion
    assert "rmt_wait_tx_done(state.channel, 0) == ESP_OK" in completion
    assert "state.resetStartTimeUs = fl::micros();" in completion
    assert "state->resetDurationUs = data->getTiming().reset_us;" in implementation
    assert (
        "fl::micros() - state.resetStartTimeUs >= state.resetDurationUs" in completion
    )
    assert "releaseChannel(&state);" in completion


def test_rmt4_aborted_tx_keeps_pin_reserved_through_reset() -> None:
    # The IDF-only engine can't run on the host. Check both refill races and
    # timeout enter the same latch as successful TX, without touching a reused
    # hardware channel on subsequent polls.
    code = IMPLEMENTATION.read_text(encoding="utf-8")
    poll = code[code.index("ChannelEngineRMT4Impl::poll()") :]
    assert "destroyChannel(&state)" not in poll
    assert poll.count("abortTransmission(&state);") == 3
    active = poll[
        poll.index("if (!state.resetWaitStarted)") : poll.index(
            "if (state.resetWaitStarted)"
        )
    ]
    assert active.count("lateRefill.exchange(") == 2
    assert active.count("abortTransmission(&state);") == 2
    abort = code.split("ChannelEngineRMT4Impl::abortTransmission(", 1)[1].split(
        "\n}", 1
    )[0]
    assert abort.index("deconfigureChannel(state);") < abort.index(
        "state->resetStartTimeUs = fl::micros();"
    )
    assert "state->resetWaitStarted = true;" in abort
    assert "mError = true;" in abort
    teardown = code.split("ChannelEngineRMT4Impl::deconfigureChannel(", 1)[1].split(
        "\n}", 1
    )[0]
    assert "gpio_set_level(state->pin, 0);" in teardown
    assert "releaseChannel(" not in teardown + abort
    assert "state.inUse && state.pin == pin" in code
    assert "!old.configured && !old.inUse" in code


SLIM_BRIDGE = ROOT / "src" / "fl" / "channels" / "slim_bridge_controller.h"


def test_rmt4_legacy_wait_time_can_only_extend_trait_reset_time() -> None:
    # #4604 moved the RMT4 controller onto SlimBridgeController, which now
    # owns the WAIT_TIME -> reset_us folding for every bridged driver.
    clockless = CLOCKLESS.read_text(encoding="utf-8")
    assert (
        "public SlimBridgeController<DATA_PIN, TIMING, RGB_ORDER, WAIT_TIME, "
        "BusTraits<Bus::RMT>, 0," in " ".join(clockless.split())
    )
    bridge = SLIM_BRIDGE.read_text(encoding="utf-8")
    assert "static_cast<u32>(WAIT_TIME) > timing.reset_us" in bridge
    assert "timing.reset_us = static_cast<u32>(WAIT_TIME);" in bridge
