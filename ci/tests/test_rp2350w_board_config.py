"""Board-definition contracts for Raspberry Pi Pico 2 and Pico 2 W."""

import re
from pathlib import Path

from ci.boards import create_board
from ci.compiler.sketch_filter import parse_filter_from_sketch, should_skip_sketch


REPO_ROOT = Path(__file__).resolve().parents[2]
AUTORESEARCH_INO = REPO_ROOT / "examples" / "AutoResearch" / "AutoResearch.ino"
AUTORESEARCH_PLATFORM = (
    REPO_ROOT / "examples" / "AutoResearch" / "AutoResearchPlatform.h"
)
PLATFORM_INFO = REPO_ROOT / "src" / "fl" / "system" / "platform_info.h"
SERIAL_CONFIG = REPO_ROOT / "src" / "fl" / "system" / "serial_config.h"
MUTEX_DISPATCH = REPO_ROOT / "src" / "platforms" / "mutex.h"
MUTEX_IMPL = REPO_ROOT / "src" / "platforms" / "arm" / "rp" / "mutex_rp.cpp.hpp"
SEMAPHORE_DISPATCH = REPO_ROOT / "src" / "platforms" / "semaphore.h"
SEMAPHORE_IMPL = REPO_ROOT / "src" / "platforms" / "arm" / "rp" / "semaphore_rp.cpp.hpp"
WIFI_API = REPO_ROOT / "src" / "fl" / "net" / "wifi.h"
RP_WIFI_IMPL = REPO_ROOT / "src" / "platforms" / "arm" / "rp" / "wifi_rp.cpp.hpp"
ESP_WIFI_IMPL = (
    REPO_ROOT / "src" / "platforms" / "esp" / "32" / "net" / "wifi_esp32.cpp.hpp"
)
RP_BUILD = REPO_ROOT / "src" / "platforms" / "arm" / "rp" / "_build.cpp.hpp"
RP_WATCHDOG_IMPL = (
    REPO_ROOT / "src" / "platforms" / "arm" / "rp" / "watchdog_rp.impl.hpp"
)
RP_BLE_IMPL = REPO_ROOT / "src" / "platforms" / "arm" / "rp" / "ble_rp.cpp.hpp"
AUTORESEARCH_NET = REPO_ROOT / "examples" / "AutoResearch" / "AutoResearchNet.cpp"
AUTORESEARCH_SKETCH = REPO_ROOT / "examples" / "AutoResearch" / "AutoResearch.ino"
AUTORESEARCH_TEST = REPO_ROOT / "examples" / "AutoResearch" / "AutoResearchTest.cpp"
AUTORESEARCH_SYSTEM_METHODS = (
    REPO_ROOT / "examples" / "AutoResearch" / "AutoResearchRemoteSystemMethods.cpp"
)
AUTORESEARCH_PARALLEL = (
    REPO_ROOT / "examples" / "AutoResearch" / "AutoResearchRemoteRunParallelTest.cpp"
)
AUTORESEARCH_RP_CONCURRENCY = (
    REPO_ROOT / "examples" / "AutoResearch" / "AutoResearchRpConcurrency.cpp"
)


def test_rp2350w_selects_the_pico_2_w_board_profile() -> None:
    board = create_board("rp2350w")

    assert board.board_name == "rp2350w"
    assert board.real_board_name == "rpipico2w"
    assert board.framework == "arduino"
    assert board.board_build_core == "earlephilhower"
    assert board.platform_packages is not None
    assert "arduino-pico/releases/download/5.7.0/rp2040-5.7.0.zip" in (
        board.platform_packages
    )
    assert board.defines is None

    ini = board.to_project_ini()
    assert "[env:rp2350w]" in ini
    assert "board = rpipico2w" in ini
    assert "board_build.core = earlephilhower" in ini
    assert "board_build.ipbtstack = ipv4btcble" in ini
    assert "lib_deps = BTstackLib,HTTPUpdate" in ini


def test_rp2350w_ble_transport_uses_btstack_with_singleton_state() -> None:
    source = RP_BLE_IMPL.read_text(encoding="utf-8")

    assert "#include <BTstackLib.h>" in source
    assert "fl::Singleton<RpBleRuntime>" in source
    assert "att_server_request_to_send_notification" in source
    assert "att_server_get_mtu" in source
    # Outbound responses queue in a bounded FIFO and drain in ATT-MTU
    # chunks; a single shared buffer truncated an in-flight response when
    # a second one was produced mid-transfer (FastLED#3955).
    assert "BleNotifySender<RpNotifyStack>" in source


