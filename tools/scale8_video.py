"""Opt-in #5575/#5580 arithmetic experiment, not a compiler or hardware test.

With the project environment and host c++ on PATH:
    uv run --no-sync python tools/scale8_video.py          # #5591 and #5585
    uv run --no-sync python tools/scale8_video.py --direct # #5585 only
    uv run --no-sync python tools/scale8_video.py --signed-baseline # negative control

The source guards preprocess isolated headers with host c++, SCALE8_C=1
and FASTLED_SCALE8_FIXED=1. This does not verify target dispatch or macros
from included headers. Run the inactive-definition negative controls with:
    uv run --no-sync python -m unittest tools.test_scale8_video

Both paths cast the channel to unsigned int. The usual arithmetic conversions
convert the int scale operand to unsigned int before multiplication. The ATtiny
selector includes math/scale8_attiny.h, not its sibling math/scale8.h.

Reproduce the target probes with CXX set to avr-g++ 7.3.0 (MCU=-mmcu=attiny85)
or riscv32-esp-elf-g++ 15.2.0 (MCU empty):
    "$CXX" $MCU -Os -std=gnu++17 -Isrc -x c++ -E -dD -include platforms/scale8.h /dev/null
    "$CXX" $MCU -Os -Q --help=optimizers

Both preprocessed records had CHAR_BIT=8, u8=unsigned char, fract8=u8,
FASTLED_SCALE8_FIXED=1 and SCALE8_C=1. The latter selects direct channel
expressions in nscale8x{2,3}_video, NOT calls to the in-place helper. Both
compilers reported -fwrapv and -ftrapv disabled; AVR also reported
-fstrict-overflow enabled. Actual Arduino build dispatch and flags, emitted
instructions and size deltas remain unknown.

For distinct references each checked assignment reads only its own byte and
by-value scale. Exhausting each projection therefore covers all input tuples.
Counts are per expression, not calls: after signed overflow no later statement
is guaranteed. Aliased references instead compose sequential updates (e.g.
x2(x,x,128) with x=100 writes 51 then 26), not independent original inputs.
The per-step check still applies to each current byte, not a snapshot contract.
"""

import argparse
import re
from pathlib import Path
from time import perf_counter

from running_process import PIPE, RunningProcess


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
DIRECT = ("ij", "rgb")
PROBES = ((0, 0), (0, 255), (1, 1), (255, 0), (255, 128), (255, 129), (255, 255))


def check_direct_source(source: str, channels: str) -> None:
    """Pin the C branch, including channel identity, write order and shared bias."""
    name = f"nscale8x{len(channels)}_video"
    refs = ", ".join(f"u8 &{c}" for c in channels)
    assignments = " ".join(
        f"{c} = ({c} == 0) ? 0 : (((unsigned){c} * (int)(scale)) >> 8) + nonzeroscale;"
        for c in channels
    )
    expected = (
        f"LIB8STATIC void {name}({refs}, fract8 scale) FL_NO_EXCEPT {{ "
        "#if SCALE8_C == 1 u8 nonzeroscale = (scale != 0) ? 1 : 0; "
        f"{assignments} #elif SCALE8_AVRASM == 1"
    )
    normalized = " ".join(source.split())
    body = expected.replace("#if SCALE8_C == 1 ", "").replace(
        "#elif SCALE8_AVRASM == 1", "}"
    )
    if normalized.count(expected) != 1 or active_source(source).count(body) != 1:
        raise ValueError(f"Recheck the direct C model for {name}: source changed")


def active_source(source: str) -> str:
    """Select the modelled branch, omitting includes to preserve signature macros."""
    isolated = "\n".join(
        line
        for line in source.splitlines()
        if not line.startswith(("#include", "#pragma"))
    )
    active = RunningProcess.run(
        [
            "c++",
            "-E",
            "-P",
            "-x",
            "c++",
            "-DSCALE8_C=1",
            "-DFASTLED_SCALE8_FIXED=1",
            "-",
        ],
        input=isolated,
        encoding="utf-8",
        stdout=PIPE,
        check=True,
    ).stdout
    # Preprocessing retains literals. Mask them before whitespace folding so a
    # quoted copy cannot stand in for a missing function (including raw strings).
    code = re.sub(
        r"\b[0-9][\w.]*('[\w.]+)+|"  # Numeric digit separators, not quotes.
        r'R"([^\s()\\]{0,16})\(.*?\)\2"|'
        r'"(?:\\.|[^"\\])*"|'
        r"'(?:\\.|[^'\\])*'",
        "<literal>",
        active,
        flags=re.DOTALL,
    )
    return " ".join(code.split())


def check_source(source: str, prefix: str, name: str) -> None:
    """Reject drift in the signature, assignment, return or modelled expression."""
    expression = "(((unsigned)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0)"
    if name.startswith("nscale"):
        signature = f"void {name}(u8 &i, fract8 scale)"
        body = f"i = {expression};"
    else:
        signature = f"u8 {name}(u8 i, fract8 scale)"
        body = f"u8 j = {expression}; return j;"
    declaration = f"{prefix} {signature} FL_NO_EXCEPT"
    expected = f"{declaration} {{ {body} }}"
    active = active_source(source)
    if active.count(declaration) != 1 or expected not in active:
        raise ValueError(f"Recheck the arithmetic model for {name}: source changed")


def check_pairs(bits: int, unsigned: bool, *, direct: bool = False) -> bool:
    """Check the promoted product type and compare each output to a wide oracle."""
    modulus = 1 << bits
    maximum = modulus - 1 if unsigned else modulus // 2 - 1
    overflows = defined_errors = wrap_errors = 0
    for i in range(256):
        for scale in range(256):
            # Independent wide specification: zero or one above the quotient.
            wide = i * scale
            oracle = 0 if wide == 0 else wide // 256 + 1
            if direct and i == 0:
                # The ternary skips both multiplication and bias.
                overflow = False
                byte = 0
            else:
                product = i * scale
                overflow = product > maximum
                overflows += overflow
                # Overflow has NO standard signed result. Separately model two's
                # complement wrap, arithmetic shift, then conversion to u8.
                intermediate = product - modulus if overflow else product
                bias = int(scale != 0) if direct else int(bool(i and scale))
                byte = ((intermediate >> 8) + bias) & 255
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
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument(
        "--signed-baseline",
        action="store_true",
        help="simulate the former signed scalar product (expected to fail on 16-bit int)",
    )
    mode.add_argument("--direct", action="store_true", help="skip scalar helpers")
    args = parser.parse_args()
    unsigned = not args.signed_baseline
    start = perf_counter()
    passed = True
    direct_source = (PLATFORMS / "scale8.h").read_text(encoding="utf-8")
    for channels in DIRECT:
        check_direct_source(direct_source, channels)
    for header, prefix, bits in TARGETS:
        if not args.direct:
            source = (PLATFORMS / header).read_text(encoding="utf-8")
            for name in HELPERS:
                check_source(source, prefix, name)
                print(
                    header,
                    name,
                    bits,
                    "unsigned source" if unsigned else "simulated signed baseline",
                )
                if not check_pairs(bits, unsigned):
                    passed = False
        for channels in DIRECT:
            for channel in channels:
                print(
                    "scale8.h",
                    f"nscale8x{len(channels)}_video.{channel}",
                    bits,
                    "unsigned source",
                )
                if not check_pairs(bits, unsigned=True, direct=True):
                    passed = False
    print(f"Elapsed: {perf_counter() - start:.3f}s")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
