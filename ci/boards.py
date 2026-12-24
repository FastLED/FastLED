# dataclasses

import json
from copy import deepcopy
from dataclasses import dataclass, replace
from typing import Any


# An open source version of the esp-idf 5.1 platform for the ESP32 that
# gives esp32 boards the same build environment as the Arduino 2.3.1+.

# Set to a specific release, we may want to update this in the future.
ESP32_IDF_5_1_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32/releases/download/51.03.04/platform-espressif32.zip"

# TODO: Upgrade toolkit to 5.3
ESP32_IDF_5_3_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32/releases/download/53.03.10/platform-espressif32.zip"
ESP32_IDF_5_4_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32/releases/download/54.03.20/platform-espressif32.zip"
ESP32_IDF_5_5_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32/releases/download/55.03.34/platform-espressif32.zip"
ESP32_IDF_5_5_1_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32/releases/download/55.03.35/platform-espressif32.zip"
ESP32_IDF_5_5_5_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32/releases/download/55.03.311/platform-espressif32.zip"
# Arduino 4 on ESP-IDF 6: pioarduino 61.04.00-RC1 release (FastLED#4827,
# FastLED#3516). Bump to the final 61.04.x tag when pioarduino cuts it.
ESP32_IDF_6_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32/releases/download/61.04.00-RC1/platform-espressif32.zip"
ESP32_IDF_LATEST_PIOARDUINO = ESP32_IDF_5_5_1_PIOARDUINO

ESP32_IDF_LATEST_PIOARDUINO = (
    "https://github.com/pioarduino/platform-espressif32.git#develop"
)
# Registry spec for the upstream espressif32 platform release 4.4.0 (IDF 4.4).
ESP32_IDF_4_4_LATEST = "espressif32@4.4.0"
APOLLO3_2_2_0 = "https://github.com/nigelb/platform-apollo3blue"
# Top of trunk.
# ESP32_IDF_5_1_PIOARDUINO = "https://github.com/pioarduino/platform-espressif32"

# Old fork that we were using
# ESP32_IDF_5_1_PIOARDUINO = "https://github.com/zackees/platform-espressif32#Arduino/IDF5"

# ALL is auto-populated by Board.__post_init__ for every board declared with
# add_board_to_all left at its default. Clones, create_board()'s unknown-board
# fallbacks and test fixtures pass False and stay out.
# Memory-tier board names (see Board.memory_class). Every name must be a
# registered Board or a host pseudo-board (ci/tests/test_board_memory_tiers.py).
TINY_MEMORY_BOARDS: frozenset[str] = frozenset(
    {
        "attiny85",  # 512B RAM
        "attiny88",  # 512B RAM
        "attiny4313",  # 256B RAM
        "attiny1604",  # 1KB RAM (ATtinyxy4)
        "digispark-tiny",  # 512B RAM
        "atmega8a",  # 1KB RAM
        "ch32v003",  # 2KB RAM, ~870B left after the Arduino core
    }
)

LOW_MEMORY_BOARDS: frozenset[str] = frozenset(
    {
        "uno",
        "nano",
        "nano_every",
        "leonardo",
        "attiny1616",  # 2KB RAM (ATtinyxy6) — has room for standard sketches
        "teensylc",
        "teensy30",
        "teensy31",
        "teensy32",
        "stm32f103c8",
        "stm32f103cb",
        "stm32f103tb",
        "esp8266",
        "uno_r4_wifi",
        # uno_r4_minima: no Board yet (fbuild's Renesas core lacks its bsp_api.h);
        # its renesas-ra platform already classifies it as low memory.
    }
)

HUGE_MEMORY_BOARDS: frozenset[str] = frozenset(
    {
        "teensy35",
        "teensy36",
        "teensy40",
        "teensy41",
        "native",
        "web",
    }
)

ALL: list["Board"] = []


class Auto:
    pass


