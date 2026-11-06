"""Source regression guards only; real SDK route evidence is still required."""

import re
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def _policy() -> str:
    source = (ROOT / "src/platforms/esp/32/core/fastpin_esp32.h").read_text()
    match = re.search(r"struct\s+BitbangPin\s*<\s*FastPin\s*<\s*PIN\s*>\s*>", source)
    assert match is not None, "the production ESP32 bit-bang policy must exist"
    return source[
        match.start() : source.index("#pragma GCC diagnostic pop", match.end())
    ]


def test_esp32_bitbang_policy_retains_portable_write_fallback():
    policy = _policy()
    assert not re.search(r"kAtomicWrite\s*=\s*true\s*;", policy), (
        "forced portable and user-defined pins must not inherit raw native writes"
    )
    assert re.search(
        r"BitbangPinDefaults\s*<\s*FastPin\s*<\s*PIN\s*>\s*>\s*::\s*template\s+write\s*<\s*BIT\s*>\s*\(\s*value\s*\)",
        policy,
    ), "the fallback must call the actual shared portable writer"


def test_esp32_bitbang_policy_inherits_reviewed_delay_backend():
    policy = _policy()
    assert not re.search(r"\bdelay\s*\(", policy), (
        "a policy-local override would bypass the reviewed shared delay backend"
    )
    assert "__clock_cycles" not in policy
    assert "BitbangPinDefaults<FastPin<PIN>>" in policy


def test_esp32_bitbang_native_raw_write_checks_legality_and_keeps_barriers():
    policy = _policy()
    legality = re.search(
        r"(?:static_assert|FL_STATIC_ASSERT)\s*\(\s*Esp32OutputPinValidity\s*<\s*PIN\s*>\s*::\s*value\s*,",
        policy,
    )
    assert legality is not None, "raw MMIO must not bypass the shared output policy"
    store = policy.index("writeBitSetClearNoBranch<BIT>")
    barriers = list(re.finditer(r"gpioStoreBarrier\s*\(\s*\)\s*;", policy))
    assert len(barriers) == 2
    assert legality.start() < barriers[0].start() < store < barriers[1].start()