def test_rp2350w_ble_transport_starts_advertising() -> None:
    """BTstack.setup() configures advertising but never starts it, so without
    this call no central can discover the board (FastLED#3861)."""
    source = RP_BLE_IMPL.read_text(encoding="utf-8")
    create = source[
        source.index("TransportState* createTransport(") : source.index(
            "void destroyTransport("
        )
    ]
    assert create.index("BTstack.setup(") < create.index("BTstack.startAdvertising()")


def test_rp2350w_ble_application_side_holds_the_bluetooth_lock() -> None:
    """BTstack callbacks preempt the sketch, and fl::atomic is a plain value on
    RP, so shared state is only safe under the CYW43 lock (FastLED#3861)."""
    source = RP_BLE_IMPL.read_text(encoding="utf-8")
    assert "volatile" not in source
    entry_points = (
        "TransportState* createTransport(",
        "void destroyTransport(",
        "StatusInfo queryStatus(",
        "auto request_source =",
        "auto response_sink =",
    )
    starts = [source.index(name) for name in entry_points] + [len(source)]
    for name, start, end in zip(entry_points, starts, starts[1:]):
        assert "BluetoothLock lock;" in source[start:end], name


def test_rp2350w_ble_disconnect_reaches_the_sender_without_a_transport() -> None:
    """The closing link can hold the send registration after destroyTransport();
    skipping the event would latch it and block every later send (FastLED#3955).

    The lifecycle itself is covered by tests/unit/fl/net/ble_notify_sender.cpp.
    """
    source = RP_BLE_IMPL.read_text(encoding="utf-8")
    disconnect = source[
        source.index("static void onDisconnected(") : source.index(
            "static void setAdvertisedName("
        )
    ]
    assert "sender.disconnect(device->getHandle())" in disconnect
    assert "active" not in disconnect.replace("no active transport", "")


def test_rp2350_boards_run_at_the_rated_clock() -> None:
    """Any other clk_sys makes the core move clk_peri to 48 MHz, which puts
    WS2812B out of the UART driver's reach (FastLED#3899)."""
    for name in ("rp2350", "rp2350w"):
        ini = create_board(name).to_project_ini()
        assert "board_build.f_cpu = 150000000L" in ini, name


def test_rp2350_and_rp2350w_keep_distinct_board_profiles() -> None:
    pico_2 = create_board("rp2350")
    pico_2_w = create_board("rp2350w")

    assert pico_2.real_board_name == "rpipico2"
    assert pico_2_w.real_board_name == "rpipico2w"
    assert pico_2.get_real_board_name() != pico_2_w.get_real_board_name()


def test_autoresearch_filter_admits_both_rp2350_profiles() -> None:
    sketch_filter = parse_filter_from_sketch(AUTORESEARCH_INO)

    assert sketch_filter is not None
    for environment in ("rp2350", "rp2350w"):
        skip, reason = should_skip_sketch(create_board(environment), sketch_filter)
        assert skip is False, reason


def test_rp_autoresearch_does_not_block_rpc_on_usb_dtr() -> None:
    """RP must not sit in the 120 s boot wait when no host drains its DTR.

    #5514 hoisted the wait policy out of the sketch's inline `#if` ladder into
    `autoresearch::defaultSerialWaitMs()`; USB-CDC and RP targets keep the
    bounded 2 s wait, everything else keeps the 120 s one.
    """
    policy_source = AUTORESEARCH_PLATFORM.read_text(encoding="utf-8")
    wait_policy = policy_source[
        policy_source.index(
            "constexpr fl::u32 defaultSerialWaitMs()"
        ) : policy_source.index("// Default RX capture buffer size")
    ]

    bounded_branch, long_branch = wait_policy.split("#else", 1)
    assert "defined(FL_IS_RP)" in bounded_branch
    assert "return 2000;" in bounded_branch
    assert "return 120000;" in long_branch

    sketch = AUTORESEARCH_INO.read_text(encoding="utf-8")
    assert "AUTORESEARCH_SERIAL_WAIT_MS = autoresearch::defaultSerialWaitMs()" in sketch