@dataclass
class Board:
    board_name: str
    real_board_name: str | None = None
    platform: str | None = None
    platform_packages: str | None = None
    framework: str | None = None
    board_build_mcu: str | None = None
    board_build_core: str | None = None
    # Size of the LittleFS/SPIFFS partition (e.g. "1.5m"), emitted as
    # `board_build.filesystem_size`. Wired through both ini emitters; no board
    # sets it yet.
    board_build_filesystem_size: str | None = None
    board_build_flash_size: str | None = (
        None  # Flash size for ESP32 boards (e.g., '4MB')
    )
    board_build_options: dict[str, str] | None = None
    lib_deps: list[str] | None = None
    build_flags: list[str] | None = None  # Reserved for future use.
    build_unflags: list[str] | None = None  # New: unflag options
    defines: list[str] | None = None
    customsdk: str | None = None
    # ESP32 partition-table CSV name (e.g. "huge_app.csv"), emitted as
    # `board_build.partitions`. Set by several boards whose app exceeds the
    # default 1.25MB app partition.
    board_partitions: str | None = None
    no_board_spec: bool = (
        False  # For platforms like 'native' that don't need a board specification
    )
    add_board_to_all: bool = True
    lib_compat_mode: str | None = (
        None  # Library compatibility mode (e.g., 'off' for native platform)
    )
    lib_ldf_mode: str | None = (
        None  # Library Dependency Finder mode (e.g., 'chain+' for enhanced dependency finding)
    )
    lib_ignore: list[str] | None = (
        None  # Libraries to ignore during compilation (e.g., ['I2S'] for UNO R4 WiFi)
    )
    extra_scripts: list[str] | None = (
        None  # Custom build scripts to run (e.g., ['pre:script.py'] for pre-build hooks)
    )
    # Serial monitor filters (e.g., ["default", "esp32_exception_decoder"]).
    # ESP32-family boards auto-default to ["default", "esp32_exception_decoder"]
    # in to_project_ini() when this is left None — see #3274 Phase 1. Set to
    # [] to suppress the auto-default; set to a custom list to override.
    monitor_filters: list[str] | None = None
    # Opt-in for GCC -fopt-info-all -> optimization_report.txt. Default OFF
    # because the file accumulates across every example in the matrix and can
    # exceed 100 MB on no-LTO boards with a large sketch set (nrf52840 with
    # the Adafruit BSP would overrun the GHA log buffer and shut the runner
    # down — see PR #2658). Set True when the board's workflow genuinely
    # needs the optimization-info dump for size/perf debugging.
    generate_optimization_report: bool = False
    # Set True on chips where Espressif's `SOC_PARLIO_SUPPORTED=1` (per
    # `components/soc/<chip>/include/soc/soc_caps.h`). The canonical chip
    # family list lives in `src/platforms/esp/32/drivers/parlio/bus_traits.h:6`
    # — keep these two lists in sync. When True, `to_project_ini()`
    # auto-prepends `_ESP32_PARLIO_BUILD_FLAGS` to `build_flags` so the PARLIO
    # TX ISR is pinned in IRAM and cache-safe (see #3271, #3304).
    parlio_capable: bool = False

    def __post_init__(self) -> None:
        # Check if framework is set, warn and auto-set to arduino if missing (except for native/stub platforms)
        if self.framework is None and not self._is_native_or_stub_platform():
            self.framework = "arduino"

        # Auto-detect and exclude problematic libraries based on environmental signals
        self._auto_detect_library_exclusions()

        # Honour the flag. This used to append unconditionally, which made
        # `add_board_to_all=False` mean nothing: `clone()` sets it, and
        # `create_board()` returns `board.clone()`, so every create_board call
        # anywhere in CI permanently appended one more entry to ALL. The
        # unknown-board fallback in create_board sets it too, so those ad-hoc
        # placeholders accumulated as well -- and the reverse-lookup loops in
        # create_board scan ALL, so a later lookup could match a placeholder
        # left behind by an earlier one. Registration is for boards declared in
        # this module.
        if self.add_board_to_all:
            ALL.append(self)

    def _is_native_or_stub_platform(self) -> bool:
        """Check if this is a native or stub platform that doesn't need a framework"""
        # Check for native platform
        if self.platform and (
            "native" in self.platform.lower() or "stub" in self.platform.lower()
        ):
            return True

        # Check for stub build flags
        if self.build_flags:
            for flag in self.build_flags:
                if "FASTLED_STUB" in flag or "PLATFORM_NATIVE" in flag:
                    return True

        # Check no_board_spec flag (typically used for native platforms)
        if self.no_board_spec:
            return True

        return False

    def _auto_detect_library_exclusions(self) -> None:
        """Automatically detect and exclude libraries known to be broken on this platform."""

        # Check for I2S library problems based on environmental signals
        if self._should_ignore_i2s_library():
            if not self.lib_ignore:
                self.lib_ignore = []
            if "I2S" not in self.lib_ignore:
                self.lib_ignore.append("I2S")

    def _should_ignore_i2s_library(self) -> bool:
        """Detect if I2S library should be ignored based on platform characteristics."""

        # Known problematic platforms - Renesas RA family
        if self.platform == "renesas-ra":
            return True

        # Known problematic board names
        problematic_boards = ["uno_r4_wifi", "uno_r4_minima"]
        if self.board_name in problematic_boards:
            return True

        # Check for specific defines that indicate I2S problems
        if self.defines:
            problematic_defines = [
                "ARDUINO_UNOR4_WIFI",
                "ARDUINO_UNOR4_MINIMA",
                "ARDUINO_ARCH_RENESAS",
                "ARDUINO_ARCH_RENESAS_UNO",
                "_RENESAS_RA_",
                "ARDUINO_FSP",
            ]
            for define in self.defines:
                # Check if define contains any problematic patterns
                if any(prob_define in define for prob_define in problematic_defines):
                    return True

        return False

    def clone(self) -> "Board":
        out = Board(
            board_name=self.board_name,
            add_board_to_all=False,
        )
        for field_name, _field_info in self.__dataclass_fields__.items():
            field_value: Any = getattr(self, field_name)
            # Create deep copy for mutable types to avoid shared references
            if isinstance(field_value, (list, dict)):
                field_value = deepcopy(field_value)  # type: ignore[arg-type]
            setattr(out, field_name, field_value)
        return out

    def get_real_board_name(self) -> str:
        return self.real_board_name if self.real_board_name else self.board_name

    def to_dictionary(self) -> dict[str, list[str]]:
        out: dict[str, list[str]] = {}
        if self.real_board_name:
            out[self.board_name] = [f"board={self.real_board_name}"]
        options = out.setdefault(self.board_name, [])

        if self.platform:
            options.append(f"platform={self.platform}")

        if self.platform_packages:
            options.append(f"platform_packages={self.platform_packages}")
        if self.framework:
            options.append(f"framework={self.framework}")
        if self.board_build_core:
            options.append(f"board_build.core={self.board_build_core}")
        if self.board_build_mcu:
            options.append(f"board_build.mcu={self.board_build_mcu}")
        if self.board_build_filesystem_size:
            options.append(
                f"board_build.filesystem_size={self.board_build_filesystem_size}"
            )
        if self.board_build_flash_size:
            options.append(f"board_build.flash_size={self.board_build_flash_size}")
        if self.board_build_options:
            for key, value in sorted(self.board_build_options.items()):
                options.append(f"board_build.{key}={value}")
        if self.lib_deps:
            options.append(f"lib_deps={','.join(self.lib_deps)}")
        if self.defines:
            for define in self.defines:
                options.append(f"build_flags=-D{define}")

        # Handle build_unflags
        if self.build_unflags:
            for uf in self.build_unflags:
                options.append(f"build_unflags={uf}")

        # Handle explicit build_flags (added for native host compilation and other special cases)
        if self.build_flags:
            for bf in self.build_flags:
                options.append(f"build_flags={bf}")

        if self.customsdk:
            options.append(f"custom_sdkconfig={self.customsdk}")

        return out

    def __repr__(self) -> str:
        json_str = json.dumps(self.to_dictionary(), indent=4, sort_keys=True)
        return json_str

    def __hash__(self) -> int:
        data_str = self.__repr__()
        return hash(data_str)

    @property
    def memory_class(self) -> str:
        """Return memory classification: 'tiny', 'low', 'large', or 'huge'.

        Four-tier system matching sketch_macros.h:
        - 'tiny':  SKETCH_HAS_TINY_MEMORY=1, SKETCH_HAS_LARGE_MEMORY=0 (<=1KB SRAM)
        - 'low':   SKETCH_HAS_LARGE_MEMORY=0, SKETCH_HAS_HUGE_MEMORY=0
        - 'large': SKETCH_HAS_LARGE_MEMORY=1, SKETCH_HAS_HUGE_MEMORY=0
        - 'huge':  SKETCH_HAS_LARGE_MEMORY=1, SKETCH_HAS_HUGE_MEMORY=1
        """
        # Tiny-memory board list: <= 1KB SRAM. These cannot fit many standard
        # FastLED example sketches. Matches sketch_macros.h SKETCH_HAS_TINY_MEMORY.
        # Case-insensitive match — board names vary in casing (e.g.
        # "attiny85" vs "ATtiny1604").
        if self.board_name.lower() in TINY_MEMORY_BOARDS:
            return "tiny"

        # Low-memory board list (matches sketch_macros.h)

        # Low-memory platform families
        low_memory_platforms = {
            "atmelavr",  # AVR classic
            "atmelmegaavr",  # AVR modern (mega)
            "renesas-ra",  # Renesas (UNO R4)
            "nordicnrf51",  # nRF51 (16KB RAM; matches sketch_macros.h FL_IS_NRF51)
        }

        # Check low-memory first
        if self.board_name in LOW_MEMORY_BOARDS:
            return "low"
        if self.platform and self.platform in low_memory_platforms:
            return "low"

        # Huge-memory boards (>= 256KB RAM, >= 512KB flash)
        # Matches sketch_macros.h SKETCH_HAS_HUGE_MEMORY=1 platforms

        if self.board_name in HUGE_MEMORY_BOARDS:
            return "huge"

        # Huge-memory platform families
        pf = self.platform_family
        if pf in {"esp32", "native"}:
            return "huge"

        # Check for specific huge platforms by platform URL/name
        if self.platform:
            platform_lower = self.platform.lower()
            if "raspberrypi" in platform_lower or "rp2040" in platform_lower:
                return "huge"

        # Check board name patterns for SAMD51, STM32F4+/H7, GIGA
        # (matches sketch_macros.h: __SAMD51__, STM32F4xx, STM32H7xx, ARDUINO_GIGA)
        board_lower = self.board_name.lower()
        if "samd51" in board_lower:
            return "huge"
        if "stm32f4" in board_lower or "stm32h7" in board_lower:
            return "huge"
        if "giga" in board_lower:
            return "huge"

        # Default to large memory (Apollo3, nRF52, SAMD21, generic ARM)
        return "large"

    @property
    def platform_family(self) -> str:
        """Return simplified platform family name for filtering.

        Maps platform names to simplified family names like 'avr', 'esp32', 'teensy'.
        """
        if not self.platform:
            return "unknown"

        platform_lower = self.platform.lower()

        # Extract platform family from various URL formats
        if "atmelavr" in platform_lower or "atmelmegaavr" in platform_lower:
            return "avr"
        elif "espressif32" in platform_lower or "esp32" in platform_lower:
            return "esp32"
        elif "espressif8266" in platform_lower or "esp8266" in platform_lower:
            return "esp8266"
        elif "teensy" in platform_lower:
            return "teensy"
        elif "ststm32" in platform_lower or "stm32" in platform_lower:
            return "stm32"
        elif "atmelsam" in platform_lower or "sam" in platform_lower:
            return "sam"
        elif "raspberrypi" in platform_lower or "rp2040" in platform_lower:
            return "rp"
        elif "nordicnrf51" in platform_lower or "nrf51" in platform_lower:
            return "nrf51"
        elif "nordicnrf52" in platform_lower or "nrf52" in platform_lower:
            return "nrf52"
        elif "renesas" in platform_lower:
            return "renesas"
        elif "native" in platform_lower:
            return "native"
        elif "apollo" in platform_lower:
            return "apollo3"
        elif "siliconlabs" in platform_lower or "efm32" in platform_lower:
            return "efm32"
        else:
            # Return platform as-is if no mapping found
            return self.platform

    def get_mcu_target(self) -> str | None:
        """Return the MCU target identifier for filtering.

        Returns board_build_mcu if set, otherwise derives from board name or platform.
        """
        # Use explicit board_build_mcu if set
        if self.board_build_mcu:
            return self.board_build_mcu.upper()

        # Derive from board name for common patterns
        board_lower = self.board_name.lower()

        # AVR boards
        if board_lower == "uno" or board_lower == "nano":
            return "ATMEGA328P"
        elif board_lower == "leonardo" or "leonardo" in board_lower:
            return "ATMEGA32U4"
        elif board_lower.startswith("attiny"):
            return self.board_name.upper()  # ATtiny85, ATtiny88, etc.
        elif board_lower == "nano_every":
            return "ATMEGA4809"

        # ESP32 boards
        elif board_lower.startswith("esp32"):
            if "s3" in board_lower:
                return "ESP32S3"
            elif "s2" in board_lower:
                return "ESP32S2"
            elif "c3" in board_lower:
                return "ESP32C3"
            elif "c2" in board_lower:
                return "ESP32C2"
            elif "c5" in board_lower:
                return "ESP32C5"
            elif "c6" in board_lower:
                return "ESP32C6"
            elif "h2" in board_lower:
                return "ESP32H2"
            elif "p4" in board_lower:
                return "ESP32P4"
            else:
                return "ESP32"

        # ESP8266
        elif "esp8266" in board_lower or "esp01" in board_lower:
            return "ESP8266"

        # Teensy boards
        elif board_lower == "teensylc":
            return "MKL26Z64"
        elif board_lower == "teensy30":
            return "MK20DX128"
        elif board_lower == "teensy31":
            return "MK20DX256"
        elif board_lower == "teensy40":
            return "IMXRT1062"
        elif board_lower == "teensy41":
            return "IMXRT1062"

        # STM32 boards
        elif "stm32f103c8" in board_lower:
            return "STM32F103C8"
        elif "stm32f103cb" in board_lower:
            return "STM32F103CB"
        elif "stm32f103tb" in board_lower:
            return "STM32F103TB"
        elif "stm32f411ce" in board_lower:
            return "STM32F411CE"
        elif "stm32h747xi" in board_lower:
            return "STM32H747XI"

        # SAM boards
        elif "sam3x8e_due" in board_lower:
            return "SAM3X8E"
        elif "samd21g18a" in board_lower:
            return "SAMD21G18A"
        elif "samd51j19a" in board_lower:
            return "SAMD51J19A"
        elif "samd51p20a" in board_lower:
            return "SAMD51P20A"

        # RP2040/RP2350
        elif "pico" in board_lower:
            if "2" in board_lower:
                return "RP2350"
            return "RP2040"

        # NRF51 boards (micro:bit v2 is an nRF52833, not an nRF51)
        elif "microbit_v2" in board_lower:
            return "NRF52833"
        elif "microbit" in board_lower or "nrf51" in board_lower:
            return "NRF51822"

        # NRF52 boards
        elif "nrf52" in board_lower:
            return "NRF52840"

        # UNO R4
        elif "uno_r4" in board_lower:
            return "RA4M1"

        # Return None if we can't determine the target
        return None

    def to_project_ini(
        self,
        additional_defines: list[str] | None = None,
        additional_include_dirs: list[str] | None = None,
        additional_libs: list[str] | None = None,
        project_root: str | None = None,
        extra_scripts: list[str] | None = None,
    ) -> str:
        """Return the ``[env:<board>]`` ini section fbuild builds this board from.

        Only options fbuild's project-ini format understands are emitted;
        helper fields consumed by the *ci/* build code are left out.

        Args:
            additional_defines: Additional defines to merge with board defines
            additional_include_dirs: Additional include directories to merge with build flags
            additional_libs: Extra ``lib_deps`` entries
            project_root: FastLED project root; when given, adds the
                FastLED-specific ``lib_ldf_mode``/``lib_archive`` defaults
            extra_scripts: Extra ``extra_scripts`` entries
        """
        lines: list[str] = []

        # Section header
        lines.append(f"[env:{self.board_name}]")

        # Merge board's extra_scripts with parameter extra_scripts
        all_extra_scripts: list[str] = []
        if self.extra_scripts:
            all_extra_scripts.extend(self.extra_scripts)
        if extra_scripts:
            all_extra_scripts.extend(extra_scripts)
        if all_extra_scripts:
            lines.append(f"extra_scripts = {' '.join(all_extra_scripts)}")

        # Board identifier (skip for platforms that don't need board specification)
        if not self.no_board_spec:
            lines.append(f"board = {self.get_real_board_name()}")

        # Optional parameters -------------------------------------------------
        if self.platform:
            lines.append(f"platform = {self.platform}")

        if self.platform_packages:
            lines.append(f"platform_packages = {self.platform_packages}")

        if self.framework:
            lines.append(f"framework = {self.framework}")

        if self.board_build_core:
            lines.append(f"board_build.core = {self.board_build_core}")

        if self.board_build_mcu:
            lines.append(f"board_build.mcu = {self.board_build_mcu}")

        if self.board_build_filesystem_size:
            lines.append(
                f"board_build.filesystem_size = {self.board_build_filesystem_size}"
            )

        if self.board_build_flash_size:
            lines.append(f"board_build.flash_size = {self.board_build_flash_size}")
            # Also set upload flash size to override board defaults
            lines.append(f"board_upload.flash_size = {self.board_build_flash_size}")

        if self.board_build_options:
            for key, value in sorted(self.board_build_options.items()):
                lines.append(f"board_build.{key} = {value}")

        # Force DIO flash mode ONLY for QEMU builds
        # QEMU doesn't support QIO flash mode which requires setting the QIE bit
        # Hardware builds should use QIO for better performance (30-50% faster)
        # Check both static board defines and additional_defines passed at build time
        # (workflow uses FASTLED_ESP32_IS_QEMU; legacy board def uses QEMU_BUILD=1)
        qemu_markers: set[str] = {
            "QEMU_BUILD=1",
            "FASTLED_ESP32_IS_QEMU",
            "FASTLED_ESP32_IS_QEMU=1",
        }
        is_qemu_build = bool(
            (self.defines and qemu_markers & set(self.defines))
            or (additional_defines and qemu_markers & set(additional_defines))
        )
        # Collect extra build_unflags needed for QEMU overrides
        qemu_build_unflags: list[str] = []
        # Collect extra build flags needed for QEMU overrides
        qemu_build_flags: list[str] = []

        if is_qemu_build and self.platform_family == "esp32":
            lines.append("board_build.flash_mode = dio")
            lines.append("board_upload.flash_mode = dio")

            # Force UART0 serial output for QEMU compatibility
            # QEMU only captures UART0 via -serial mon:stdio, not USB CDC/JTAG.
            # Many ESP32-S3 boards define ARDUINO_USB_MODE=1 in their board JSON,
            # which routes Serial to USB CDC that QEMU cannot emulate.
            # We must unflag the board default and force UART0 mode.
            qemu_build_unflags.extend(
                [
                    "-DARDUINO_USB_MODE=1",
                    "-DARDUINO_USB_CDC_ON_BOOT=1",
                    "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",
                    "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG",
                    "-DFL_ESP_USE_TINYUSB_CDC=1",
                    "-DFL_ESP_USE_TINYUSB_CDC",
                ]
            )
            qemu_build_flags.extend(
                [
                    "-DARDUINO_USB_MODE=0",
                    "-DARDUINO_USB_CDC_ON_BOOT=0",
                    "-DFASTLED_ESP_FORCE_UART_SERIAL=1",
                    "-DCORE_DEBUG_LEVEL=1",
                ]
            )

        if self.board_partitions:
            lines.append(f"board_build.partitions = {self.board_partitions}")

        # Build-time flags and unflags ---------------------------------------
        build_flags_elements: list[str] = []
        if self.defines:
            build_flags_elements.extend(f"-D{define}" for define in self.defines)

        # Add additional defines
        if additional_defines:
            build_flags_elements.extend(f"-D{define}" for define in additional_defines)

        # Auto-emit PARLIO IRAM flags on chips with SOC_PARLIO_SUPPORTED=1
        # (capability declared via `parlio_capable=True` on the Board). Mirrors
        # the auto-default pattern used above for ESP32-family `monitor_filters`
        # — moves the flag list off a hand-maintained allowlist of board names
        # and onto the per-chip capability bit. See #3304.
        if self.parlio_capable:
            build_flags_elements.extend(_ESP32_PARLIO_BUILD_FLAGS)

        # Use static build flags
        if self.build_flags:
            build_flags_elements.extend(self.build_flags)

        # Add additional include directories
        if additional_include_dirs:
            build_flags_elements.extend(
                f"-I{include_dir}" for include_dir in additional_include_dirs
            )

        # Add QEMU-specific build flags (e.g., force UART0 serial)
        if qemu_build_flags:
            # Board profiles select native USB for physical upload ports.
            # QEMU has only UART0; remove those profile choices before adding
            # its override, including defines supplied by the caller.
            usb_selectors: set[str] = {
                "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG",
                "-DFL_ESP_USE_TINYUSB_CDC",
            }
            build_flags_elements = [
                flag
                for flag in build_flags_elements
                if flag.replace(" ", "").split("=", 1)[0] not in usb_selectors
            ]
            build_flags_elements.extend(qemu_build_flags)

        if build_flags_elements:
            # Put each build flag on a separate line for better readability and debugging
            lines.append("build_flags =")
            for flag in build_flags_elements:
                lines.append(f"    {flag}")

        # Merge board-level and QEMU-level build_unflags
        all_build_unflags = list(self.build_unflags) if self.build_unflags else []
        if qemu_build_unflags:
            all_build_unflags.extend(qemu_build_unflags)
        if all_build_unflags:
            # Multiple *build_unflags* are separated by spaces on one line.
            lines.append(f"build_unflags = {' '.join(all_build_unflags)}")

        # Custom ESP-IDF sdkconfig override (ESP32-family boards)
        if self.customsdk:
            lines.append(f"custom_sdkconfig = {self.customsdk}")

        # Library compatibility mode (for platforms like native that need special handling)
        if self.lib_compat_mode:
            lines.append(f"lib_compat_mode = {self.lib_compat_mode}")

        # Library Dependency Finder mode (for enhanced dependency finding)
        if self.lib_ldf_mode:
            lines.append(f"lib_ldf_mode = {self.lib_ldf_mode}")

        # Libraries to ignore during compilation
        if self.lib_ignore:
            if len(self.lib_ignore) == 1:
                lines.append(f"lib_ignore = {self.lib_ignore[0]}")
            else:
                lines.append("lib_ignore =")
                for lib in self.lib_ignore:
                    lines.append(f"    {lib}")

        # Serial monitor filters. ESP32-family boards auto-default to
        # ["default", "esp32_exception_decoder"] so that crash backtraces
        # decode to file:line under `bash debug` / the fbuild monitor
        # without depending on the root platformio.ini merge (see #3274
        # Phase 1). An explicit `monitor_filters=[]` on a Board suppresses
        # the auto-default; any non-None value overrides it.
        is_esp32_family = self.board_name.startswith("esp32") or (
            self.real_board_name is not None
            and self.real_board_name.startswith("esp32")
        )
        effective_monitor_filters = self.monitor_filters
        if effective_monitor_filters is None and is_esp32_family:
            effective_monitor_filters = ["default", "esp32_exception_decoder"]
        if effective_monitor_filters:
            lines.append("monitor_filters =")
            for mf in effective_monitor_filters:
                lines.append(f"    {mf}")

        # Add FastLED-specific configurations if project_root is provided
        if project_root:
            # Only add default lib_ldf_mode if board doesn't specify its own
            current_config = "\n".join(lines)
            if "lib_ldf_mode" not in current_config:
                lines.append("lib_ldf_mode = chain")
            lines.append("lib_archive = true")

        # Repeated lib_deps options replace rather than merge, so combine
        # board requirements and caller-supplied requirements before emitting
        # the single environment option.
        lib_deps: list[str] = list(self.lib_deps or [])
        if additional_libs:
            lib_deps.extend(additional_libs)
        if lib_deps:
            lines.append(f"lib_deps = {','.join(lib_deps)}")

        return "\n".join(lines) + "\n"


