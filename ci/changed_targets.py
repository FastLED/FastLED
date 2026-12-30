"""Which boards a change builds: the one path-to-board table for every trigger.

The policy (docs/CI_MODES.md): FastLED normalizes its environment, so code that
compiles on one platform is assumed to compile on all of them.

- A change under one platform's directory builds only the board that represents
  that platform.
- Any other change under `src/` or `examples/`, including a path this table
  does not know, is shared code and builds `SHARED_BOARD` alone. The host tests
  run as well.
- Docs, tests, CI and agent files build no board.
- `ci/nightly_boards.py` builds every board once a night, and labels
  (`ci-platform:*`) add boards to a pull request.

`ci-labels.yml` (pull requests, the merge queue and pushes to master), the
memory report and the ESP32-S3 bloat gate all read this table.

    uv run ci/changed_targets.py --changed-file changed.txt --boards
    uv run ci/changed_targets.py --changed-file changed.txt --json
    uv run ci/changed_targets.py --changed-file changed.txt --affects esp32
"""

from __future__ import annotations

import argparse
import json
import sys
from dataclasses import dataclass
from pathlib import Path


COMMON = "common"

# Shared code builds here. `uno` has the smallest toolchain, and its Blink
# compiles in well under a minute. AVR is also the platform least like the
# Linux host that runs the tests: 16-bit int, no C++ standard library.
SHARED_BOARD = "uno"


@dataclass(frozen=True, slots=True)
class Platform:
    """The family a directory belongs to and the board that stands for it."""

    family: str
    boards: tuple[str, ...]


# Directories that only the host or WASM build compiles: no firmware to build.
HOST_DIRS = frozenset({"apple", "posix", "stub", "wasm", "win"})

# Directory below src/platforms/. The longest matching prefix wins. A directory
# with no row, and every file directly in src/platforms/ or src/platforms/arm/,
# is shared code. That includes platforms no CI board covers (nrf51, wch).
PLATFORMS: dict[str, Platform] = {
    "avr": Platform("avr", ("uno",)),
    "avr/attiny": Platform("avr", ("attiny85",)),
    "avr/atmega/m2560": Platform("avr", ("mega",)),
    "avr/atmega/m32u4": Platform("avr", ("leonardo",)),
    "avr/atmega/m4809": Platform("avr", ("nano_every",)),
    # Headers directly in esp/ reach both chips' toolchains.
    "esp": Platform("esp", ("esp32s3", "esp8266")),
    "esp/8266": Platform("esp8266", ("esp8266",)),
    "esp/32": Platform("esp32", ("esp32s3",)),
    # The ESP32-S3 has no PARLIO peripheral, so it would compile this to nothing.
    "esp/32/drivers/parlio": Platform("esp32", ("esp32c6",)),
    "esp/32/drivers/parlio_rx": Platform("esp32", ("esp32c6",)),
    # FASTLED_ESP32_HAS_I2S is the original ESP32 only; i2s/ also holds the S3's.
    "esp/32/drivers/i2s": Platform("esp32", ("esp32dev", "esp32s3")),
    "esp/32/drivers/i2s_rx": Platform("esp32", ("esp32dev",)),
    "esp/32/drivers/i2s_spi": Platform("esp32", ("esp32dev",)),
    # RMT4 is what ESP-IDF 4 and older use; IDF 5 builds compile RMT5 instead.
    "esp/32/drivers/rmt/rmt_4": Platform("esp32", ("esp32dev_idf44",)),
    "esp/32/drivers/rmt_rx/rmt_rx_4": Platform("esp32", ("esp32dev_idf44",)),
    # Only the ESP32-P4 has the RGB LCD driver and the H.264 decoder.
    "esp/32/drivers/lcd_cam": Platform("esp32", ("esp32p4",)),
    "esp/32/codec": Platform("esp32", ("esp32p4",)),
    # Only the RISC-V file here is part of any build.
    "esp/32/interrupts": Platform("esp32", ("esp32c6",)),
    "teensy": Platform("teensy", ("teensy41",)),
    "arm/teensy": Platform("teensy", ("teensy41",)),
    "arm/teensy/teensy31_32": Platform("teensy", ("teensy31",)),
    "arm/teensy/teensy3_common": Platform("teensy", ("teensy31",)),
    "arm/teensy/kinetis_spi": Platform("teensy", ("teensy31",)),
    "arm/teensy/teensy36": Platform("teensy", ("teensy36",)),
    "arm/teensy/teensy_lc": Platform("teensy", ("teensylc",)),
    "arm/mxrt1062": Platform("teensy", ("teensy41",)),
    "arm/k20": Platform("teensy", ("teensy31",)),
    "arm/mk20dx": Platform("teensy", ("teensy31",)),
    "arm/k66": Platform("teensy", ("teensy36",)),
    "arm/kl26": Platform("teensy", ("teensylc",)),
    "arm/rp": Platform("rp", ("rp2040",)),
    "arm/rp/rp2350": Platform("rp", ("rp2350",)),
    "arm/nrf52": Platform("nrf52", ("nrf52840_dk",)),
    "arm/stm32": Platform("stm32", ("stm32f103c8",)),
    "arm/giga": Platform("stm32", ("stm32h747xi",)),
    "arm/samd": Platform("samd", ("samd21",)),
    "arm/d21": Platform("samd", ("samd21",)),
    "arm/d51": Platform("samd", ("samd51j",)),
    "arm/same53": Platform("samd", ("clearcore",)),
    "arm/sam": Platform("sam", ("sam3x8e_due",)),
    "arm/renesas": Platform("renesas", ("uno_r4_wifi",)),
    "arm/mgm240": Platform("silabs", ("mgm240",)),
    "arm/silabs": Platform("silabs", ("mgm240",)),
    "arm/lpc": Platform("lpc", ("lpc845",)),
    "apollo3": Platform("apollo3", ("apollo3_red",)),
}