def test_rp_bootloader_reboot_is_not_counted_as_a_watchdog_crash() -> None:
    source = RP_WATCHDOG_IMPL.read_text(encoding="utf-8")

    assert "#include <pico/version.h>" in source
    assert "PICO_SDK_VERSION_MINOR >= 3" in source
    assert "FL_WATCHDOG_HAS_RP_ENABLE_MARKER" in source
    assert "FL_WATCHDOG_HAS_RP_DISABLE_API" in source
    assert "if (watchdog_enable_caused_reboot()) return ResetCause::WATCHDOG;" in source
    assert "if (watchdog_caused_reboot()) return ResetCause::WATCHDOG;" in source
    assert "hw_clear_bits(&watchdog_hw->ctrl, WATCHDOG_CTRL_ENABLE_BITS);" in source
    assert "if (watchdog_hw->reason) return ResetCause::SOFTWARE;" in source

    begin_body = source[
        source.index("void Watchdog::begin") : source.index("void Watchdog::feed")
    ]
    assert begin_body.index("(void)lastResetCause();") < begin_body.index(
        "watchdog_enable(timeout_ms, true);"
    )


def test_rp_concurrency_probe_uses_a_separate_core1_stack() -> None:
    source = AUTORESEARCH_RP_CONCURRENCY.read_text(encoding="utf-8")

    assert "bool core1_separate_stack = true;" in source


def test_autoresearch_identity_prioritizes_pico_2_w() -> None:
    """The Pico 2 W must never be reported as a generic RP2350.

    #4720 phase 2 moved the identity ladder from AutoResearchPlatform.h into
    the core `fl::platformName()` helper, which AutoResearch now delegates to.
    """
    source = PLATFORM_INFO.read_text(encoding="utf-8")
    pico_2_w_branch = source.index(
        "defined(ARDUINO_RASPBERRY_PI_PICO_2W) || defined(ARDUINO_RPIPICO2W)"
    )
    generic_rp2350_branch = source.index("defined(FL_IS_RP2350)")

    assert pico_2_w_branch < generic_rp2350_branch
    assert 'return "Raspberry Pi Pico 2 W (RP2350)";' in source
    assert 'return "RP2350";' in source

    adapter = AUTORESEARCH_PLATFORM.read_text(encoding="utf-8")
    chip_name = adapter[
        adapter.index("constexpr const char* chipName()") : adapter.index(
            "// Default serial wait timeout"
        )
    ]
    assert "return fl::platformName();" in chip_name


def test_autoresearch_uses_uart_timing_for_both_rp_uart_engines() -> None:
    source = AUTORESEARCH_TEST.read_text(encoding="utf-8")

    assert 'fl::strcmp(driver_name, "UART0") == 0' in source
    assert 'fl::strcmp(driver_name, "UART1") == 0' in source


def test_autoresearch_frame_sizes_the_default_rp_pio_capture_buffer() -> None:
    source = AUTORESEARCH_TEST.read_text(encoding="utf-8")

    assert "rx_channel->backend() == fl::RxBackend::PLATFORM_DEFAULT" in source


def test_autoresearch_reports_typed_device_info_for_both_rp_uart_engines() -> None:
    source = AUTORESEARCH_SYSTEM_METHODS.read_text(encoding="utf-8")

    assert 'name == "UART0"' in source
    assert "deviceJson<fl::Bus::UART, 0>()" in source
    assert 'name == "UART1"' in source
    assert "deviceJson<fl::Bus::UART, 1>()" in source


def test_autoresearch_parallel_mode_preserves_rp_uart_instance_affinity() -> None:
    source = AUTORESEARCH_PARALLEL.read_text(encoding="utf-8")

    assert 'n == "UART0"' in source
    assert "opts.mBusWhich = 0" in source
    assert 'n == "UART1"' in source
    assert "opts.mBusWhich = 1" in source


def test_rp_platform_dispatches_real_mutex_and_semaphore_backends() -> None:
    for source_path in (
        MUTEX_DISPATCH,
        MUTEX_IMPL,
        SEMAPHORE_DISPATCH,
        SEMAPHORE_IMPL,
    ):
        source = source_path.read_text(encoding="utf-8")
        assert not re.search(r"\bFL_IS_RP2040\b", source), (
            f"{source_path} still guards on FL_IS_RP2040"
        )
        assert re.search(r"\bFL_IS_RP\b", source), (
            f"{source_path} does not guard on FL_IS_RP"
        )


def test_rp2350w_selects_the_cyw43_wifi_backend() -> None:
    """Pico 2 W must not silently fall through to the no-WiFi stubs."""
    api_source = WIFI_API.read_text(encoding="utf-8")
    implementation = RP_WIFI_IMPL.read_text(encoding="utf-8")
    build_source = RP_BUILD.read_text(encoding="utf-8")

    assert "FL_IS_RP2350" in api_source
    assert "PICO_CYW43_SUPPORTED" in api_source
    assert "FL_HAS_INCLUDE(<WiFi.h>)" in api_source
    assert "WiFi.beginNoBlock" in implementation
    assert "fl::Singleton<WifiState>::instance()" in implementation
    assert "#if defined(PICO_CYW43_SUPPORTED)" in AUTORESEARCH_NET.read_text(
        encoding="utf-8"
    )
    assert '"platforms/arm/rp/wifi_rp.cpp.hpp"' in build_source