# [env:sparkfun_xrp_controller]
# platform = https://github.com/maxgerhardt/platform-raspberrypi
# board = sparkfun_xrp_controller
# framework = arduino
# lib_deps = fastled/FastLED @ ^3.9.16


WEBTARGET = Board(
    board_name="web",
)

SAM3X8E_DUE = Board(
    board_name="sam3x8e_due",
    real_board_name="due",
    platform="atmelsam",
)


SPARKFUN_XRP_CONTROLLER_2350B = Board(
    board_name="sparkfun_xrp_controller",
    platform="https://github.com/maxgerhardt/platform-raspberrypi",
    platform_packages="framework-arduinopico@https://github.com/earlephilhower/arduino-pico/releases/download/5.7.0/rp2040-5.7.0.zip",
    board_build_core="earlephilhower",
    # PicoOTA stages the incoming image in the filesystem. The board's default
    # 16 MB/no-FS layout fails PicoOTA's 128 KiB minimum at compile time;
    # its 16 MB/2 MB menu option leaves room for full firmware images.
    board_build_filesystem_size="2m",
)

APOLLO3_RED_BOARD = Board(
    board_name="apollo3_red",
    real_board_name="SparkFun_RedBoard_Artemis_ATP",
    platform=APOLLO3_2_2_0,
    platform_packages="framework-arduinoapollo3@https://github.com/sparkfun/Arduino_Apollo3/releases/download/v2.2.0/Arduino_Apollo3.tar.gz",
)