# Files below esp/32 whose name says that the directory's board skips them. The
# first match wins over the directory.
ESP32_FILES: tuple[tuple[str, Platform], ...] = (
    ("idf3", Platform("esp32", ("esp32dev_idf33",))),
    ("idf4", Platform("esp32", ("esp32dev_idf44",))),
    ("riscv", Platform("esp32", ("esp32c6",))),
)

# Files outside src/ and examples/ that change how a board builds.
BUILD_FILES = frozenset(
    {
        "CMakeLists.txt",
        "component.mk",
        "idf_component.yml",
        "library.json",
        "library.properties",
        "platformio.ini",
    }
)


def _parts(path: str) -> list[str]:
    return path.strip().replace("\\", "/").split("/")


def _is_doc(path: str) -> bool:
    # Not every .txt: src/CMakeLists.txt is a build file.
    return path.strip().lower().endswith((".md", "readme.txt"))


def platform_for(path: str) -> Platform | None:
    """The table row for one path, or None when no single platform owns it."""
    parts = _parts(path)
    if parts[:2] != ["src", "platforms"]:
        return None
    directory = parts[2:-1]
    if directory[:2] == ["esp", "32"]:
        for word, platform in ESP32_FILES:
            if word in parts[-1].lower():
                return platform
    for length in range(len(directory), 0, -1):
        found = PLATFORMS.get("/".join(directory[:length]))
        if found is not None:
            return found
    return None


def _is_host_only(path: str) -> bool:
    parts = _parts(path)
    return (
        len(parts) > 3 and parts[:2] == ["src", "platforms"] and parts[2] in HOST_DIRS
    )


def boards_for(paths: list[str]) -> list[str]:
    """Boards to build for a change set. Deleted and renamed files count too."""
    boards: set[str] = set()
    for path in paths:
        if not path.strip() or _is_doc(path) or _is_host_only(path):
            continue
        platform = platform_for(path)
        if platform is not None:
            boards.update(platform.boards)
        elif _parts(path)[0] in ("src", "examples") or path.strip() in BUILD_FILES:
            boards.add(SHARED_BOARD)
    return sorted(boards)


def classify(path: str) -> str | None:
    """Return the platform family for one changed path, or None to ignore it.

    The literal `COMMON` means the change can affect every platform.
    """
    if _is_host_only(path):
        return None
    platform = platform_for(path)
    # CI scripts, workflow files and docs only exercise the tooling, but a gate
    # that asks "can this affect my board" has to assume they can.
    return platform.family if platform is not None else COMMON


def affected(paths: list[str]) -> tuple[bool, frozenset[str]]:
    """Split changed paths into (touches_common, affected_platforms).

    `affected_platforms` never contains `COMMON`; `touches_common` carries
    that bit instead so callers can apply the "common code" rule directly.
    """
    platforms: set[str] = set()
    common = False
    for path in paths:
        family = classify(path)
        if family is None:
            continue
        if family == COMMON:
            common = True
        else:
            platforms.add(family)
    return common, frozenset(platforms)


def affects_platform(paths: list[str], platform: str) -> bool:
    """True when the change can move `platform`'s build (common code counts).

    A shared ESP header classifies as the `esp` family, which moves both the
    ESP32 and the ESP8266 builds.
    """
    common, platforms = affected(paths)
    if common or platform in platforms:
        return True
    return "esp" in platforms and platform in ("esp32", "esp8266")


def _read_changed(path: Path) -> list[str]:
    return [
        line.strip()
        for line in path.read_text(encoding="utf-8").splitlines()
        if line.strip()
    ]


class Args(argparse.Namespace):
    changed_file: Path = Path()
    boards: bool = False
    json: bool = False
    affects: str | None = None


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "--changed-file",
        type=Path,
        required=True,
        help="File with one changed path per line (git diff --name-only output).",
    )
    parser.add_argument(
        "--boards",
        action="store_true",
        help="Print the boards this change builds as a JSON list.",
    )
    parser.add_argument(
        "--json", action="store_true", help="Print the classification as JSON."
    )
    parser.add_argument(
        "--affects",
        metavar="PLATFORM",
        help="Exit 0 if the change can affect PLATFORM (or common code), 1 otherwise.",
    )
    args = parser.parse_args(namespace=Args())

    paths = _read_changed(args.changed_file)
    if args.boards:
        print(json.dumps(boards_for(paths)))
        return 0
    common, platforms = affected(paths)
    if args.affects:
        return 0 if affects_platform(paths, args.affects) else 1
    if args.json:
        sys.stdout.write(
            json.dumps(
                {"common": common, "platforms": sorted(platforms)}, sort_keys=True
            )
            + "\n"
        )
        return 0
    if common:
        print("common")
    for platform in sorted(platforms):
        print(platform)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
