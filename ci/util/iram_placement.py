"""Check that FastLED's ESP32 interrupt functions were linked into RAM.

A placement macro that expands to nothing compiles, links and runs, so only the
linked image can show the mistake (see issue #5779). ``bash compile`` runs this
on ESP32 images. Images without the listed functions pass.
"""

import re
import struct
from dataclasses import dataclass
from pathlib import Path

from ci.util.linked_drivers import linked_drivers_error, requires_parlio_only
from ci.util.paths import PROJECT_ROOT


_EXAMPLES = PROJECT_ROOT / "examples"


@dataclass(frozen=True)
class IramFunction:
    """An interrupt function that must be in RAM wherever it is linked."""

    name: str
    # (board, example) builds that always link it. Its absence there means the
    # function was renamed or dropped, and the check has stopped covering it.
    required_in: tuple[tuple[str, str], ...] = ()

    def is_required(self, board: str, example: str) -> bool:
        """True for listed builds. `example` is a path, relative to examples/."""
        sketch = (_EXAMPLES / example).resolve()
        return any(
            board == b and sketch == (_EXAMPLES / e).resolve()
            for b, e in self.required_in
        )

    def matches(self, symbol: str) -> bool:
        """True for this function's symbol and for compiler clones of it."""
        # extern "C" keeps the plain name; a clone adds a suffix such as ".part.0".
        if symbol.split(".")[0] == self.name:
            return True
        mangled = "".join(f"{len(part)}{part}" for part in self.name.split("::"))
        return re.search(rf"(?<!\d){mangled}(?![0-9a-z_])", symbol) is not None


IRAM_FUNCTIONS: tuple[IramFunction, ...] = (
    # LCD_CAM clockless (ESP32-S3)
    IramFunction(
        "ChannelDriverLcdClockless::isrChunkDone",
        required_in=(("esp32s3", "AutoResearch"),),
    ),
    IramFunction("ChannelDriverLcdClockless::notifyWorkerFromIsr"),
    # PARLIO completion interrupt and its deferred refill request
    IramFunction("ParlioEngine::txDoneCallback"),
    IramFunction("ParlioPeripheralESPImpl::requestRefill"),
    # fl::isr timers on ESP-IDF 3 and 4
    IramFunction("timer_isr_wrapper_idf3"),
    IramFunction("timer_isr_callback_idf4"),
    # Public RISC-V handlers (ESP32-C3/C6), extern "C"
    IramFunction("fastled_riscv_official_handler"),
    IramFunction("fastled_riscv_experimental_handler"),
    IramFunction("fastled_riscv_rmt_official_handler"),
    IramFunction("fastled_riscv_rmt_experimental_handler"),
    IramFunction("Rmt5EncoderImpl::encodeCallback"),
    IramFunction("Rmt5EncoderImpl::resetCallback"),
    IramFunction("txDoneCallbackWrapper"),
)


def read_elf32_symbols(elf: Path) -> dict[str, int]:
    """Return name -> address for each symbol of a little-endian ELF32 file.

    Other ELF classes return nothing: no ESP32 image uses them.
    """
    data = elf.read_bytes()
    if data[:4] != b"\x7fELF":
        raise ValueError("not an ELF file")
    if data[4:6] != b"\x01\x01":
        return {}
    (shoff,) = struct.unpack_from("<I", data, 32)
    shentsize, shnum = struct.unpack_from("<HH", data, 46)
    sections = [
        struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)
    ]
    symbols: dict[str, int] = {}
    for section in sections:
        section_type, offset, size, link = (
            section[1],
            section[4],
            section[5],
            section[6],
        )
        if section_type != 2:  # SHT_SYMTAB
            continue
        names = sections[link][4]
        for entry in range(offset, offset + size, 16):
            name_offset, value = struct.unpack_from("<II", data, entry)
            start = names + name_offset
            name = data[start : data.index(b"\0", start)].decode("ascii", "replace")
            if name:
                symbols[name] = value
    return symbols


def find_iram_placement_errors(
    symbols: dict[str, int], board: str, example: str
) -> list[str]:
    """Return one message per listed function that is missing or not in RAM."""
    start = symbols.get("_iram_start")
    end = symbols.get("_iram_end")
    errors: list[str] = []
    for function in IRAM_FUNCTIONS:
        matches = {n: a for n, a in symbols.items() if function.matches(n)}
        if not matches and function.is_required(board, example):
            errors.append(
                f"{function.name} is not in the {board} {example} image; "
                "update ci/util/iram_placement.py if it was renamed"
            )
        for name, address in sorted(matches.items()):
            if start is None or end is None:
                errors.append(f"{name}: image has no _iram_start/_iram_end symbols")
            elif not start <= address < end:
                errors.append(
                    f"{name} is at 0x{address:08x}, outside RAM "
                    f"0x{start:08x}-0x{end:08x}; mark its definition IRAM_ATTR"
                )
    return errors


def check_elf(
    elf: Path | None, board: str, example: str, *, check_drivers: bool = True
) -> list[str]:
    """Check placement and default drivers from a single ELF symbol table."""
    if elf is None:
        if (check_drivers and requires_parlio_only(board, example)) or any(
            f.is_required(board, example) for f in IRAM_FUNCTIONS
        ):
            return [f"no firmware.elf found for {board} {example}"]
        return []
    try:
        symbols = read_elf32_symbols(elf)
    except (OSError, ValueError, IndexError, struct.error) as e:
        return [f"cannot read {elf}: {e}"]
    errors: list[str] = find_iram_placement_errors(symbols, board, example)
    # Extra defines can select another driver. IRAM checks always apply.
    if check_drivers:
        error: str | None = linked_drivers_error(symbols, board, example)
        if error:
            errors.append(f"{board} {example} {error}")
    return errors