APOLLO3_SPARKFUN_THING_PLUS_EXPLORABLE = Board(
    board_name="apollo3_thing_explorable",
    real_board_name="SparkFun_Thing_Plus_expLoRaBLE",
    platform=APOLLO3_2_2_0,
    platform_packages="framework-arduinoapollo3@https://github.com/sparkfun/Arduino_Apollo3/releases/download/v2.2.0/Arduino_Apollo3.tar.gz",
)

ESP32DEV = Board(
    board_name="esp32dev",
    # Keep the size reference on Arduino-ESP32 3.3.11. The 5.3 platform
    # resolved 3.1.0 and put both Blink and Apa102 over their frozen caps;
    # the 5.5.5 platform restores the documented framework baseline (#4690).
    platform=ESP32_IDF_5_5_5_PIOARDUINO,
    board_partitions="huge_app.csv",
    # Size-strip flags for the CI binary-size reference target
    # (check_esp32_size.yml — 330 KB ceiling). Previously these lived in
    # root platformio.ini as PR #3268 "band-aid" overrides; #3279 Phase 4
    # ports them to ci/boards.py so CI can shrink the binary without
    # depending on root (which CI no longer reads — see #3274). The root
    # esp32dev section is kept minimal for `bash debug` (it still extends
    # generic-esp for debug output).
    #
    # build_unflags strips the default pioarduino debug profile (-Og -g)
    # that would otherwise blow the 330 KB ceiling on Blink; build_flags
    # then forces a size-optimised release build matching #3268's intent.
    build_unflags=[
        "-Og",
        "-g",
    ],
    build_flags=[
        "-Os",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables",
        "-ffunction-sections",
        "-fdata-sections",
        "-DNDEBUG",
        "-UDEBUG",
        "-UFASTLED_DEBUG",
        "-DCORE_DEBUG_LEVEL=0",
        "-DLOG_LOCAL_LEVEL=ESP_LOG_NONE",
    ],
)

# TODO: esp32dev_qemu remove when possible, we don't want an extra board definition unless we need it
# Specialized board configuration optimized for QEMU testing
ESP32DEV_QEMU = Board(
    board_name="esp32dev_qemu",
    real_board_name="esp32dev",
    platform=ESP32_IDF_5_3_PIOARDUINO,
    build_flags=[
        # Essential QEMU compatibility - disable PSRAM
        "-DBOARD_HAS_PSRAM=false",
        "-DARDUINO_BOARD_HAS_PSRAM=false",
        # Ensure UART0 is used for serial output
        "-DARDUINO_USB_CDC_ON_BOOT=0",
        # Basic debug level for serial output
        "-DCORE_DEBUG_LEVEL=1",
    ],
    defines=[
        "FASTLED_ESP32_FLASH_LOCK=0",  # Disable flash locking for QEMU
        "QEMU_BUILD=1",  # Flag to indicate QEMU build
    ],
)

ESP32DEV_IDF3_3 = Board(
    board_name="esp32dev_idf33",
    real_board_name="esp32dev",
    platform="espressif32@1.11.2",
)

ESP32DEV_IDF4_4 = Board(
    board_name="esp32dev_idf44",
    real_board_name="esp32dev",
    platform=ESP32_IDF_4_4_LATEST,
)

# IDF 6.0 target for the classic-ESP32 I2S parallel-out driver bring-up
# (FastLED#3515). Uses the pioarduino 61.04.00-RC1 release (Arduino core
# 4.0.0-RC1 on ESP-IDF 6.1, FastLED#4827). No FASTLED_ESP32_I2S selector — the driver auto-compiles via
# FASTLED_ESP32_HAS_I2S (feature flag) and gc-sections elides it when
# unused. Users select the I2S driver at runtime via
# `FastLED.enableDriver<fl::Bus::FLEX_IO, 0>()` or
# `FastLED.add<Channel::create<fl::Bus::FLEX_IO, 0>()>`.
ESP32DEV_IDF6 = Board(
    board_name="esp32dev_idf6",
    real_board_name="esp32dev",
    platform=ESP32_IDF_6_PIOARDUINO,
)

# ESP-IDF component-build smoke test (FastLED#3724, part of #3715).
#
# framework="arduino, espidf" makes the build go through ESP-IDF's
# CMake/idf.py component system (CONFIG_AUTOSTART_ARDUINO=y runs the .ino
# sketch's setup()/loop() from within an IDF app_main — see
# ci/compiler/board_compiler.py's sdkconfig.defaults handling). This is NOT
# the same as a pure bare-IDF app_main() project, but it does exercise the
# real idf_component_register()/CMakeLists.txt path (see root CMakeLists.txt)
# instead of the Arduino-only source-discovery build — the actual
# distribution mechanism #2121 (idf component registry) depends on.
#
# Combined with #3715's other changes (which made the IDF-native code path
# the *default*, not something gated behind "Arduino absent"), this leg
# already exercises nearly all of the same code as a true bare-IDF build:
# ARDUINO is still defined here (Arduino runs as an IDF component), so this
# does NOT prove behavior with <Arduino.h> completely unavailable — that
# residual gap needs a genuine app_main()-only harness project, which is
# out of scope for this pass; see FastLED#3724 for the follow-up plan.
#
# Scope note (#3724 / see the ESP32_C2_DEVKITM_1 comment above): the dual
# "arduino, espidf" component build does not auto-discover example .cpp
# files in subdirectories (examples/Codec/, examples/Downscale/, etc.) —
# only single-file .ino examples like Blink are safe to compile with this
# board until that LDF gap is fixed.
ESP32DEV_IDF5_COMPONENT = Board(
    board_name="esp32dev_idf5_component",
    real_board_name="esp32dev",
    platform=ESP32_IDF_5_3_PIOARDUINO,
    framework="arduino, espidf",
    board_partitions="huge_app.csv",
)

