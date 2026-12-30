"""Check which LED drivers a freshly built sketch contains."""

from pathlib import Path
from typing import cast

from running_process import PIPE, CalledProcessError, RunningProcess, TimeoutExpired

from ci.util.firmware_elf import find_fbuild_elf
from ci.util.json_types import as_object, get_object, get_str, load_json


# The default driver of these boards sends clockless and clocked strips, so a
# plain sketch must not link another one (FastLED#5803).
_PARLIO_ONLY = {("esp32c6", "Blink"), ("esp32c6", "Apa102")}
_OTHER_DRIVERS = {
    "rmt_new_tx_channel": "RMT",
    "spi_bus_initialize": "SPI",
}


def linked_drivers_error(nm_output: str) -> str | None:
    """Say what is wrong with the drivers in an `nm` listing, or None."""
    symbols = {line.split()[-1] for line in nm_output.splitlines() if line.split()}
    if "parlio_new_tx_unit" not in symbols:
        return "does not link the PARLIO driver"
    extra = [name for symbol, name in _OTHER_DRIVERS.items() if symbol in symbols]
    if extra:
        return f"links {' and '.join(extra)}, but uses only PARLIO"
    return None


def check_linked_drivers(build_dir: Path, board: str, example: str) -> str | None:
    """Check the ELF that was just built for `example`. Return an error or None."""
    if (board, example) not in _PARLIO_ONLY:
        return None
    # Only this example's own build_info: another one may name another sketch.
    info_path = build_dir / f"build_info_{example}.json"
    if not info_path.exists():
        return f"has no {info_path.name}, so its drivers cannot be checked"
    try:
        build_info = as_object(load_json(info_path.read_text(encoding="utf-8")))
        board_info = get_object(build_info, board)
        elf = find_fbuild_elf(board_info, build_dir)
        nm = get_str(get_object(board_info, "aliases"), "nm")
    except (OSError, ValueError) as exc:
        return f"cannot read {info_path.name}: {exc}"
    if elf is None or not nm:
        return f"has no ELF or no nm in {info_path.name} to list its drivers"
    try:
        result = RunningProcess.run(
            [nm, str(elf)],
            stdout=PIPE,
            stderr=PIPE,
            text=True,
            check=True,
            timeout=30,
            encoding="utf-8",
            errors="replace",
        )
    except (OSError, RuntimeError, CalledProcessError, TimeoutExpired) as exc:
        return f"cannot list drivers with nm for {elf.name}: {exc}"
    return linked_drivers_error(cast(str, result.stdout or ""))
