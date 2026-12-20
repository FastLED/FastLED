"""Opt-in #5575 arithmetic experiment, not a compiler or hardware test.

From the repository root, run in order:
    uv run --no-project python tools/scale8_video.py             # RED (exit 1)
    uv run --no-project python tools/scale8_video.py --unsigned  # GREEN (exit 0)

Reproduce the target probes with CXX set to avr-g++ 7.3.0 (MCU=-mmcu=attiny85)
or riscv32-esp-elf-g++ 15.2.0 (MCU empty):
    "$CXX" $MCU -Os -std=gnu++17 -Isrc -x c++ -E -dD -include platforms/scale8.h /dev/null
    "$CXX" $MCU -Os -Q --help=optimizers

Both preprocessed records had CHAR_BIT=8, u8=unsigned char, fract8=u8,
FASTLED_SCALE8_FIXED=1 and SCALE8_C=1. The latter selects direct channel
expressions in nscale8x{2,3}_video, NOT calls to the in-place helper. Those
expressions are outside this three-helper experiment. Header and int width
are listed below. Both compilers reported -fwrapv and -ftrapv disabled; AVR
also reported -fstrict-overflow enabled. These are standalone probes, not
complete Arduino build records; extra board flags and emitted code are unknown.
"""

import argparse
from pathlib import Path
from time import perf_counter


PLATFORMS = Path(__file__).resolve().parents[1] / "src" / "platforms"
TARGETS = (
    ("avr/attiny/math/scale8_attiny.h", "inline", 16),
    ("shared/scale8.h", "FL_ALWAYS_INLINE", 32),
)
HELPERS = (
    "scale8_video",
    "scale8_video_LEAVING_R1_DIRTY",
    "nscale8_video_LEAVING_R1_DIRTY",
)
PROBES = ((0, 255), (255, 0), (255, 128), (255, 129), (255, 255))


def check_source(source: str, prefix: str, name: str) -> None:
    """Reject drift in the signature, assignment, return or modelled expression."""
    expression = "(((int)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0)"
    if name.startswith("nscale"):
        signature = f"void {name}(u8 &i, fract8 scale)"
        body = f"i = {expression};"
    else:
        signature = f"u8 {name}(u8 i, fract8 scale)"
        body = f"u8 j = {expression}; return j;"
    expected = f"{prefix} {signature} FL_NO_EXCEPT {{ {body} }}"
    if " ".join(source.split()).count(expected) != 1:
        raise ValueError(f"Recheck the arithmetic model for {name}: source changed")


def check_pairs(bits: int, unsigned: bool) -> bool:
    """The casts force int multiplication; candidate replaces both with unsigned int."""
    modulus = 1 << bits
    maximum = modulus - 1 if unsigned else modulus // 2 - 1
    overflows = defined_errors = wrap_errors = 0
    for i in range(256):
        for scale in range(256):
            oracle = (i * scale) // 256 + int(i != 0 and scale != 0)
            product = i * scale
            overflow = product > maximum
            overflows += overflow
            # Overflow has NO standard signed result. Separately model two's
            # complement wrap, arithmetic shift, then conversion to u8.
            intermediate = product - modulus if overflow else product
            byte = ((intermediate >> 8) + (1 if i and scale else 0)) & 255
            if overflow:
                wrap_errors += byte != oracle
            else:
                defined_errors += byte != oracle
            if (i, scale) in PROBES:
                status = "overflow; hypothetical wrap" if overflow else "defined"
                print(f"  ({i},{scale}) oracle={oracle} {status}={byte}")
    print(
        f"  pairs=65536 overflow={overflows} defined_mismatches={defined_errors} wrap_only_mismatches={wrap_errors}"
    )
    return overflows == defined_errors == wrap_errors == 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--unsigned",
        action="store_true",
        help="model unsigned int casts instead of int",
    )
    unsigned: bool = parser.parse_args().unsigned
    start = perf_counter()
    passed = True
    for header, prefix, bits in TARGETS:
        source = (PLATFORMS / header).read_text(encoding="utf-8")
        for name in HELPERS:
            check_source(source, prefix, name)
            print(
                header,
                name,
                bits,
                "unsigned candidate" if unsigned else "signed baseline",
            )
            if not check_pairs(bits, unsigned):
                passed = False
    print(f"Elapsed: {perf_counter() - start:.3f}s")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