# Heap-poisoning debug variant (FastLED#3588): same pioarduino platform
# as esp32dev but with custom_sdkconfig, which makes pioarduino rebuild
# the IDF libs from source with comprehensive heap poisoning + end-of-
# stack watchpoints. The poisoning integrity check names the corrupter
# on first touch — the tool the #3588 investigation needs.
ESP32DEV_HEAPDBG = Board(
    board_name="esp32dev_heapdbg",
    real_board_name="esp32dev",
    platform=ESP32_IDF_5_3_PIOARDUINO,
    customsdk="CONFIG_HEAP_POISONING_COMPREHENSIVE=y",
)

STM32H747XI_GIGA = Board(
    board_name="stm32h747xi",
    platform="ststm32",
    framework="arduino",
    real_board_name="giga_r1_m7",
)

# ESP8266 = Board(
#     board_name="esp8266",
#     platform=ESP32_IDF_5_1_PIOARDUINO,
# )

# Required on every PARLIO-capable ESP32 target (C5/C6/H2/P4/S3). Without these,
# the PARLIO TX ISR is placed in flash and may take cache-miss stalls during
# execution — long enough to violate LED protocol timing. The driver emits a
# #warning at compile time when CONFIG_PARLIO_TX_ISR_HANDLER_IN_IRAM is missing
# (src/platforms/esp/32/drivers/parlio/parlio_peripheral_esp.cpp.hpp:46-48).
# Historically these lived only in root platformio.ini under [env:esp32c6] and
# reached CI only via the implicit root-merge — leaving every other PARLIO
# board (S3, H2, P4, C5) compiling without them. See #3271.
_ESP32_PARLIO_BUILD_FLAGS = [
    "-DCONFIG_PARLIO_TX_ISR_HANDLER_IN_IRAM=1",
    "-DCONFIG_PARLIO_TX_ISR_CACHE_SAFE=1",
]

# ESP32-C2: Use Arduino framework only (not "arduino, espidf")
# The dual framework mode uses ESP-IDF's component-based build system,
# which does not automatically discover and compile .cpp files in example subdirectories
# (e.g., examples/Codec/codec_processor.cpp, examples/Downscale/src/xypaths.cpp).
# This resulted in linking errors with "undefined reference" to functions defined in those files.
# Arduino-only mode uses the standard Arduino source discovery which correctly compiles
# all .cpp files copied to the build directory.
# See: GitHub Actions run 18448215424 - ESP32-C2 linking failures for Codec, Downscale, FxWave2d
ESP32_C2_DEVKITM_1 = Board(
    board_name="esp32c2",
    real_board_name="esp32-c2-devkitm-1",
    # Pinned to 54.03.20 (IDF 5.4) — matches the constant used by most other
    # ESP32 boards here. Previously tracked the floating `stable` tag, which
    # upstream kept bumping underneath CI.
    platform=ESP32_IDF_5_4_PIOARDUINO,
    framework="arduino",  # IMPORTANT: Do not add "espidf" - see comment above
    board_partitions="huge_app.csv",  # Default partition only allows 1.25MB app; Validation needs ~1.6MB
)

ESP32_C3_DEVKITM_1 = Board(
    board_name="esp32c3",
    real_board_name="esp32-c3-devkitm-1",
    platform=ESP32_IDF_5_3_PIOARDUINO,
    board_partitions="huge_app.csv",
)

ESP32_C5_DEVKITC_1 = Board(
    board_name="esp32c5",
    real_board_name="esp32-c5-devkitc-1",
    platform=ESP32_IDF_5_5_1_PIOARDUINO,
    parlio_capable=True,  # SOC_PARLIO_SUPPORTED=1 — flags auto-emitted by to_project_ini()
)

ESP32_C6_DEVKITC_1 = Board(
    board_name="esp32c6",
    real_board_name="esp32-c6-devkitc-1",
    platform=ESP32_IDF_5_5_1_PIOARDUINO,
    board_build_flash_size="4MB",  # ESP32-C6FH4 actual flash size confirmed by esptool
    board_partitions="huge_app.csv",
    parlio_capable=True,  # SOC_PARLIO_SUPPORTED=1 — flags auto-emitted by to_project_ini()
    build_unflags=["-DARDUINO_USB_CDC_ON_BOOT=1", "-DARDUINO_USB_CDC_ON_BOOT"],
    build_flags=[
        "-funwind-tables",  # Better stack traces for RISC-V crash decoding
        "-DARDUINO_USB_MODE=1",
        "-DARDUINO_USB_CDC_ON_BOOT=0",  # Native SDK owns the peripheral ISR/RX queue.
        "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",
        "-DARDUINO_LOOP_STACK_SIZE=16384",  # AutoResearch PARLIO init plus JSON-RPC exceeds the Arduino 8KB default on C6
    ],
)

ESP32_S3_DEVKITC_1 = Board(
    board_name="esp32s3",
    real_board_name="esp32-s3-devkitc-1",
    platform=ESP32_IDF_5_5_5_PIOARDUINO,
    framework="arduino",
    board_build_flash_size="4MB",  # Set to 4MB for QEMU compatibility (default is 8MB)
    board_partitions="huge_app.csv",  # 3MB app partition (default.csv only has 1.25MB, too small for Validation)
    # AutoResearchOta.cpp directly uses LittleFS, whose public header includes
    # FS.h. Declare both bundled libraries so fbuild adds their headers and
    # archives before compiling examples.
    lib_deps=["FS", "LittleFS"],
    build_unflags=[
        "-DFASTLED_RMT5=0",
        "-DFASTLED_RMT5",
        "-DARDUINO_USB_CDC_ON_BOOT=1",
        "-DARDUINO_USB_CDC_ON_BOOT",
    ],
    # NOTE: esp32s3 has NO PARLIO peripheral (SOC_PARLIO_SUPPORTED is unset in
    # soc_caps.h). Do NOT set parlio_capable=True here — PR #3276 historically
    # had this wrong; #3304 fixes it.
    build_flags=[
        "-DARDUINO_USB_MODE=1",
        "-DARDUINO_USB_CDC_ON_BOOT=0",
        "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",  # Native console on the upload port.
        "-DARDUINO_LOOP_STACK_SIZE=16384",  # AutoResearch RPC plus ESP driver setup is deep enough to exceed the Arduino 8KB default
    ],
)

# Bench modules with verified 8 MB OPI PSRAM need its matching SDK memory
# geometry. Keep the conservative 4 MB flash cap: PSRAM capacity does not
# establish physical flash capacity. Leave esp32s3's no-PSRAM default intact.
ESP32_S3_OPI_PSRAM8 = replace(
    deepcopy(ESP32_S3_DEVKITC_1),
    board_name="esp32s3_opi_psram8",
    board_build_options={"memory_type": "qio_opi", "psram_type": "opi"},
    build_flags=[*(ESP32_S3_DEVKITC_1.build_flags or []), "-DBOARD_HAS_PSRAM"],
)

ESP32_S2_DEVKITM_1 = Board(
    board_name="esp32s2",
    real_board_name="lolin_s2_mini",
    board_build_mcu="esp32s2",
    platform=ESP32_IDF_5_3_PIOARDUINO,
    # FastLED defaults to SDK UART. Leave the application's Arduino USB
    # startup unchanged; native TinyUSB remains opt-in until #4893 verifies
    # physical enumeration, RPC and reconnect on the actual USB route.
)

ESP32_UPESY_WROOM = Board(
    board_name="upesy_wroom",
    real_board_name="upesy_wroom",
    platform="espressif32",
)

ESP32H2 = Board(
    board_name="esp32h2",
    real_board_name="esp32-h2-devkitm-1",
    platform=ESP32_IDF_5_3_PIOARDUINO,
    parlio_capable=True,  # SOC_PARLIO_SUPPORTED=1 — flags auto-emitted by to_project_ini()
)

