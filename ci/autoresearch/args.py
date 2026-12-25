"""Argument parsing for the autoresearch test runner."""

import argparse
import sys
from dataclasses import dataclass
from pathlib import Path

from ci.util.port_utils import (
    SERIAL_SELECTOR_PREFIX,
    parse_serial_selector,
    resolve_port_selector,
)


MEMORY_BENCH_CONFLICT_FLAGS = (
    "parlio",
    "rmt",
    "spi",
    "uart",
    "bitbang",
    "lcd",
    "lcd_spi",
    "lcd_rgb",
    "object_fled",
    "flex_io",
    "lpuart",
    "all",
    "simd",
    "coroutine",
    "ieee754",
    "math",
    "fft",
    "mp3",
    "net",
    "net_server",
    "net_client",
    "net_peer",
    "ota",
    "ble",
    "decode",
    "watchdog_soak",
    "rpc_smoke",
    "static_init",
    "static_init_no_lto",
    "perf_wave2d",
    "pwm_dma_cl",
    "dma_spi",
    "dma_uart",
    "rp_spi_loopback",
    "rp_spi_public_api",
    "rp_pio_both",
    "test_fault_emit",
    "embedded_fs",
    "embedded_fs_provider",
    "embedded_fs_format_fixture",
    "pin_toggle_rx",
    "ws2812_loopback",
    "spi_gap",
    "wifi_load",
    "wire_check",
    "tight_timing",
    "parallel",
    "legacy",
    "legacy_mixed_timings",
    "legacy_rgbw_small_counts",
    "spi_provider",
    "spi_provider_native",
    "usb_console",
    "strip_sizes",
    "frames",
    "max_power_mw",
    "lanes",
    "lane_counts",
    "worker_core",
    "lane_pins",
    "color_pattern",
    "tx_pin",
    "rx_pin",
)


# Modes that return before the normal test matrix, where --wire-check and --spi-gap run.
SKIPS_DRIVER_TESTS_FLAGS = (
    "simd",
    "coroutine",
    "ieee754",
    "math",
    "fft",
    "mp3",
    "net",
    "net_server",
    "net_client",
    "net_peer",
    "ota",
    "ble",
    "decode",
    "watchdog_soak",
    "rpc_smoke",
    "static_init",
    "static_init_no_lto",
    "perf_wave2d",
    "rp_spi_loopback",
    "rp_spi_public_api",
    "usb_console",
)


def _optional_str(value: object) -> str | None:
    """Give an untyped argparse value a real type."""
    return value if isinstance(value, str) else None


def _deploy_selector(port: str | None, usb_serial: str | None) -> str | None:
    return f"{SERIAL_SELECTOR_PREFIX}{usb_serial}" if usb_serial else port


def _parse_power_budgets(value: str) -> list[int]:
    """Parse '100,500,1000' into positive milliwatt budgets."""
    budgets: list[int] = []
    for part in value.split(","):
        part = part.strip()
        if not part.isdigit() or int(part) <= 0:
            raise argparse.ArgumentTypeError(
                f"power budgets must be positive integers, got {part!r}"
            )
        budgets.append(int(part))
    return budgets


def memory_bench_conflicts(args: object) -> list[str]:
    """Only False/None defaults are inactive; explicit zero/empty values conflict."""
    conflicts: list[str] = []
    for name in MEMORY_BENCH_CONFLICT_FLAGS:
        value = getattr(args, name)
        if value is not None and value is not False:
            conflicts.append(name)
    return conflicts