def test_wifi_backends_are_platform_scoped_singletons() -> None:
    """The unity build must not compile ESP implementation code for RP targets."""
    implementation = ESP_WIFI_IMPL.read_text(encoding="utf-8")

    assert "#if FL_WIFI_AVAILABLE && defined(FL_IS_ESP32)" in implementation
    assert "fl::Singleton<WifiState>::instance()" in implementation
    assert "WifiState g_state" not in implementation


def test_rp2350w_autoresearch_exposes_the_cyw43_http_peer_surface() -> None:
    """The C6 peer can drive RP2350W HTTP through the existing RPC plane."""
    net_source = AUTORESEARCH_NET.read_text(encoding="utf-8")
    sketch_source = AUTORESEARCH_SKETCH.read_text(encoding="utf-8")

    assert "defined(FL_IS_RP2350)" in net_source
    assert "WiFiClient" in net_source
    assert "WiFiServer" in net_source
    assert "fl::Singleton<RpPeerState>::instance()" in net_source
    assert "void pollNetServer()" in net_source
    assert "pollNetServer();" in sketch_source
    assert "const uint32_t deadline_ms = millis() + 2000;" in net_source
    assert "state.server->begin();" in net_source
    assert "if (*state.server)" in net_source
    assert "FastLED.watchdog().feed();" in net_source
    assert "delay(10);" in net_source
    assert "} while (static_cast<int32_t>(millis() - deadline_ms) < 0);" in net_source
    assert 'response.set("error", "TCP server failed to listen")' in net_source


def test_esp32_autoresearch_enlarges_rx_queue_before_serial_begin() -> None:
    """Framed 512-byte OTA chunks must fit through the C6 HWCDC queue."""
    source = AUTORESEARCH_SKETCH.read_text(encoding="utf-8")
    init_buffers = source[
        source.index("void init_serial_buffers()") : source.index(
            "// ============================================================================\n"
            "// Global State",
            source.index("void init_serial_buffers()"),
        )
    ]
    setup_start = source.index(
        "void setup()", source.index("void init_serial_buffers()")
    )
    setup = source[setup_start : source.index("void loop()", setup_start)]

    # The RX ring is sized through the portable
    # `fl::serial_set_buffer_sizes(rxBytes, txBytes)` helper (#5514) instead of
    # calling `Serial.setRxBufferSize()` directly, so the Rx intent is pinned on
    # the helper's first (Rx) argument.
    sized = re.search(r"fl::serial_set_buffer_sizes\(\s*(\d+)\s*,", init_buffers)
    assert sized is not None, init_buffers
    assert sized.group(1) == "4096"
    assert (
        "inline void serial_set_buffer_sizes(size_t rxBytes, size_t txBytes)"
        in SERIAL_CONFIG.read_text(encoding="utf-8")
    )
    assert setup.index("init_serial_buffers();") < setup.index(
        "fl::serial_begin(115200);"
    )


def test_rp2350w_http_responses_wait_for_passive_peer_close() -> None:
    """The RP must not consume its five-PCB pool by actively closing each reply."""
    source = AUTORESEARCH_NET.read_text(encoding="utf-8")
    rp_source = source[
        source.index("struct RpPeerState") : source.index(
            "#else  // !FL_IS_ESP32 && !FL_IS_RP2350"
        )
    ]
    response_helper = rp_source[
        rp_source.index("void writeHttpResponse") : rp_source.index(
            "fl::json runRpHttpRequestTest"
        )
    ]
    poll = rp_source[rp_source.index("void pollNetServer()") :]

    assert "bool response_complete = false;" in rp_source
    assert ".stop()" not in response_helper
    assert "state.response_complete = true;" in poll
    assert "state.response_complete && !state.client->connected()" in poll
    assert "state.client.reset();" in poll
    # Anchored on the over-budget comparison. `millis()` was hoisted into a
    # local `now_ms` in #4222 so the stall and budget checks read one clock,
    # so the elapsed expression names that local rather than calling millis()
    # inline.
    timeout = poll[
        poll.index("now_ms - state.request_started_ms") : poll.index(
            "while (state.client->available()"
        )
    ]
    assert "state.client->stop();" in timeout
    assert timeout.count("resetRpPeerRequest(state);") == 1
