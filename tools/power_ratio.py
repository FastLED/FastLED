"""Pilot A (#5565): run `bash tools/verify-power` at the repository root.

Requires Linux, jq, uv and trusted existing .build/fbuild/{uno,esp32dev}/
build_info.json outputs. Never run with someone else's metadata: it names
executables. The script neither provisions boards nor builds firmware.

Source mapping reviewed at 321bc5eb7d (src/power_mgt.cpp.hpp:408-424).
The digest guards this manual translation, not the preprocessed TU. Assume
no macro changes to the body, fl::u32/u8 behave as the compiler's unsigned
32/8-bit types, and den != 0. The counter promotes to int, increments from
0 to 8 without wrap and fails bit < 8 exactly then. Each entry bound on r
makes den-r positive and representable. Both selected remainder updates
are checked at the next entry, including at depth eight. q has at most
seven bits before each shift, so OR inserts a bit without overflow. The
floor checks exclude underflow of the final decrement. This is a proof of
the integer model under those assumptions, not automatic C++ verification.

The wrapper separately replays one witness with the extracted function,
constexpr and C++14 probe flags, not production optimization or SDK flags.
The mutation changes >= to > only in the final correction: 256 % 3 == 1,
so 1/3 returns 84 instead of 85. Compiler checks do not establish object
identity (#5568), caller preconditions, or physical current. A changed
source digest, unsupported target or unknown solver answer blocks success.
"""

import resource
import time

import z3


LIMIT = 2**32


def check() -> None:
    num, den = z3.Ints("num den")
    solver = z3.SolverFor("QF_LIA")
    solver.set(timeout=5000)
    solver.add(0 <= num, num < LIMIT, 0 < den, den < LIMIT)

    def require(property_: z3.BoolRef) -> None:
        result = solver.check(z3.Not(property_))
        if result == z3.sat:
            raise SystemExit(f"counterexample: {solver.model()}")
        if result != z3.unsat:
            raise SystemExit(f"unknown: {solver.reason_unknown()}")

    # Model the early return too. The clipped oracle yields 255 exactly
    # when the unbounded quotient is at least 255 (den is positive).
    saturated = z3.IntVal(255)
    require(z3.Implies(num >= den, z3.And(saturated == 255, 255 * num >= 255 * den)))
    solver.add(num < den)

    # Split all eight decisions so q is concrete and q*den stays linear.
    def visit(bit: int, q: int, r: z3.ArithRef) -> None:
        require(z3.And(0 <= r, r < den, 0 <= q < 2**bit))
        if bit == 8:
            # Independent floor oracle, without division or machine overflow.
            for guard, value in ((r >= num, q), (r < num, q - 1)):
                require(
                    z3.Implies(
                        guard,
                        z3.And(
                            0 <= value < 256,
                            value * den <= 255 * num,
                            255 * num < (value + 1) * den,
                        ),
                    )
                )
            return
        gap = den - r
        for guard, digit, remainder in ((r >= gap, 1, r - gap), (r < gap, 0, r + r)):
            solver.push()
            solver.add(guard)
            visit(bit + 1, (q << 1) | digit, remainder)
            solver.pop()

    visit(0, 0, num)


if __name__ == "__main__":
    start = time.monotonic()
    check()
    print(
        f"Z3 {z3.get_version_string()}: integer model proved under stated assumptions"
    )
    print(
        f"{time.monotonic() - start:.3f}s; peak RSS (Linux KiB):",
        resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
    )