@dataclass
class Args:
    """Parsed command-line arguments for autoresearch test runner."""

    # Positional argument
    environment_positional: str | None

    # Driver selection flags
    parlio: bool
    rmt: bool
    spi: bool
    uart: bool
    bitbang: bool
    lcd: bool
    lcd_spi: bool
    lcd_rgb: bool
    object_fled: bool
    flex_io: bool
    lpuart: bool
    all: bool
    simd: bool
    coroutine: bool
    ieee754: bool
    math: bool
    fft: bool
    rpc_smoke: bool
    # Wave2D perf benchmark — accepts "<W>x<H>" (e.g. "32x32") or None.
    # Cf. issue #3124 for the future --perf-XX / --test-XX convention.
    perf_wave2d: str | None

    # Standard options
    environment: str | None
    verbose: bool
    skip_lint: bool
    upload_port: str | None
    timeout: str
    project_dir: Path

    # Pattern overrides
    no_expect: bool
    no_fail_on: bool
    expect_keywords: list[str] | None
    fail_keywords: list[str] | None

    # Pin configuration
    tx_pin: int | None
    rx_pin: int | None
    auto_discover_pins: bool
    contaminate_tx_mux: bool

    # Build system selection
    use_fbuild: bool
    no_fbuild: bool
    clean: bool
    skip_schema: bool
    quiet: bool

    # Strip size configuration
    strip_sizes: str | None

    # Lane configuration
    lanes: str | None

    # Per-lane LED counts
    lane_counts: str | None

    # Color pattern
    color_pattern: str | None

    # Legacy API testing
    legacy: bool
    legacy_mixed_timings: bool
    legacy_rgbw_small_counts: bool

    # Chipset selection
    chipset: str

    # Network autoresearch modes
    net_server: bool
    net_client: bool
    net: bool
    net_peer: bool
    peer_environment: str
    peer_upload_port: str | None

    # OTA autoresearch mode
    ota: bool

    # BLE autoresearch mode
    ble: bool

    # Parallel driver testing
    parallel: bool

    # Decode autoresearch mode (host-only, no device needed)
    decode: str | None

    # LPC845 SCT-RX bench (#3021 Phase 1) — pin-toggle TX→SCT-RX loopback validation.
    pin_toggle_rx: bool

    # LPC845 SCT-RX bench (#3021 Phase 2) — WS2812 byte-match loopback.
    ws2812_loopback: bool

    # LPC845 channels-API SCT+DMA clockless engine self-loopback (#3468).
    # Drives `ChannelEngineLpcSctDma` and captures via `LpcSctRxChannel`.
    pwm_dma_cl: bool

    # LPC845 SPI+DMA async driver bench (#3456, Phase 1 of #3453 bring-up).
    # Drives `ARMHardwareSPIOutputDMA<>` and reports timing + async-proof
    # metrics. Mutually exclusive with --pwm-dma-cl (both claim DMA0).
    dma_spi: bool

    # LPC845 async UART TX bench (#3453 follow-up: ISR-refillable drivers).
    # Drives `ARMHardwareUARTOutputDMA<>` (USART1 TX + DMA0 ch3, ISR chunk
    # chaining) while USART0 keeps serving the RPC console. Mutually
    # exclusive with the other LPC DMA harnesses at the flash budget.
    dma_uart: bool

    # RP2040/RP2350 fixed-SPI DMA byte-loopback harness.
    rp_spi_loopback: bool
    rp_spi_index: int
    rp_spi_public_api: bool
    rp_spi_chipset: str
    # RP PL011 UART engine used by --uart on RP2040/RP2350.
    rp_uart_index: int
    # RP PIO TX engine used by --flex-io on RP2040/RP2350.
    rp_pio_index: int | None
    # Select both PIO TX engines for a parallel RP run.
    rp_pio_both: bool

    # LPC845 fault emit validation (#3302).
    test_fault_emit: bool

    # Multi-frame capture — number of back-to-back show()/capture cycles per pattern.
    # None = driver-default (SPI → 2, others → 1). Explicit value overrides.
    # See issues #2254 and #2288 (ESP32-S3 SPI second-frame degradation).
    frames: int | None
    max_power_mw: list[int] | None

    # PARLIO wire comparison (#5803)
    wire_check: bool

    # Tight timing metric (#2991)
    spi_gap: bool
    wifi_load: bool
    tight_timing: bool
    tight_timing_iterations: int
    tight_timing_max_overhead_us: int

    # Extra NAME[=VALUE] compile defines for the staged build (--define).
    define: tuple[str, ...] = ()
    watchdog_soak: bool = False
    mp3: bool = False
    embedded_fs: bool = False
    usb_console: bool = False
    embedded_fs_provider: bool = False
    embedded_fs_format_fixture: bool = False
    spi_provider: bool = False
    spi_provider_native: bool = False
    static_init: bool = False
    static_init_no_lto: bool = False
    worker_core: str | None = None
    lane_pins: str | None = None
    driver_binding: str | None = None
    spi_streaming: bool = False
    # With spi_streaming: route the bench through ESP32SPIOutput (#3715).
    spi_direct: bool = False
    # With ble: also check reconnect and stop/restart (#3955).
    ble_lifecycle: bool = False

    # USB serials given as SER=<serial>. `upload_port` / `peer_upload_port` hold
    # the nodes those boards had at startup.
    upload_serial: str | None = None
    peer_upload_serial: str | None = None

    @property
    def deploy_port(self) -> str | None:
        """What to hand ``fbuild deploy -p``.

        A deploy can start minutes after startup, by which time another board
        may own the node, so a requested serial is passed on for fbuild to
        resolve instead of the node.
        """
        return _deploy_selector(self.upload_port, self.upload_serial)

    @property
    def peer_deploy_port(self) -> str | None:
        """`deploy_port` for the ``--net-peer`` companion."""
        return _deploy_selector(self.peer_upload_port, self.peer_upload_serial)

    @staticmethod
    def parse_args(argv: list[str] | None = None) -> "Args":
        """Parse command-line arguments and return Args dataclass instance."""
        parser = argparse.ArgumentParser(
            description="FastLED AutoResearch Test Runner with JSON-RPC support",
            formatter_class=argparse.RawDescriptionHelpFormatter,
            epilog="""
Examples:
  %(prog)s --parlio                    # Auto-detect env, test only PARLIO driver
  %(prog)s esp32s3 --parlio            # Test esp32s3, PARLIO driver
  %(prog)s --rmt --spi                 # Test RMT and SPI drivers
  %(prog)s --all                       # Test all drivers
  %(prog)s --parlio --skip-lint        # Skip linting for faster iteration
  %(prog)s --rmt --timeout 2m          # Custom timeout (default: 30s; supports s/m/h/ms)
  %(prog)s --lcd --lanes 2 --strip-sizes 100,300  # Test LCD_CLOCKLESS with 2 lanes, strips of 100 and 300 LEDs
  %(prog)s --lcd-spi --strip-sizes 100,500   # Test LCD_SPI (APA102) on ESP32-S3
  %(prog)s --parlio --lanes 1-4        # Test PARLIO with 1-4 lanes
  %(prog)s --rmt --strip-sizes small   # Test RMT with 'small' preset (100/500 LEDs)
  %(prog)s --lcd --lane-counts 100,200,300  # Test LCD_CLOCKLESS with 3 lanes (100, 200, 300 LEDs per lane)
  %(prog)s --parlio --color-pattern 0xff00aa  # Test PARLIO with custom color pattern (RGB hex)
  %(prog)s --help                      # Show this help message

Driver Selection (JSON-RPC):
  Driver selection happens at runtime via JSON-RPC (no recompilation needed).
  You can instantly switch between drivers without rebuilding firmware.

  Optional: omit driver/special flags for GPIO-only bring-up.
  Specify one or more driver flags when validating a driver:
    --parlio       Test only PARLIO driver
    --rmt          Test only RMT driver
    --spi          Test only SPI driver (Teensy 4.x resolves to SPI_UNIFIED)
    --uart         Test only UART driver
    --lcd          Test only LCD_CLOCKLESS driver (ESP32-S3 only, replaces misnamed I2S)
    --lcd-spi      Test only LCD_SPI driver (ESP32-S3 only, APA102/SK9822)
    --lcd-rgb      Test only LCD RGB driver (ESP32-P4 only)
    --object-fled  Test only ObjectFLED DMA driver (Teensy 4.x)
    --flexio [0|1] Deprecated alias for --flex-io; default 0, 1 enables it
    --lpuart       Deprecated alias for --uart; emits a warning
    --all          Test all currently implemented drivers

Strip Size Configuration:
  Configure LED strip sizes for autoresearch testing via JSON-RPC:
    --strip-sizes <preset or custom>   Set strip sizes (preset or comma-separated counts)

  Presets (shortcuts for common configurations):
    tiny    - 10, 100 LEDs
    small   - 100, 500 LEDs (default)
    medium  - 300, 1000 LEDs
    large   - 500, 3000 LEDs
    xlarge  - 1000, 5000 LEDs (high-memory devices only)

  Custom arrays (comma-separated LED counts):
    --strip-sizes 100,300         Test with 100 and 300 LED strips
    --strip-sizes 100,300,1000    Test with 100, 300, and 1000 LED strips
    --strip-sizes 500             Test with single 500 LED strip

Lane Configuration:
  Configure number of lanes for autoresearch testing via JSON-RPC:
    --lanes <N or MIN-MAX>   Set lane count or range
    --lane-counts <LED1,LED2,...>  Set per-lane LED counts (comma-separated)

  Examples:
    --lanes 2          Test with exactly 2 lanes
    --lanes 1-4        Test with 1 to 4 lanes (tests all combinations)
    --lane-counts 100,200,300  3 lanes with 100, 200, 300 LEDs per lane
    Default: 1 lane; valid range: 1-16 lanes

Color Pattern Configuration:
  Configure custom color pattern for autoresearch testing:
    --color-pattern <HEX>  Set RGB color pattern (hex format: RRGGBB or 0xRRGGBB)

  Examples:
    --color-pattern ff00aa      Custom color (pink)
    --color-pattern 0x00ff00    Custom color (green)

Exit Codes:
  0   Success (all patterns found, no failures)
  1   Failure (missing patterns, ERROR detected, or compilation/upload failed)
  130 User interrupt (Ctrl+C)

See Also:
  - examples/AutoResearch/AutoResearch.ino - AutoResearch sketch documentation
  - AGENTS.md Section "Live Device Testing (AI Agents)" - Usage guidelines
        """,
        )

        # Positional argument for environment
        parser.add_argument(
            "environment_positional",
            nargs="?",
            help="Board environment to build (e.g., esp32s3, esp32dev). If omitted, auto-detects from attached device.",
        )

        # Driver selection flags
        driver_group = parser.add_argument_group(
            "Driver Selection (optional — omit for GPIO-only mode)"
        )
        driver_group.add_argument(
            "--parlio",
            action="store_true",
            help="Test only PARLIO driver",
        )
        driver_group.add_argument(
            "--rmt",
            action="store_true",
            help="Test only RMT driver",
        )
        driver_group.add_argument(
            "--spi",
            action="store_true",
            help="Test only SPI driver (Teensy 4.x resolves to SPI_UNIFIED)",
        )
        driver_group.add_argument(
            "--rp-spi-loopback",
            action="store_true",
            help="RP2040/RP2350: fixed SPI0/SPI1 DMA byte-loopback "
            + "through the channel engine; requires MOSI-to-MISO jumper.",
        )
        driver_group.add_argument(
            "--rp-spi-index",
            type=int,
            choices=(0, 1),
            default=0,
            help="RP fixed SPI instance for --rp-spi-loopback (default: 0).",
        )
        driver_group.add_argument(
            "--rp-spi-public-api",
            action="store_true",
            help="RP2040/RP2350: verify APA102/SK9822 through FastLED.addLeds() on SPI1.",
        )
        driver_group.add_argument(
            "--rp-spi-chipset",
            choices=("apa102", "sk9822"),
            default=None,
            help="Chipset for --rp-spi-public-api (default: apa102).",
        )
        driver_group.add_argument(
            "--uart",
            action="store_true",
            help="Test only UART driver (LPC845: UART DMA clockless RX-DMA loopback)",
        )
        driver_group.add_argument(
            "--bitbang",
            action="store_true",
            help=(
                "Test only the portable GPIO bit-bang driver (Bus::BIT_BANG). "
                "This is AUTO's last-resort fallback on every platform, so it "
                "is the one driver that must keep working when the hardware "
                "engines are all claimed."
            ),
        )
        driver_group.add_argument(
            "--rp-uart-index",
            type=int,
            choices=(0, 1),
            default=0,
            help="RP UART engine for --uart on RP2040/RP2350 (default: 0).",
        )
        driver_group.add_argument(
            "--lcd",
            action="store_true",
            help="Test only LCD_CLOCKLESS driver (ESP32-S3, clockless via LCD_CAM I80; replaces misnamed I2S)",
        )
        driver_group.add_argument(
            "--worker-core",
            choices=("auto", "0", "1", "any", "calling"),
            help="Validate LCD worker affinity under competing Core-0 task load (use with --lcd).",
        )
        driver_group.add_argument(
            "--lcd-spi",
            action="store_true",
            help="Test only LCD_SPI driver (ESP32-S3, APA102/SK9822 via LCD_CAM I80)",
        )
        driver_group.add_argument(
            "--lcd-rgb",
            action="store_true",
            help="Test only LCD RGB driver (ESP32-P4 only)",
        )
        driver_group.add_argument(
            "--object-fled",
            action="store_true",
            help="Test only ObjectFLED DMA driver (Teensy 4.x only)",
        )
        driver_group.add_argument(
            "--flex-io",
            action="store_true",
            help=(
                "Test FlexIO clockless (Teensy 4.x; requires --tx-pin in {6-13,32}) "
                "or RP PIO clockless (RP2040/RP2350)"
            ),
        )
        driver_group.add_argument(
            "--rp-engine-index",
            dest="rp_pio_index",
            type=int,
            choices=(0, 1, 2),
            default=None,
            help=(
                "RP PIO engine for --flex-io; PIO2 requires RP2350 "
                "(default: 1, or 0 with --legacy since legacy templates bind PIO0)."
            ),
        )
        driver_group.add_argument(
            "--rp-engine-both",
            dest="rp_pio_both",
            action="store_true",
            help="RP2040/RP2350: select PIO0 and PIO1 together (requires --flex-io --parallel).",
        )
        driver_group.add_argument(
            "--flexio",
            dest="flexio_alias",
            nargs="?",
            const="0",
            choices=("0", "1"),
            default=None,
            help="Deprecated numeric alias for --flex-io; default 0, pass 1 to enable",
        )
        driver_group.add_argument(
            "--lpuart",
            action="store_true",
            help="Deprecated alias for --uart; emits a warning and will be removed after the transition",
        )
        driver_group.add_argument(
            "--all",
            action="store_true",
            help="Test all currently implemented drivers (Teensy 4.x: --object-fled --flex-io)",
        )
        memory_group = driver_group.add_mutually_exclusive_group()
        memory_group.add_argument(
            "--driver-binding",
            choices=("typed", "runtime"),
            help="Measure cold driver registration and steady heap through the public Channel API",
        )
        memory_group.add_argument(
            "--spi-streaming",
            action="store_true",
            help="ESP32-S3 native SPI2 APA102/SK9822 memory and full-frame SPI3-slave loopback",
        )
        parser.add_argument(
            "--spi-direct",
            action="store_true",
            help="With --spi-streaming: capture ESP32SPIOutput (channel API off) instead of the channel driver",
        )
        parser.add_argument(
            "--define",
            action="append",
            metavar="NAME[=VALUE]",
            help="Extra compile define for the staged build (repeatable), e.g. --define FASTLED_FORCE_SOFTWARE_SPI",
        )
        driver_group.add_argument(
            "--spi-provider",
            action="store_true",
            help="Test optional Arduino SPI sharing through staged ESP32 AutoResearch",
        )
        driver_group.add_argument(
            "--spi-provider-native",
            action="store_true",
            help="Test native SPI DMA lifetime instead; requires --spi-provider",
        )
        driver_group.add_argument(
            "--usb-console",
            action="store_true",
            help="Validate the ESP32 native USB console route on hardware (explicit env and port)",
        )
        driver_group.add_argument(
            "--embedded-fs",
            action="store_true",
            help="Test native ESP32 embedded storage through staged AutoResearch RPC",
        )
        driver_group.add_argument(
            "--embedded-fs-provider",
            action="store_true",
            help="Use the explicit Arduino LittleFS provider in the embedded-storage test",
        )
        driver_group.add_argument(
            "--embedded-fs-format-fixture",
            action="store_true",
            help="Allow formatting an unmountable test filesystem; requires --embedded-fs",
        )
        driver_group.add_argument(
            "--simd",
            action="store_true",
            help="Test SIMD operations only (no LED drivers)",
        )
        driver_group.add_argument(
            "--coroutine",
            action="store_true",
            help="Test coroutine/task creation, stop, and await (no LED drivers needed)",
        )
        driver_group.add_argument(
            "--math",
            action="store_true",
            help="Run on-device fl::exp accuracy (ulp vs libm) and speed benchmark (#4288)",
        )
        driver_group.add_argument(
            "--fft",
            action="store_true",
            help="Run on-device CQ_OCTAVE FFT per-frame time and heap benchmark (#4540)",
        )
        driver_group.add_argument(
            "--ieee754",
            action="store_true",
            help="Run on-device integer IEEE 754 decimal codec verification (#3039)",
        )
        driver_group.add_argument(
            "--mp3",
            action="store_true",
            help=(
                "Run on-device fixed-point MP3 decoder verification: a Layer I "
                "and a Layer III stream decoded bit-exactly against "
                "host-computed checksums (no LED drivers)"
            ),
        )
        driver_group.add_argument(
            "--rpc-smoke",
            action="store_true",
            help="Validate pin-free JSON-RPC discovery, health, payload, and error handling",
        )
        driver_group.add_argument(
            "--static-init",
            action="store_true",
            help="Verify ESP32 concurrent local-static initialization with LTO (#4994); no wiring",
        )
        parser.add_argument(
            "--static-init-no-lto",
            action="store_true",
            help="Use --static-init without LTO as a control",
        )
        driver_group.add_argument(
            "--watchdog-soak",
            action="store_true",
            help="Exercise deliberateHang watchdog recovery and post-reset RPC smoke",
        )
        driver_group.add_argument(
            "--perf-wave2d",
            type=str,
            default=None,
            metavar="WxH",
            help=(
                "Run the Wave2D perf benchmark (meta #3113 Task 1). "
                "Argument is grid size 'WxH', e.g. '32x32' or '64x64'. "
                "Chains perfProbe* sanity probes before wave2dPerf; "
                "marks results UNTRUSTED if probes fail."
            ),
        )
        driver_group.add_argument(
            "--parallel",
            action="store_true",
            help="Test multiple drivers in parallel (e.g., --parlio --lcd-rgb --parallel --lanes 1)",
        )

        # Network autoresearch modes
        net_group = parser.add_argument_group(
            "Network AutoResearch (ESP32 WiFi + HTTP)",
            "Test ESP32 WiFi soft AP and HTTP server/client functionality.",
        )
        net_group.add_argument(
            "--net-server",
            action="store_true",
            help="ESP32 starts WiFi AP + HTTP server; host connects and validates endpoints",
        )
        net_group.add_argument(
            "--net-client",
            action="store_true",
            help="ESP32 starts WiFi AP; host starts HTTP server; ESP32 fetches from host",
        )
        net_group.add_argument(
            "--net",
            action="store_true",
            help="Self-contained loopback test: ESP32 starts HTTP server, then GETs localhost (no WiFi needed)",
        )
        net_group.add_argument(
            "--net-peer",
            action="store_true",
            help=(
                "Deploy RP2350W and ESP32-C6 to explicit ports, then validate "
                "device-to-device WiFi and HTTP without changing host WiFi"
            ),
        )
        net_group.add_argument(
            "--peer-environment",
            default="esp32c6",
            help="Companion board for --net-peer (currently esp32c6 only)",
        )
        net_group.add_argument(
            "--peer-upload-port",
            help=(
                "Port of the --net-peer companion board, as a node path or "
                "SER=<usb serial>"
            ),
        )

        # OTA autoresearch mode
        ota_group = parser.add_argument_group(
            "OTA AutoResearch (ESP32 WiFi + OTA HTTP)",
            "Test ESP32 OTA (Over-The-Air) firmware update web interface.",
        )
        ota_group.add_argument(
            "--ota",
            action="store_true",
            help="ESP32 starts WiFi AP + OTA HTTP server; host validates auth and update endpoints",
        )

        # BLE autoresearch mode
        ble_group = parser.add_argument_group(
            "BLE AutoResearch (ESP32 BLE GATT)",
            "Test ESP32 BLE GATT server with JSON-RPC ping/pong over BLE.",
        )
        ble_group.add_argument(
            "--ble",
            action="store_true",
            help="ESP32 starts BLE GATT server; host connects via Bleak and validates ping/pong",
        )
        ble_group.add_argument(
            "--ble-lifecycle",
            action="store_true",
            help="With --ble: ping again after a disconnect, and again after stopBle/startBle, without a reset",
        )

        # Decode autoresearch mode (host-only or device)
        decode_group = parser.add_argument_group(
            "Decode AutoResearch",
            "Test codec decoding of a local file or URL. "
            "Without --env: runs host-only C++ test. "
            "With --env: sends file to device via JSON-RPC for on-device decoding.",
        )
        decode_group.add_argument(
            "--decode",
            type=str,
            default=None,
            metavar="PATH_OR_URL",
            help="Decode a media file (local path or URL). Supported: .mp4 .mpeg .mpg .gif .jpg .jpeg .mp3 .webp",
        )

        # LPC845 SCT-RX bench (#3021 Phase 1). Mirrors --flex-io / --object-fled
        # in shape but routes through the LPC bring-up sketch's pinToggleRx RPC.
        lpc_group = parser.add_argument_group(
            "LPC AutoResearch (SCT-RX)",
            "Hardware-bench tests for the LPC845 SCT input-capture RX backend.",
        )
        lpc_group.add_argument(
            "--pin-toggle-rx",
            action="store_true",
            help="LPC845-only: bit-bang TX → SCT-RX pin-toggle loopback "
            "(closes Phase 1 of FastLED #3021). Requires a jumper from "
            "--tx-pin (default P0_10) to --rx-pin (default P0_11).",
        )
        lpc_group.add_argument(
            "--ws2812-loopback",
            action="store_true",
            help="LPC845-only: WS2812 byte-match loopback via "
            "FastLED.show() (bit-bang TX) → SCT input-capture RX "
            "(FastLED #3021 Phase 2). The LPC845 low-memory sketch binds "
            "the RPC automatically.",
        )
        lpc_group.add_argument(
            "--pwm-dma-cl",
            action="store_true",
            help="LPC845-only: channels-API SCT+DMA clockless engine self-"
            "loopback (FastLED #3468). Drives `ChannelEngineLpcSctDma` "
            "through `BusTraits<Bus::BIT_BANG>::instance()` and captures "
            "the wire via `LpcSctRxChannel` on --rx-pin for a byte-match "
            "readback. Requires a jumper from --tx-pin (data) to --rx-pin. "
            "Mutually exclusive with --ws2812-loopback (both target the "
            "same SCT peripheral).",
        )
        lpc_group.add_argument(
            "--dma-spi",
            action="store_true",
            help="LPC845-only SPI+DMA async driver bench (FastLED "
            "#3456, Phase 1 of #3453). Drives `ARMHardwareSPIOutputDMA<>` "
            "and reports (a) single-shot transfer timing, (b) beacon-"
            "toggle count during overlap to affirmatively prove CPU is "
            "free during DMA, (c) SCK rate measurement via wall clock. "
            "Mutually exclusive with --pwm-dma-cl (both claim DMA0 "
            "channels and the LowMemory flash budget doesn't fit both). "
            "LPC804 not supported — silicon has no DMA peripheral (see "
            "agents/docs/peripheral-existence.md).",
        )
        lpc_group.add_argument(
            "--dma-uart",
            action="store_true",
            help="LPC845-only async UART TX bench (#3453 follow-up). "
            "Drives `ARMHardwareUARTOutputDMA<>` — USART1 TX via DMA0 "
            "channel 3, chunks chained from the DMA completion ISR — "
            "while USART0 keeps serving the RPC console. Reports "
            "stream timing + beacon-toggle async proof. Mutually "
            "exclusive with --dma-spi / --pwm-dma-cl (flash budget).",
        )
        lpc_group.add_argument(
            "--test-fault-emit",
            action="store_true",
            help="LPC845-only fault-emission validation (#3302). Builds "
            "the gated low-memory fault RPCs, triggers intentional OOM "
            "and stack-blow faults, and asserts a FAULT diagnostic appears.",
        )
        lpc_description = lpc_group.description or ""
        lpc_group.description = (
            lpc_description
            + " Use the top-level --uart flag on LPC845 for the UART DMA "
            "clockless FastLED API loopback (#3611)."
        )

        # Standard options
        parser.add_argument(
            "--env",
            "-e",
            dest="environment",
            help="Board environment to build (optional, auto-detect if not provided)",
        )
        parser.add_argument(
            "--verbose",
            "-v",
            action="store_true",
            help="Enable verbose output",
        )
        parser.add_argument(
            "--skip-lint",
            action="store_true",
            help="Skip C++ linting phase (faster iteration, but may miss ISR errors)",
        )
        parser.add_argument(
            "--upload-port",
            "-p",
            help=(
                "Port to use for upload and monitoring: a node path "
                "(/dev/ttyUSB0, COM3) or SER=<usb serial>, which still finds "
                "the board after it is renumbered"
            ),
        )
        parser.add_argument(
            "--timeout",
            "-t",
            type=str,
            default=None,
            help=(
                "Timeout for monitor phase. Supports: plain number (seconds), "
                "'30s', '2m', '1h', '5000ms'. "
                "Default: 30s with a yellow advisory banner (FastLED #3309). "
                "Pass --no-timeout to disable."
            ),
        )
        parser.add_argument(
            "--no-timeout",
            action="store_true",
            help=(
                "Disable the monitor-phase timeout entirely. Use for debugger "
                "sessions or interactive bring-up where the device may legitimately "
                "stay quiet for a long time. Suppresses the default-timeout banner. "
                "FastLED #3309."
            ),
        )
        parser.add_argument(
            "--project-dir",
            "-d",
            type=Path,
            default=Path.cwd(),
            help="Project directory (default: current directory)",
        )

        # Pattern overrides (for advanced usage)
        pattern_group = parser.add_argument_group(
            "Pattern Overrides (advanced)",
            "Override default autoresearch patterns. Use with caution.",
        )
        pattern_group.add_argument(
            "--no-expect",
            action="store_true",
            help="Clear default --expect patterns (use custom only)",
        )
        pattern_group.add_argument(
            "--no-fail-on",
            action="store_true",
            help="Clear default --fail-on pattern (use custom only)",
        )
        pattern_group.add_argument(
            "--expect",
            "-x",
            action="append",
            dest="expect_keywords",
            help="Add custom regex pattern that must be matched by timeout for exit 0 (can be specified multiple times)",
        )
        pattern_group.add_argument(
            "--fail-on",
            "-f",
            action="append",
            dest="fail_keywords",
            help="Add custom regex pattern that triggers immediate termination + exit 1 (can be specified multiple times)",
        )

        # Pin configuration
        pin_group = parser.add_argument_group(
            "Pin Configuration",
            "Override default TX/RX pins (platform-specific defaults otherwise).",
        )
        pin_group.add_argument(
            "--tx-pin",
            type=int,
            help="Override TX pin number (FastLED driver output)",
        )
        pin_group.add_argument(
            "--lane-pins",
            help="Explicit comma-separated TX pin per lane; requires --tx-pin matching lane 0 and --rx-pin outside the list.",
        )
        pin_group.add_argument(
            "--rx-pin",
            type=int,
            help="Override RX pin number (RMT receiver input)",
        )
        pin_group.add_argument(
            "--auto-discover-pins",
            action="store_true",
            default=True,
            help="Auto-discover connected pin pairs (default: True)",
        )
        pin_group.add_argument(
            "--no-auto-discover-pins",
            action="store_true",
            help="Disable auto-discovery of connected pins",
        )
        pin_group.add_argument(
            "--contaminate-tx-mux",
            action="store_true",
            help=(
                "Before runSingleTest, remux the selected TX pin through "
                "analogWrite() so ObjectFLED must reclaim GPIO mux mode."
            ),
        )

        # Build system selection
        parser.add_argument(
            "--use-fbuild",
            action="store_true",
            help="Deprecated compatibility flag; fbuild is always used for board builds",
        )
        parser.add_argument(
            "--no-fbuild",
            action="store_true",
            help="Deprecated compatibility flag; ignored because fbuild is always used",
        )
        parser.add_argument(
            "--clean",
            action="store_true",
            help="Clean build before compiling (removes cached build artifacts)",
        )
        parser.add_argument(
            "--skip-schema",
            action="store_true",
            help="Skip RPC schema validation (saves 2-5s per cycle)",
        )
        parser.add_argument(
            "--quiet",
            "-q",
            action="store_true",
            help="Minimal output for AI agents (~15 lines). Verbose output goes to .autoresearch_last.log",
        )

        # Strip size configuration
        strip_size_group = parser.add_argument_group(
            "Strip Size Configuration",
            "Configure LED strip sizes for autoresearch testing.",
        )
        strip_size_group.add_argument(
            "--strip-sizes",
            type=str,
            metavar="PRESET or SIZE1,SIZE2,...",
            help="Strip sizes: preset name (tiny/small/medium/large/xlarge) OR comma-separated LED counts (e.g., '100,300,1000')",
        )

        # Lane configuration
        lane_group = parser.add_argument_group(
            "Lane Configuration",
            "Configure number of lanes for autoresearch testing.",
        )
        lane_group.add_argument(
            "--lanes",
            type=str,
            metavar="N or MIN-MAX",
            help="Lane count: single number (e.g., '2') or range (e.g., '1-4'). Valid range: 1-16",
        )
        lane_group.add_argument(
            "--lane-counts",
            type=str,
            metavar="LED1,LED2,...",
            help="Per-lane LED counts (comma-separated, e.g., '100,200,300' for 3 lanes with different counts)",
        )

        # Color pattern configuration
        color_group = parser.add_argument_group(
            "Color Pattern Configuration",
            "Configure custom color pattern for autoresearch testing.",
        )
        color_group.add_argument(
            "--color-pattern",
            type=str,
            metavar="HEX",
            help="RGB color pattern in hex format (e.g., 'ff00aa' or '0x00ff00')",
        )

        # Legacy API testing
        parser.add_argument(
            "--legacy",
            action="store_true",
            help=(
                "Test using the legacy template addLeds API instead of the "
                "Channel API (WS2812B<PIN> by default; WS2814<PIN> or "
                "WS2818<PIN> when selected). Supports consecutive TX pins "
                "0-8; pin "
                "22 is single-lane for the current ObjectFLED loopback."
            ),
        )
        parser.add_argument(
            "--legacy-mixed-timings",
            action="store_true",
            help=(
                "With --legacy, alternate WS2812B/SK6812 template chipsets "
                "across lanes to exercise multiple ObjectFLED timing groups. "
                "Requires multi-lane historical TX pins 0-8."
            ),
        )
        parser.add_argument(
            "--legacy-rgbw-small-counts",
            action="store_true",
            help=(
                "With --legacy, run RGBW 1, 2, 3, and 4 LED cases to cover "
                "small-count ObjectFLED RGBW overflow regressions."
            ),
        )

        # Chipset selection
        parser.add_argument(
            "--chipset",
            choices=["ws2812", "ws2814", "ws2818", "ucs7604", "ws2811-400"],
            default=None,
            help=(
                "Chipset to use for autoresearch (default: ws2812). "
                "ws2814 requires --legacy and exercises automatic RGBW output; "
                "ws2818 requires --legacy and exercises its RGB backup-input "
                "chipset timing; "
                "ucs7604 uses UCS7604-800KHZ timing with 16-bit encoding; "
                "ws2811-400 uses 400 kHz (2500 ns) timing, which is the only "
                "geometry the RP PL011 can reach over UART."
            ),
        )

        # Multi-frame capture (second-frame degradation detection)
        parser.add_argument(
            "--frames",
            type=int,
            default=None,
            metavar="N",
            help="Consecutive back-to-back show()/capture cycles per pattern (1-16). "
            "Exposes second-frame degradation bugs (e.g., SPI driver zeroing its "
            "DMA buffer after first show). Default: 2 for --spi, 1 otherwise. "
            "See issues #2254, #2288.",
        )

        parser.add_argument(
            "--spi-gap",
            action="store_true",
            help="ESP32 --spi: after the normal tests, measure the idle time "
            "between the DMA chunks of frames longer than 682 LEDs, and fail if "
            "it reaches the WS2812 reset time. Needs a TX-to-RX jumper.",
        )
        parser.add_argument(
            "--wifi-load",
            action="store_true",
            help="With --spi-gap: measure again with a SoftAP up and channel "
            "scans running.",
        )

        parser.add_argument(
            "--wire-check",
            action="store_true",
            help="ESP32 --parlio: after the normal tests, compare frames of up "
            "to 2,720 LEDs bit by bit on the wire and report the longest LOW "
            "inside them. Reads the TX pin itself, so it needs no jumper.",
        )

        parser.add_argument(
            "--max-power-mw",
            type=_parse_power_budgets,
            default=None,
            metavar="MW[,MW...]",
            help="Run each test once per power budget with "
            "FastLED.setMaxPowerInMilliWatts(MW) and dithering off, and check "
            "the captured wire against the limiter's brightness "
            "(e.g. '100,500,1000,3000,100000'). One RGB clockless lane only. "
            "See issue #5139.",
        )

        timing_group = parser.add_argument_group(
            "Tight Timing Metric",
            "Measure show()+wait() latency against expected LED wire time.",
        )
        timing_group.add_argument(
            "--tight-timing",
            action="store_true",
            help="Add the tight timing metric to each runSingleTest response and fail if it exceeds the overhead budget.",
        )
        timing_group.add_argument(
            "--tight-timing-iterations",
            type=int,
            default=8,
            metavar="N",
            help="Number of steady-state show()+wait() samples for --tight-timing (default: 8).",
        )
        timing_group.add_argument(
            "--tight-timing-max-overhead-us",
            type=int,
            default=2000,
            metavar="US",
            help="Maximum allowed max(show()+wait()-wire_time) overhead for --tight-timing (default: 2000us).",
        )

        parsed = parser.parse_args(argv)

        if parsed.use_fbuild or parsed.no_fbuild:
            flag = "--no-fbuild" if parsed.no_fbuild else "--use-fbuild"
            print(
                f"warning: {flag} is deprecated and has no effect; "
                "fbuild is always used for board builds.",
                file=sys.stderr,
            )

        if parsed.lpuart:
            print(
                "warning: --lpuart is deprecated; use --uart. "
                "Treating --lpuart as --uart for this run.",
                file=sys.stderr,
            )
            parsed.uart = True

        if parsed.flexio_alias is not None:
            if parsed.flexio_alias == "1":
                print(
                    "warning: --flexio is deprecated; use --flex-io. "
                    "Treating --flexio 1 as --flex-io for this run.",
                    file=sys.stderr,
                )
                parsed.flex_io = True
            else:
                print(
                    "warning: --flexio is deprecated; omit it or use "
                    "--flex-io to enable FlexIO.",
                    file=sys.stderr,
                )

        if parsed.static_init:
            # Standalone probes share the benchmark exclusions, except for
            # this probe's own mode and non-LTO control switch.
            conflicts = [
                name
                for name in memory_bench_conflicts(parsed)
                if name not in ("static_init", "static_init_no_lto")
            ]
            conflicts.extend(
                name
                for name in (
                    "driver_binding",
                    "spi_streaming",
                    "chipset",
                    "rp_spi_chipset",
                    "contaminate_tx_mux",
                )
                if (value := getattr(parsed, name)) is not None and value is not False
            )
            if conflicts:
                parser.error(
                    "Run --static-init separately from other modes or workloads: "
                    + ", ".join("--" + name.replace("_", "-") for name in conflicts)
                )

        bench_values: dict[str, object] = vars(parsed)
        spi_direct = bench_values["spi_direct"] is True
        spi_gap = bench_values["spi_gap"] is True
        wifi_load = bench_values["wifi_load"] is True
        if spi_gap and not bench_values["spi"]:
            parser.error("--spi-gap requires --spi")
        if wifi_load and not spi_gap:
            parser.error("--wifi-load requires --spi-gap")
        wire_check = bench_values["wire_check"] is True
        if wire_check and not bench_values["parlio"]:
            parser.error("--wire-check requires --parlio")
        if wire_check or spi_gap:
            skipping = [
                name
                for name in SKIPS_DRIVER_TESTS_FLAGS
                if bench_values.get(name) not in (None, False)
            ]
            if skipping:
                parser.error(
                    f"--{'wire-check' if wire_check else 'spi-gap'} would not run with: "
                    + ", ".join("--" + name.replace("_", "-") for name in skipping)
                )
        ble_lifecycle = bench_values["ble_lifecycle"] is True
        if spi_direct and not bench_values["spi_streaming"]:
            parser.error("--spi-direct requires --spi-streaming")
        if ble_lifecycle and not bench_values["ble"]:
            parser.error("--ble-lifecycle requires --ble")

        if parsed.driver_binding or parsed.spi_streaming:
            conflicts = memory_bench_conflicts(parsed)
            # Inspect raw optional values before restoring the normal defaults:
            # explicitly requesting even the default chipset would be ignored
            # by the fixed memory workload.
            conflicts.extend(
                name
                for name in ("chipset", "rp_spi_chipset")
                if getattr(parsed, name) is not None
            )
            if conflicts:
                parser.error(
                    "Run memory benches separately from other test modes: "
                    + ", ".join("--" + name.replace("_", "-") for name in conflicts)
                )

        values: dict[str, object] = vars(parsed)
        port_selector = _optional_str(values["upload_port"])
        peer_port_selector = _optional_str(values["peer_upload_port"])
        try:
            upload_port = resolve_port_selector(port_selector)
            peer_upload_port = resolve_port_selector(peer_port_selector)
        except ValueError as exc:
            parser.error(str(exc))

        # Convert argparse.Namespace to Args dataclass
        return Args(
            environment_positional=parsed.environment_positional,
            parlio=parsed.parlio,
            rmt=parsed.rmt,
            spi=parsed.spi,
            uart=parsed.uart,
            bitbang=parsed.bitbang,
            lcd=parsed.lcd,
            worker_core=parsed.worker_core,
            lane_pins=parsed.lane_pins,
            lcd_spi=parsed.lcd_spi,
            lcd_rgb=parsed.lcd_rgb,
            object_fled=parsed.object_fled,
            flex_io=parsed.flex_io,
            lpuart=False,
            all=parsed.all,
            simd=parsed.simd,
            coroutine=parsed.coroutine,
            ieee754=parsed.ieee754,
            math=parsed.math,
            fft=parsed.fft,
            mp3=parsed.mp3,
            embedded_fs=parsed.embedded_fs,
            usb_console=parsed.usb_console,
            embedded_fs_provider=parsed.embedded_fs_provider,
            embedded_fs_format_fixture=parsed.embedded_fs_format_fixture,
            spi_provider=parsed.spi_provider,
            spi_provider_native=parsed.spi_provider_native,
            driver_binding=parsed.driver_binding,
            spi_streaming=parsed.spi_streaming,
            spi_direct=spi_direct,
            rpc_smoke=parsed.rpc_smoke,
            static_init=parsed.static_init,
            static_init_no_lto=parsed.static_init_no_lto,
            watchdog_soak=parsed.watchdog_soak,
            perf_wave2d=parsed.perf_wave2d,
            environment=parsed.environment,
            verbose=parsed.verbose,
            skip_lint=parsed.skip_lint,
            upload_port=upload_port,
            upload_serial=parse_serial_selector(port_selector),
            timeout=parsed.timeout,
            project_dir=parsed.project_dir,
            no_expect=parsed.no_expect,
            no_fail_on=parsed.no_fail_on,
            expect_keywords=parsed.expect_keywords,
            fail_keywords=parsed.fail_keywords,
            tx_pin=parsed.tx_pin,
            rx_pin=parsed.rx_pin,
            auto_discover_pins=parsed.auto_discover_pins
            and not parsed.no_auto_discover_pins,
            contaminate_tx_mux=parsed.contaminate_tx_mux,
            use_fbuild=parsed.use_fbuild,
            no_fbuild=parsed.no_fbuild,
            clean=parsed.clean,
            skip_schema=parsed.skip_schema,
            quiet=parsed.quiet,
            strip_sizes=parsed.strip_sizes,
            lanes=parsed.lanes,
            lane_counts=parsed.lane_counts,
            color_pattern=parsed.color_pattern,
            legacy=parsed.legacy,
            legacy_mixed_timings=parsed.legacy_mixed_timings,
            legacy_rgbw_small_counts=parsed.legacy_rgbw_small_counts,
            chipset=parsed.chipset or "ws2812",
            net_server=parsed.net_server,
            net_client=parsed.net_client,
            net=parsed.net,
            net_peer=parsed.net_peer,
            peer_environment=parsed.peer_environment,
            peer_upload_port=peer_upload_port,
            peer_upload_serial=parse_serial_selector(peer_port_selector),
            ota=parsed.ota,
            ble=parsed.ble,
            ble_lifecycle=ble_lifecycle,
            parallel=parsed.parallel,
            decode=parsed.decode,
            pin_toggle_rx=parsed.pin_toggle_rx,
            ws2812_loopback=parsed.ws2812_loopback,
            pwm_dma_cl=parsed.pwm_dma_cl,
            dma_spi=parsed.dma_spi,
            dma_uart=parsed.dma_uart,
            rp_spi_loopback=parsed.rp_spi_loopback,
            rp_spi_index=parsed.rp_spi_index,
            rp_spi_public_api=parsed.rp_spi_public_api,
            rp_spi_chipset=parsed.rp_spi_chipset or "apa102",
            rp_uart_index=parsed.rp_uart_index,
            rp_pio_index=parsed.rp_pio_index,
            rp_pio_both=parsed.rp_pio_both,
            test_fault_emit=parsed.test_fault_emit,
            frames=parsed.frames,
            max_power_mw=parsed.max_power_mw,
            spi_gap=spi_gap,
            wifi_load=wifi_load,
            wire_check=wire_check,
            tight_timing=parsed.tight_timing,
            tight_timing_iterations=parsed.tight_timing_iterations,
            tight_timing_max_overhead_us=parsed.tight_timing_max_overhead_us,
            define=tuple(parsed.define or ()),
        )