ESP32_P4 = Board(
    board_name="esp32p4",
    real_board_name="esp32-p4-evboard",
    platform=ESP32_IDF_5_5_1_PIOARDUINO,
    board_partitions="huge_app.csv",
    parlio_capable=True,  # SOC_PARLIO_SUPPORTED=1 — flags auto-emitted by to_project_ini()
    # Native SDK USB Serial/JTAG matches the physical upload port. Disable
    # Arduino HWCDC startup so it cannot consume RX into a private queue.
    build_unflags=["-DARDUINO_USB_CDC_ON_BOOT=1", "-DARDUINO_USB_CDC_ON_BOOT"],
    defines=[
        "ARDUINO_USB_MODE=1",
        "ARDUINO_USB_CDC_ON_BOOT=0",
        "FASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",
    ],
)

ADA_FEATHER_NRF52840_SENSE = Board(
    board_name="adafruit_feather_nrf52840_sense",
    platform="nordicnrf52",
    # See #2653 — arm-gnu 15.2.rel1 + Adafruit BSP LTO offset overflow.
    build_unflags=["-flto"],
    build_flags=["-fno-lto"],
)

# BBC micro:bit v1 (nRF51822, Cortex-M0, 16KB RAM) on the sandeepmistry
# arduino-nRF5 core (#5119). Building it needs an fbuild with nordicnrf51
# platform support (FastLED/fbuild#1955).
BBC_MICROBIT = Board(
    board_name="bbcmicrobit",
    platform="nordicnrf51",
)

# Seeed XIAO BLE Sense (nRF52840) -- community board (issue #2634)
# Variant header: https://github.com/adafruit/Adafruit_nRF52_Arduino (no xiao variant)
# The maxgerhardt nordicnrf52 platform formerly used here points build.variant at a
# `xiaoblesense_adafruit` directory that does NOT ship in the Adafruit nRF52 BSP
# at 1.10601.0, so the Adafruit core's `#include "variant.h"` fails. Mirror the
# SuperMini / nice!nano / nRFMicro pattern from #2422: reuse the Adafruit BSP's
# `nrf52840_dk_adafruit` board JSON for a valid variant, then let the
# TARGET_XIAOBLE_NRF52840_SENSE define select the correct fastpin variant block.
XIAOBLESENSE_ADAFRUIT_NRF52 = Board(
    board_name="xiaoblesense_adafruit",
    real_board_name="nrf52840_dk_adafruit",
    platform="nordicnrf52",
    framework="arduino",
    platform_packages="framework-arduinoadafruitnrf52@^1.10601.0",
    defines=[
        "TARGET_XIAOBLE_NRF52840_SENSE",
        "FASTLED_USE_COMPILE_TESTS=0",
    ],
    # CI-unblock for #2641: arm-gnu 15.2.rel1 + Adafruit nRF52 BSP + LTO
    # produces thousands of "offset out of range" assembler errors in the
    # LTO-temp output. Disable LTO until the toolchain interaction is fixed.
    build_unflags=["-flto"],
    build_flags=["-fno-lto"],
    board_build_core="nRF5",
)

# Alias: handle common misspelling without the trailing 't'
XIAOBLESENSE_ADAFRUI_ALIAS = Board(
    board_name="xiaoblesense_adafrui",  # missing 't'
    real_board_name="nrf52840_dk_adafruit",
    platform="nordicnrf52",
    framework="arduino",
    platform_packages="framework-arduinoadafruitnrf52@^1.10601.0",
    defines=[
        "TARGET_XIAOBLE_NRF52840_SENSE",
        "FASTLED_USE_COMPILE_TESTS=0",
    ],
    # See #2641 — LTO disabled to dodge arm-gnu 15.2.rel1 offset-overflow bug.
    build_unflags=["-flto"],
    build_flags=["-fno-lto"],
    board_build_core="nRF5",
)

XIAOBLESENSE_NRF52 = Board(
    board_name="xiaoblesense",
    # Mirror the XIAOBLESENSE_ADAFRUIT_NRF52 fix from #2634 / #2636 — the
    # maxgerhardt platform's `xiaoble_adafruit` board JSON points build.variant
    # at a variant directory that doesn't exist in Adafruit BSP 1.10601.0, so
    # the Adafruit core's `#include "variant.h"` fails. Reuse the stock
    # `nrf52840_dk_adafruit` variant (which IS shipped) and let
    # TARGET_XIAOBLE_NRF52840_SENSE route through the existing Seeed XIAO BLE
    # Sense fastpin variant block. See FastLED #2643.
    real_board_name="nrf52840_dk_adafruit",
    platform="nordicnrf52",
    framework="arduino",
    platform_packages="framework-arduinoadafruitnrf52@^1.10601.0",
    defines=[
        "TARGET_XIAOBLE_NRF52840_SENSE",
        "FASTLED_USE_COMPILE_TESTS=0",
    ],
    # Same arm-gnu 15.2.rel1 LTO offset-overflow workaround as the sister
    # boards (see #2641).
    build_unflags=["-flto"],
    build_flags=["-fno-lto"],
    board_build_core="nRF5",
)

# Correct nRF52840 DK board definition
# The Nordic nRF52840 DK is directly supported by the stock
# `nordicnrf52` platform under the board name `nrf52840_dk`, so we don't
# need a custom platform package or extra installation steps.  Point the
# Board definition at the stock platform and use the canonical board name.
# This fixes compilation failures introduced during the build-system
# migration where the board was temporarily mapped to the XIAO variant.
NRF52840 = Board(
    board_name="nrf52840_dk",
    real_board_name="nrf52840_dk_adafruit",  # Use Adafruit BSP variant which includes full Nordic SDK headers
    platform="nordicnrf52",
    framework="arduino",
    platform_packages="framework-arduinoadafruitnrf52@^1.10601.0",
    defines=[
        "FASTLED_USE_COMPILE_TESTS=0",
    ],
    # See #2653 — arm-gnu 15.2.rel1 + Adafruit BSP LTO offset overflow.
    build_unflags=["-flto"],
    build_flags=["-fno-lto"],
    board_build_core="nRF5",  # Ensure correct core directory
)

# SuperMini nRF52840 -- community board (issue #2422)
# Variant header: https://github.com/pdcook/nRFMicro-Arduino-Core/blob/main/variants/SuperMini_nRF52840/variant.h
# No first-party board package exists for this variant; we reuse
# the nrf52840 Adafruit BSP and rely on the TARGET_SUPERMINI_NRF52840 define
# to select the correct fastpin variant block in FastLED.
SUPERMINI_NRF52840 = Board(
    board_name="supermini_nrf52840",
    real_board_name="nrf52840_dk_adafruit",
    platform="nordicnrf52",
    framework="arduino",
    platform_packages="framework-arduinoadafruitnrf52@^1.10601.0",
    defines=[
        "TARGET_SUPERMINI_NRF52840",
        "FASTLED_USE_COMPILE_TESTS=0",
    ],
    # See #2653 — arm-gnu 15.2.rel1 + Adafruit BSP LTO offset overflow.
    build_unflags=["-flto"],
    build_flags=["-fno-lto"],
    board_build_core="nRF5",
)

# nice!nano v2 / ProMicro nRF52840 -- community board (issue #2422)
# Variant header: https://github.com/pdcook/nRFMicro-Arduino-Core/blob/main/variants/nice_nano/variant.h
# Pin-compatible with the SparkFun ProMicro footprint.  Reuses the nrf52840
# Adafruit BSP; TARGET_NICE_NANO_V2 selects the correct variant block.
NICE_NANO_NRF52840 = Board(
    board_name="nice_nano_nrf52840",
    real_board_name="nrf52840_dk_adafruit",
    platform="nordicnrf52",
    framework="arduino",
    platform_packages="framework-arduinoadafruitnrf52@^1.10601.0",
    defines=[
        "TARGET_NICE_NANO_V2",
        "FASTLED_USE_COMPILE_TESTS=0",
    ],
    board_build_core="nRF5",
)

# nRFMicro -- community board (issue #2422)
# Variant header: https://github.com/pdcook/nRFMicro-Arduino-Core/blob/main/variants/nRFMicro/variant.h
NRFMICRO_NRF52840 = Board(
    board_name="nrfmicro_nrf52840",
    real_board_name="nrf52840_dk_adafruit",
    platform="nordicnrf52",
    framework="arduino",
    platform_packages="framework-arduinoadafruitnrf52@^1.10601.0",
    defines=[
        "TARGET_NRFMICRO",
        "FASTLED_USE_COMPILE_TESTS=0",
    ],
    board_build_core="nRF5",
)

# WCH CH32V003: RV32EC, 48 MHz, 16 KB flash, 2 KB SRAM. Compile-only: there is no
# LED driver yet (FastLED#3755). fbuild supplies the OpenWCH Arduino core and
# xPack GCC 14; nothing here has run on silicon.
CH32V003 = Board(
    board_name="ch32v003",
    real_board_name="genericCH32V003F4P6",
    platform="ch32v",
    framework="arduino",
    # From the core's platform.txt; fbuild omits it, and without it any addLeds()
    # fails to link on __dso_handle (FastLED/fbuild#2603).
    build_flags=["-fno-use-cxa-atexit"],
)

