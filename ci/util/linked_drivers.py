"""Check which LED drivers a freshly linked sketch contains."""

import struct
from collections.abc import Iterable
from pathlib import Path

from ci.util.iram_placement import read_elf32_symbols
from ci.util.paths import PROJECT_ROOT


_EXAMPLES = PROJECT_ROOT / "examples"
# The default driver of these boards sends clockless and clocked strips, so a
# plain sketch must not link another one (FastLED#5803).
_PARLIO_ONLY = (("esp32c6", "Blink"), ("esp32c6", "Apa102"))
_OTHER_DRIVERS = {
    "rmt_new_tx_channel": "RMT",
    "spi_bus_initialize": "SPI",
}


def linked_drivers_error(symbols: Iterable[str]) -> str | None:
    """Say what is wrong with the drivers among the symbols, or None."""
    names = set(symbols)
    if "parlio_new_tx_unit" not in names:
        return "does not link the PARLIO driver"
    extra = [name for symbol, name in _OTHER_DRIVERS.items() if symbol in names]
    if extra:
        return f"links {' and '.join(extra)}, but uses only PARLIO"
    return None


def check_linked_drivers(elf: Path | None, board: str, example: str) -> str | None:
    """Check one linked image. A read failure is an error, never an exception."""
    sketch = (_EXAMPLES / example).resolve()
    if not any(
        board == b and sketch == (_EXAMPLES / e).resolve() for b, e in _PARLIO_ONLY
    ):
        return None
    if elf is None:
        return "has no firmware.elf, so its drivers cannot be checked"
    try:
        symbols = read_elf32_symbols(elf)
    except (OSError, ValueError, IndexError, struct.error) as e:
        return f"cannot be checked: {e}"
    return linked_drivers_error(symbols)