RPI_PICO = Board(
    board_name="rp2040",
    real_board_name="rpipico",
    platform="https://github.com/maxgerhardt/platform-raspberrypi.git",
    platform_packages="framework-arduinopico@https://github.com/earlephilhower/arduino-pico/releases/download/5.7.0/rp2040-5.7.0.zip",
    framework="arduino",
    board_build_core="earlephilhower",
    board_build_filesystem_size="0.5m",
)

# RP2350's rated clock and Arduino-Pico's default. fbuild's board records say
# 133 MHz (rpipico2) and 125 MHz (rpipico2w). At anything but 150 MHz the core
# retunes clk_sys at boot, which drops clk_peri from 150 to 48 MHz and caps the
# UARTs at 3.0 Mbaud, below the 3.27 Mbaud WS2812B needs (#3899).
RP2350_CLOCK_OPTIONS = {"f_cpu": "150000000L"}

RPI_PICO2 = Board(
    board_name="rp2350",
    real_board_name="rpipico2",
    platform="https://github.com/maxgerhardt/platform-raspberrypi.git",
    platform_packages="framework-arduinopico@https://github.com/earlephilhower/arduino-pico/releases/download/5.7.0/rp2040-5.7.0.zip",
    framework="arduino",
    board_build_core="earlephilhower",
    board_build_filesystem_size="0.5m",
    board_build_options=RP2350_CLOCK_OPTIONS,
)

RPI_PICO2_W = Board(
    board_name="rp2350w",
    real_board_name="rpipico2w",
    platform="https://github.com/maxgerhardt/platform-raspberrypi.git",
    platform_packages="framework-arduinopico@https://github.com/earlephilhower/arduino-pico/releases/download/5.7.0/rp2040-5.7.0.zip",
    framework="arduino",
    board_build_core="earlephilhower",
    # Sized by the OTA image, not by filesystem need. Arduino-Pico stages an
    # incoming OTA firmware *into the filesystem region* -- Updater.cpp:101
    # rejects with UPDATE_ERROR_SPACE when `&_FS_start + size > &_FS_end`,
    # and Updater.cpp:121 sets `updateStartAddress = &_FS_start`. So the
    # region has to be at least as large as the whole image, not merely large
    # enough for whatever the sketch stores.
    #
    # At the 0.5m this used to carry, the peer OTA flow reached the RP and
    # died there with `Update error: ERROR[4]: Not Enough Space`: the image is
    # 1,030,348 B against a 524,288 B region. Nothing in the log said so --
    # the C6 reported `servedRequests: 0`, and the reason only surfaced once
    # `rpOtaUpdateStatus` existed to carry it back.
    #
    # Only the sizes rpipico2w declares in boards.txt are selectable -- 0,
    # 64K, 128K, 256K, 512K, 1M, 2M, 3M -- because fbuild matches this string
    # against `menu.flash.<flash>_<fs>` and takes the geometry from the
    # matching entry. A value that matches nothing does not fail: it yields
    # fs_start == fs_end, and the build dies much later and much less
    # obviously in PicoOTA.cpp with `the comparison reduces to (0 > 130048)`.
    # 1.5m is such a value; do not "split the difference" here.
    #
    # 2m over 1m: 1M is 1,048,576 B against a 1,030,348 B image, an 18 KB
    # margin that the next commit to this sketch would erase. 2m keeps ~2x
    # headroom and still leaves 2,097,152 B for a sketch using 1,030,348.
    # See FastLED#3956.
    board_build_filesystem_size="2m",
    # Arduino-Pico's default IPv4 profile excludes BTstack. Enable the Pico W
    # BLE-capable archive so FastLED's RP2350W transport can link.
    board_build_options={"ipbtstack": "ipv4btcble", **RP2350_CLOCK_OPTIONS},
    # BTstackLib is required for FastLED BLE. HTTPUpdate is required by the
    # device-to-device OTA AutoResearch flow and must be explicit for fbuild
    # to compile/link the Arduino-Pico core library.
    lib_deps=["BTstackLib", "HTTPUpdate"],
)

# NXP LPC8xx family. There is no upstream Arduino-capable nxplpc platform,
# so use the FastLED fork (transferred from zackees/ in 2026-06-28) that
# layers framework-arduino-lpc8xx on top of the upstream platform-nxplpc.
#
# The `nxplpc@` prefix is a compatibility workaround for fbuild 2.3.15
# whose platform matcher only substring-matches `nxplpc` (no separator)
# and rejects the hyphenated `nxp-lpc` in the raw GitHub URL. The
# matcher fix landed as FastLED/fbuild#900 but was cut AFTER 2.3.15 was
# released (fbuild 2.3.15 released 20:09 UTC, matcher merge 21:47 UTC).
# Once fbuild 2.3.16 ships with #900 the `nxplpc@` prefix becomes
# redundant but stays valid project-ini syntax (name @ source URI).
_NXPLPC_PLATFORM = "nxplpc@https://github.com/FastLED/platform-nxp-lpc8xx.git#4804de671a3a43e204b0b742b8984380c5a1fe2b"
# The LPC8xx Arduino core comes from fbuild's built-in pin, framework-arduino-
# lpc8xx 547b5a7 since fbuild 2.5.52 (FastLED/fbuild#2078), which is the floor
# in pyproject.toml. A new fbuild that moves that pin moves the core with it.

# Preferred name for the LPC845 canary board target (FastLED #3220).
# `LPC845` is the canonical entry — `bash compile lpc845 …` and
# `bash autoresearch lpc845 …` are the documented spellings in
# `agents/docs/hardware-autoresearch.md`. `LPC845BRK` below is retained
# as a deprecated alias so pre-#3220 scripts and CI matrices keep
# working; it slates for removal one release / CI cycle after this
# lands (see #3220 acceptance).
LPC845 = Board(
    board_name="lpc845",
    platform=_NXPLPC_PLATFORM,
    framework="arduino",
)

# Deprecated alias — prefer `LPC845` above. Same platform + framework;
# named for the LPC845-BRK breakout board specifically. Kept working
# so `bash compile lpc845brk …` still resolves during the transition.
# FastLED #3220 tracks removal.
LPC845BRK = Board(
    board_name="lpc845brk",
    platform=_NXPLPC_PLATFORM,
    framework="arduino",
)

LPC804 = Board(
    board_name="lpc804",
    platform=_NXPLPC_PLATFORM,
    framework="arduino",
)

LPCXPRESSO845MAX = Board(
    board_name="lpcxpresso845max",
    platform=_NXPLPC_PLATFORM,
    framework="arduino",
)

LPCXPRESSO804 = Board(
    board_name="lpcxpresso804",
    platform=_NXPLPC_PLATFORM,
    framework="arduino",
)

STM32F103C8_BLUEPILL = Board(
    board_name="stm32f103c8",
    real_board_name="bluepill_f103c8",
    platform="ststm32",
)

# maple_mini_b20
STM32F103CB_MAPLEMINI = Board(
    board_name="stm32f103cb",
    real_board_name="maple_mini_b20",
    platform="ststm32",
)

STM32F103TB_TINYSTM = Board(
    board_name="stm32f103tb",
    real_board_name="hy_tinystm103tb",
    platform="ststm32",
)

ATTINY88 = Board(
    board_name="attiny88",
    platform="atmelavr",
)

# ATtiny1604
ATTINY1604 = Board(
    board_name="ATtiny1604",
    platform="atmelmegaavr",
)

# attiny4313
ATTINY4313 = Board(
    board_name="attiny4313",
    platform="atmelavr",
)

ATTINY1616 = Board(
    board_name="ATtiny1616",
    platform="atmelmegaavr",
)

UNO_R4_WIFI = Board(
    board_name="uno_r4_wifi",
    platform="renesas-ra",
    # I2S library auto-excluded due to missing r_i2s_api.h header in Arduino Renesas framework
)

NANO_EVERY = Board(
    board_name="nano_every",
    platform="atmelmegaavr",
)

ESP32DEV_I2S = Board(
    board_name="esp32dev_i2s",
    real_board_name="esp32dev",
    platform=ESP32_IDF_4_4_LATEST,
)

ESP32S3_RMT51 = Board(
    board_name="esp32rmt_51",
    real_board_name="esp32-s3-devkitc-1",
    platform=ESP32_IDF_5_3_PIOARDUINO,
    defines=[
        "FASTLED_RMT5=1",
    ],
)

# Teensy boards
TEENSY_LC = Board(
    board_name="teensylc",
    platform="teensy",
    framework="arduino",
)

TEENSY30 = Board(
    board_name="teensy30",
    platform="teensy",
    framework="arduino",
)

TEENSY31 = Board(
    board_name="teensy31",
    platform="teensy",
    framework="arduino",
)

TEENSY32 = Board(
    board_name="teensy32",
    real_board_name="teensy31",  # Teensy 3.2 uses the teensy31 board ID
    platform="teensy",
    framework="arduino",
)

TEENSY35 = Board(
    board_name="teensy35",
    platform="teensy",
    framework="arduino",
)

TEENSY36 = Board(
    board_name="teensy36",
    platform="teensy",
    framework="arduino",
)

TEENSY40 = Board(
    board_name="teensy40",
    platform="teensy",
    framework="arduino",
)

TEENSY41 = Board(
    board_name="teensy41",
    platform="teensy",
    framework="arduino",
)

# Basic Arduino boards
UNO = Board(
    board_name="uno",
    platform="atmelavr",
    framework="arduino",
)

NANO = Board(
    board_name="nano",
    real_board_name="nanoatmega328",
    platform="atmelavr",
    framework="arduino",
)

ATMEGA2560_MEGA = Board(
    board_name="mega",
    real_board_name="megaatmega2560",
    platform="atmelavr",
    framework="arduino",
)

ATMEGA32U4_LEONARDO = Board(
    board_name="leonardo",
    real_board_name="leonardo",
    platform="atmelavr",
    framework="arduino",
)

ATMEGA8A = Board(
    board_name="atmega8a",
    real_board_name="ATmega8",  # board ID (supports ATmega8/A)
    platform="atmelavr",
    framework="arduino",
    board_build_mcu="atmega8a",  # Override to specifically target ATmega8A
    lib_ignore=[
        "SoftwareSerial"
    ],  # ATmega8A lacks PCMSK registers needed by SoftwareSerial
)

# ESP8266 boards
ESP8266 = Board(
    board_name="esp8266",
    real_board_name="esp01",
    platform="espressif8266",
    framework="arduino",
)

# ATtiny boards
ATTINY85 = Board(
    board_name="attiny85",
    platform="atmelavr",
    framework="arduino",
)

DIGISPARK_TINY = Board(
    board_name="digispark-tiny",
    board_build_mcu="attiny85",
    # The registry only publishes Digistump core 1.7.2 and avr-gcc 5.4/7.3
    # packages, so the Arduino IDE 1.6.7 + avr-g++ 4.8.1 issue environment
    # cannot be pinned through platform_packages here.
    platform="atmelavr",
    platform_packages=(
        "\n\tframework-arduino-avr-digistump@1.7.2\n\ttoolchain-atmelavr@1.70300.191015"
    ),
    framework="arduino",
    build_flags=["-std=gnu++11"],
)

# Seeed XIAO ESP32S3 board – same platform, needs FASTLED_RMT5 macro removal
XIAO_ESP32S3 = Board(
    board_name="seeed_xiao_esp32s3",
    real_board_name="seeed_xiao_esp32s3",
    platform=ESP32_IDF_5_4_PIOARDUINO,
    board_build_flash_size="4MB",  # Set to 4MB for QEMU compatibility (default is 8MB)
    board_partitions="default.csv",  # Use default 4MB partition table for QEMU compatibility
    defines=None,
    build_unflags=[
        "-DFASTLED_RMT5=0",
        "-DFASTLED_RMT5",
        "-DARDUINO_USB_CDC_ON_BOOT=1",
        "-DARDUINO_USB_CDC_ON_BOOT",
    ],
    build_flags=[
        "-DARDUINO_USB_CDC_ON_BOOT=0",
        "-DFASTLED_ESP_FORCE_USB_SERIAL_JTAG=1",
    ],
)

# STM32F4 Black Pill board - addresses GitHub issue #726
STM32F411CE_BLACKPILL = Board(
    board_name="stm32f411ce",
    real_board_name="blackpill_f411ce",
    platform="ststm32",
)

# STM32 Nucleo-144 boards - addresses GitHub issue #2160
NUCLEO_F429ZI = Board(
    board_name="nucleo_f429zi",
    platform="ststm32",
)

NUCLEO_F439ZI = Board(
    board_name="nucleo_f439zi",
    platform="ststm32",
)

# Nucleo board for STM32G070
NUCLEO_G070RB = Board(
    board_name="nucleo_g070rb",
    platform="ststm32",
)

# Arduino UNO Q board support.
# This fbuild target is not ArduinoCore-zephyr: it uses the STM32duino
# STM32U585ZITxQ toolchain as a compile surrogate while preserving the UNO Q
# board macro that selects FastLED's board pin map. The core users actually
# have (arduino:zephyr:unoq) is compile-checked separately by
# .github/workflows/build_arduino_uno_q_zephyr.yml.
ARDUINO_UNO_Q = Board(
    board_name="arduino_uno_q",
    real_board_name="arduino_uno_q",
    platform="ststm32",
    framework="arduino",
    defines=["ARDUINO_UNO_Q"],
)

# Silicon Labs MGM240S boards (Arduino Nano Matter, SparkFun Thing Plus Matter)
# Uses Silicon Labs EFM32 platform with Arduino framework support
# Based on EFR32MG24 SoC with ARM Cortex-M33 @ 78MHz
MGM240S = Board(
    board_name="mgm240",
    real_board_name="sparkfun_thingplusmatter",
    platform="https://github.com/maxgerhardt/platform-siliconlabsefm32/archive/refs/heads/silabs-arduino.zip",
    framework="arduino",
)

# SAMD21 boards (Cortex-M0+ @ 48 MHz)
SAMD21G18A_FEATHER = Board(
    board_name="samd21",
    real_board_name="adafruit_feather_m0",
    platform="atmelsam",
    framework="arduino",
)

SAMD21G18A_ZERO = Board(
    board_name="samd21_zero",
    real_board_name="zeroUSB",
    platform="atmelsam",
    framework="arduino",
)

# SAMD21E (32-pin package): only SERCOM0-3 exist, unlike the G/J parts (#5373).
SAMD21E18A_GEMMA_M0 = Board(
    board_name="samd21e",
    real_board_name="adafruit_gemma_m0",
    platform="atmelsam",
    framework="arduino",
)

# SAMD51 boards (Cortex-M4F @ 120 MHz)
SAMD51J19A_FEATHER_M4 = Board(
    board_name="samd51j",
    real_board_name="adafruit_feather_m4",
    platform="atmelsam",
    framework="arduino",
)

SAMD51P20A_GRANDCENTRAL = Board(
    board_name="samd51p",
    real_board_name="adafruit_grand_central_m4",
    platform="atmelsam",
    framework="arduino",
)

# Builds with ADAFRUIT_METRO_M4_EXPRESS defined, which is the only SAMD51 board
# define that exercises the Metro M4 Express branch of fastpin_arm_d51.h.
SAMD51J19A_METRO_M4 = Board(
    board_name="metro_m4",
    real_board_name="adafruit_metro_m4",
    platform="atmelsam",
    framework="arduino",
)

# Teknic ClearCore (Microchip SAME53N19A, Cortex-M4F @ 120 MHz).
# This is an fbuild-native board; its vendor Arduino core is pinned by fbuild.
CLEARCORE_SAME53 = Board(
    board_name="clearcore",
    platform="atmelsam",
    framework="arduino",
    defines=[
        "FASTLED_USES_ARDUINO_AUDIO_INPUT=0",  # ClearCore core has no I2S.h
    ],
)


def _make_board_map(boards: list[Board]) -> dict[str, Board]:
    # make board map, but assert on duplicate board names
    board_map: dict[str, Board] = {}
    for board in boards:
        assert board.board_name not in board_map, (
            f"Duplicate board name: {board.board_name}"
        )
        board_map[board.board_name] = board
    return board_map


_BOARD_MAP: dict[str, Board] = _make_board_map(ALL)


def create_board(board_name: str, no_project_options: bool = False) -> Board:
    board: Board | None = None
    if no_project_options:
        board = Board(board_name=board_name, add_board_to_all=False)
    elif board_name in _BOARD_MAP:
        # Direct match on board_name (primary lookup)
        board = _BOARD_MAP[board_name]
    else:
        # Try reverse lookup by real_board_name (alias support)
        board = None
        for candidate in ALL:
            if candidate.real_board_name == board_name:
                board = candidate
                break

        # Case-insensitive fallback: some boards registered in `_BOARD_MAP`
        # use camelCase (`ATtiny1604`, `ATtiny1616`) while CI workflows and
        # docs frequently spell them lowercase. Resolving by lowercase
        # before falling through to a generic Board avoids
        # an undefined-env error at fbuild env-resolution time
        # (FastLED #2779).
        if board is None:
            target = board_name.lower()
            for candidate in ALL:
                if candidate.board_name.lower() == target:
                    board = candidate
                    break

        if board is None:
            # No match found - create generic board without special overrides
            # Assume fbuild will know what to do with it
            board = Board(board_name=board_name, add_board_to_all=False)

    assert board is not None
    return board.clone()
