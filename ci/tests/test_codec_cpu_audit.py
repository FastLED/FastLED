from __future__ import annotations

import importlib.util
import json
import os
import sys
from pathlib import Path

import pytest

from ci.codec_cpu.audit import _target_tools
from ci.meson import native_launchers


ROOT = Path(__file__).resolve().parents[2]
MODULE_PATH = ROOT / "ci" / "codec_cpu" / "audit.py"
SPEC = importlib.util.spec_from_file_location("codec_cpu_audit", MODULE_PATH)
assert SPEC and SPEC.loader
AUDIT = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = AUDIT
SPEC.loader.exec_module(AUDIT)


def _riscv_pair(directory: Path, version: str) -> None:
    directory.mkdir(parents=True)
    for name in ("g++", "objdump"):
        tool = directory / f"riscv32-esp-elf-{name}"
        tool.write_text(f"#!/bin/sh\nprintf '%s\\n' '{version}'\n", encoding="utf-8")
        tool.chmod(0o755)


@pytest.mark.skipif(os.name == "nt", reason="POSIX executable fixtures")
def test_codegen_selects_baseline_pair(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    cache = tmp_path / "cache"
    old = tmp_path / "old"
    good = cache / "toolchains" / "opaque-hash" / "tools"
    alternate = tmp_path / "alternate"
    _riscv_pair(old, "13.2.0")
    _riscv_pair(good, "14.2.0")
    _riscv_pair(alternate, "14.1.0")
    for paths in ((old, good), (good, old), (old,), (alternate,)):
        monkeypatch.setenv(
            "FBUILD_CACHE_DIR", str(tmp_path / "empty" if good in paths else cache)
        )
        monkeypatch.setenv("PATH", os.pathsep.join(map(str, paths)))
        tools = _target_tools("riscv32-esp")
        assert tools.compiler == good / "riscv32-esp-elf-g++"
        assert tools.objdump == good / "riscv32-esp-elf-objdump"


@pytest.mark.skipif(os.name == "nt", reason="POSIX executable fixtures")
def test_codegen_rejects_split_pair(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setenv("HOME", str(tmp_path))
    monkeypatch.setenv("FBUILD_CACHE_DIR", str(tmp_path / "empty"))
    old, partial = tmp_path / "old", tmp_path / "partial"
    _riscv_pair(old, "13.2.0")
    _riscv_pair(partial, "14.2.0")
    (partial / "riscv32-esp-elf-objdump").unlink()
    monkeypatch.setenv("PATH", os.pathsep.join(map(str, (partial, old))))
    with pytest.raises(RuntimeError, match="riscv32-esp.*GCC 14.*objdump"):
        _target_tools("riscv32-esp")


def test_checked_in_cpu_trend_is_complete() -> None:
    trend = AUDIT.load_trend()
    AUDIT.validate_trend(trend)


def test_five_percent_regression_gate() -> None:
    baseline = {"minimp3-float": 2_000_000, "minimp3-fixed": 2_500_000}
    AUDIT.check_regression(baseline, dict(baseline))
    changed = dict(baseline)
    changed["minimp3-float"] = 2_100_001
    with pytest.raises(RuntimeError, match="regressed"):
        AUDIT.check_regression(baseline, changed)


def test_llvm_function_stage_classification() -> None:
    assert AUDIT.classify_stage("_ZL10L3_huffman") == "huffman"
    assert AUDIT.classify_stage("_Z7FDCT32Pii") == "synthesis"
    assert AUDIT.classify_stage("_ZL11L3_imdct_gr") == "imdct"
    assert AUDIT.classify_stage("unrelated") is None


def test_float_mac_counts_one_accumulate_for_two_products() -> None:
    llvm = """
define void @L3_antialias() {
entry:
  %left = fmul float %a, %b
  %right = fmul float %c, %d
  %sum = fadd float %left, %right
  ret void
}
"""
    result = AUDIT.instrument_llvm_ir(llvm, "minimp3-float")
    assert result.text.count("i32 5, i32 1, i32 0") == 2
    assert result.text.count("i32 5, i32 0, i32 1") == 1


def test_fused_minimp3_huffman_products_are_dequantized_operations() -> None:
    llvm = """
define void @L3_huffman() {
entry:
  %scaled = fmul float %sample, %scale
  ret void
}
"""
    result = AUDIT.instrument_llvm_ir(llvm, "minimp3-float")
    assert "i32 2, i32 1, i32 0" in result.text
    assert result.stage_sites["huffman"] == 1


def test_the_huffman_stage_carries_dequant_for_both_minimp3_builds() -> None:
    """The measured "huffman" stage is not integer-only work.

    minimp3 dequantises inline as it decodes, so `L3_huffman` covers both and
    the separate `dequant` row reads 0.0 ns. FastLED#4155 called the fixed
    build's huffman timing "a concrete lead ... despite huffman being integer
    work in both", which follows only if the stage really is integer-only. It
    is not, and a residual float/fixed gap there is the arithmetic doing what
    it was changed to do.

    Pinned structurally rather than by timing so it cannot rot into that
    reading again.
    """

    for backend in ("minimp3-float", "minimp3-fixed"):
        assert AUDIT._FUSED_STAGES[backend]["dequant"] == "huffman"

    # And the fusion is not cosmetic: the per-coefficient dequant genuinely
    # differs between the two builds, which is where the gap comes from.
    source = (ROOT / "src" / "third_party" / "minimp3" / "minimp3.h").read_text(
        encoding="utf-8"
    )
    definitions: list[str] = []
    for line in source.splitlines():
        if "define MP3D_HUFF_TAB" in line:
            definitions.append(line)
    assert len(definitions) == 2, definitions
    fixed, float_ = definitions
    assert "mp3d_dequant" in fixed
    assert "g_pow43[idx]" in float_


def test_integer_product_selection_ignores_address_and_size_math() -> None:
    """`mul` is ambiguous in a way `fmul` is not: at -O0 the fixed-point
    decoder's arithmetic and the compiler's address/size arithmetic share the
    opcode. Only the sign-extended 64-bit product that is *not* consumed by a
    getelementptr or a call is a sample multiply."""
    body = [
        "  %a64 = sext i32 %a to i64",
        "  %b64 = sext i32 %b to i64",
        "  %prod = mul nsw i64 %a64, %b64",  # Q-format: counted
        "  %coef = sext i32 %c to i64",
        "  %scaled = mul nsw i64 %coef, 37489",  # literal tap: counted
        "  %idx = sext i32 %i to i64",
        "  %off = mul nsw i64 %idx, 4",  # address math: rejected
        "  %p = getelementptr inbounds i32, ptr %base, i64 %off",
        "  %n = sext i32 %count to i64",
        "  %bytes = mul nsw i64 %n, 72",  # memcpy size: rejected
        "  %r = call ptr @memcpy(ptr %d, ptr %s, i64 %bytes)",
        "  %wide = mul nsw i64 %x, %y",  # neither sign-extended
    ]
    products = AUDIT._integer_product_lines(body)

    assert products.values == {"%prod", "%scaled"}
    assert products.lines == {2, 4}


def test_widened_operands_are_still_counted_as_one_multiply() -> None:
    """`(int64_t)(a - b) * c` and `((int64_t)a - (int64_t)b) * c` are the same
    Q-format multiply spelled two ways, and both must be counted.

    The first lowers to `sub i32 -> sext -> mul`; the second to
    `sext, sext -> sub i64 -> mul`, where the multiply's operand is the subtract
    rather than the extend. Keying on the extend alone made the counter blind to
    329,616 multiplies in mp3d_synth_pair the moment FastLED#4133 widened its
    operands to avoid signed overflow -- the arithmetic was unchanged, only the
    IR shape. The exact operation ledger caught it, and re-baselining instead of
    fixing the rule would have made the ledger permanently blind to the hottest
    kernel in the decoder."""
    narrow = [
        "  %d = sub nsw i32 %a, %b",
        "  %w = sext i32 %d to i64",
        "  %m = mul nsw i64 %w, 29",
    ]
    widened = [
        "  %wa = sext i32 %a to i64",
        "  %wb = sext i32 %b to i64",
        "  %d = sub nsw i64 %wa, %wb",
        "  %m = mul nsw i64 %d, 29",
    ]
    assert AUDIT._integer_product_lines(narrow).values == {"%m"}
    assert AUDIT._integer_product_lines(widened).values == {"%m"}

    # The widening must not turn address or size arithmetic into a sample
    # multiply either.
    addressing = [
        "  %wa = sext i32 %i to i64",
        "  %wb = sext i32 %j to i64",
        "  %d = add nsw i64 %wa, %wb",
        "  %off = mul nsw i64 %d, 4",
        "  %p = getelementptr inbounds i32, ptr %base, i64 %off",
    ]
    assert AUDIT._integer_product_lines(addressing).values == set()


def test_integer_memset_size_through_inline_wrapper_is_not_sample_arithmetic() -> None:
    """The always-inline memory wrapper spills its byte count at -O0."""
    body = [
        "  %count = sext i32 %remaining to i64",
        "  %bytes = mul i64 %count, 4",
        "  store i64 %bytes, ptr %n.addr.i, align 8",
        "  %size = load i64, ptr %n.addr.i, align 8",
        "  call ptr @memset(ptr %buffer, i32 0, i64 %size)",
    ]
    assert AUDIT._integer_product_lines(body).values == set()


def test_spilled_sample_product_survives_unrelated_memory_call() -> None:
    body = [
        "  %sample = sext i32 %input to i64",
        "  %product = mul nsw i64 %sample, 29",
        "  store i64 %product, ptr %slot, align 8",
        "  %saved = load i64, ptr %slot, align 8",
        "  store i64 64, ptr %slot, align 8",
        "  %size = load i64, ptr %slot, align 8",
        "  call ptr @memset(ptr %buffer, i32 0, i64 %size)",
        "  %sum = add nsw i64 %saved, 17",
    ]
    assert AUDIT._integer_product_lines(body).values == {"%product"}


@pytest.mark.parametrize("overwrite_first", [False, True])
def test_conditional_spill_overwrite_preserves_reaching_size(
    overwrite_first: bool,
) -> None:
    """Either branch may reach the join; source block order is irrelevant."""
    overwrite = ["overwrite:", "  store i64 64, ptr %slot", "  br label %join"]
    preserve = ["preserve:", "  br label %join"]
    branches = overwrite + preserve if overwrite_first else preserve + overwrite
    body = [
        "entry:",
        "  %count = sext i32 %remaining to i64",
        "  %bytes = mul i64 %count, 4",
        "  store i64 %bytes, ptr %slot",
        "  br i1 %condition, label %overwrite, label %preserve",
        *branches,
        "join:",
        "  %size = load i64, ptr %slot",
        "  call ptr @memset(ptr %buffer, i32 0, i64 %size)",
        "  ret void",
    ]
    assert AUDIT._integer_product_lines(body).values == set()


def test_spill_overwritten_on_every_branch_remains_sample_arithmetic() -> None:
    body = [
        "entry:",
        "  %sample = sext i32 %input to i64",
        "  %product = mul i64 %sample, 29",
        "  store i64 %product, ptr %slot",
        "  br i1 %condition, label %left, label %right",
        "left:",
        "  store i64 64, ptr %slot",
        "  br label %join",
        "right:",
        "  store i64 128, ptr %slot",
        "  br label %join",
        "join:",
        "  %size = load i64, ptr %slot",
        "  call ptr @memset(ptr %buffer, i32 0, i64 %size)",
        "  ret void",
    ]
    assert AUDIT._integer_product_lines(body).values == {"%product"}


def test_spilled_size_follows_branch_to_earlier_textual_block() -> None:
    body = [
        "entry:",
        "  br label %producer",
        "consumer:",
        "  %size = load i64, ptr %slot",
        "  call ptr @memset(ptr %buffer, i32 0, i64 %size)",
        "  ret void",
        "producer:",
        "  %count = sext i32 %remaining to i64",
        "  %bytes = mul i64 %count, 4",
        "  store i64 %bytes, ptr %slot",
        "  br label %consumer",
    ]
    assert AUDIT._integer_product_lines(body).values == set()


def test_spilled_size_reaches_use_before_definition_on_loop_reentry() -> None:
    body = [
        "entry:",
        "  br label %loop",
        "loop:",
        "  %size = load i64, ptr %slot",
        "  call ptr @memset(ptr %buffer, i32 0, i64 %size)",
        "  %count = sext i32 %remaining to i64",
        "  %bytes = mul i64 %count, 4",
        "  store i64 %bytes, ptr %slot",
        "  br i1 %again, label %loop, label %exit",
        "exit:",
        "  ret void",
    ]
    assert AUDIT._integer_product_lines(body).values == set()


def test_integer_mac_counts_one_accumulate_for_two_products() -> None:
    """Mirrors the float MAC test. Two products feeding one add is two
    multiplies and one multiply-accumulate, not three multiplies."""
    llvm = """
define void @L3_antialias() {
entry:
  %a64 = sext i32 %a to i64
  %b64 = sext i32 %b to i64
  %left = mul nsw i64 %a64, %b64
  %c64 = sext i32 %c to i64
  %right = mul nsw i64 %c64, %b64
  %sum = add nsw i64 %left, %right
  ret void
}
"""
    result = AUDIT.instrument_llvm_ir(llvm, "minimp3-fixed")
    assert result.text.count("i32 5, i32 1, i32 0") == 2
    assert result.text.count("i32 5, i32 0, i32 1") == 1


def test_float_instrumentation_does_not_fire_on_the_fixed_backend() -> None:
    """The two backends must not cross-instrument: a float build has no
    integer sample multiplies and a fixed build has no fmul."""
    float_ir = """
define void @L3_antialias() {
entry:
  %p = fmul float %a, %b
  ret void
}
"""
    # Counting the call form, not the `declare` line, which also names it.
    assert (
        AUDIT.instrument_llvm_ir(float_ir, "minimp3-float").text.count(
            "call void @fastled_mp3_cpu_operation"
        )
        == 1
    )
    with pytest.raises(RuntimeError, match="no arithmetic sites"):
        AUDIT.instrument_llvm_ir(float_ir, "minimp3-fixed")


def test_host_counters_combine_cycle_median_and_callgrind() -> None:
    cycles = {"minimp3-float": 200.0, "minimp3-fixed": 250.0}
    callgrind = {
        backend: {"instructions": 250, "branch_misses": 4} for backend in AUDIT.BACKENDS
    }
    counters = AUDIT.compose_host_counters(cycles, callgrind)
    assert counters["minimp3-float"] == {
        "cycles": 200.0,
        "instructions": 250,
        "branch_misses": 4,
        "ipc": 1.25,
    }


def test_host_affinity_is_fail_closed() -> None:
    assert AUDIT.make_affinity_prefix("/usr/bin/taskset", 3) == [
        "/usr/bin/taskset",
        "-c",
        "3",
    ]
    with pytest.raises(RuntimeError, match="requires taskset"):
        AUDIT.make_affinity_prefix(None, 3)


def test_linux_compiler_discovery_rejects_windows_cache() -> None:
    assert AUDIT.cached_compiler_candidates("posix") == []
    assert all(
        candidate.suffix == ".exe"
        for candidate in AUDIT.cached_compiler_candidates("nt")
    )


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="Linux-only provider")
@pytest.mark.parametrize("provider", ["clang-tool-chain", "soldr"])
def test_cpu_compiler_honors_native_provider(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, provider: str
) -> None:
    """Use the managed compiler on opt-in and retain PATH discovery otherwise."""
    monkeypatch.setattr(sys, "platform", "linux")
    monkeypatch.delenv("CODEC_CPU_COMPILER", raising=False)
    monkeypatch.setenv("FASTLED_NATIVE_CLANG", provider)
    monkeypatch.setattr(native_launchers, "nixos_clang_config", lambda: None)
    monkeypatch.setenv("PATH", str(tmp_path))
    system = tmp_path / "clang++"
    system.touch(mode=0o755)
    soldr = tmp_path / "soldr"
    soldr.write_text('#!/bin/sh\nprintf "%s\\n" "$0-tool"\n', encoding="utf-8")
    soldr.chmod(0o755)
    managed = tmp_path / "soldr-tool"
    managed.touch(mode=0o755)

    assert AUDIT.compiler_path() == (managed if provider == "soldr" else system)


def test_cpu_explicit_compiler_override_precedes_native_provider(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """A named experiment compiler remains authoritative even with soldr enabled."""
    compiler = tmp_path / "experiment-clang++"
    compiler.touch()
    monkeypatch.setenv("CODEC_CPU_COMPILER", str(compiler))
    monkeypatch.setenv("FASTLED_NATIVE_CLANG", "soldr")
    monkeypatch.setenv("PATH", str(tmp_path))

    assert AUDIT.compiler_path() == compiler


def test_instruction_parser_counts_inner_backedge() -> None:
    disassembly = """
00000000 <kernel>:
   0:  00 00       nop
   2:  00 00       nop
   4:  fc ff       bne 2 <kernel+0x2>
   6:  00 00       ret
"""
    metrics = AUDIT.parse_disassembly(disassembly, "kernel")
    assert metrics == {"instructions": 4, "inner_loop_instructions": 2}


def test_instruction_parser_excludes_arm_calls() -> None:
    disassembly = """
00000000 <kernel>:
   0:  b500       push {lr}
   2:  f7ff fffe  bl 0 <callee>
   6:  bd00       pop {pc}
"""
    metrics = AUDIT.parse_disassembly(disassembly, "kernel")
    assert metrics == {"instructions": 3, "inner_loop_instructions": 0}


def test_instruction_parser_counts_xtensa_zero_overhead_loop() -> None:
    disassembly = """
00000000 <kernel>:
   0:  108276     loop a2, 9 <kernel+0x9>
   3:  223a       add.n a2, a2, a3
   5:  334a       add.n a3, a3, a4
   7:  f01d       retw.n
   9:  f01d       retw.n
"""
    metrics = AUDIT.parse_disassembly(disassembly, "kernel")
    assert metrics == {"instructions": 5, "inner_loop_instructions": 3}


def test_operation_report_requires_every_stage() -> None:
    counts = {stage: {"multiplies": 1, "macs": 0} for stage in AUDIT.STAGES}
    AUDIT.validate_operation_counts(counts)
    del counts["synthesis"]
    with pytest.raises(RuntimeError, match="missing operation stage"):
        AUDIT.validate_operation_counts(counts)


def test_operation_ledger_is_exact_per_frame() -> None:
    operations = {
        "frames": 4,
        "stages": {
            stage: {
                "total_multiplies": 10,
                "total_macs": 4,
                "multiplies_per_frame": 2.5,
                "macs_per_frame": 1.0,
            }
            for stage in AUDIT.STAGES
        },
    }
    AUDIT.validate_operations("minimp3-float", operations)
    operations["stages"]["imdct"]["multiplies_per_frame"] = 2.4
    with pytest.raises(RuntimeError, match="inexact derived operation metric"):
        AUDIT.validate_operations("minimp3-float", operations)


def test_callgrind_attribution_keeps_codec_functions() -> None:
    annotation = """
100 (50.0%) /repo/src/third_party/minimp3/minimp3.h:mp3d_synth
100 (50.0%) src/third_party/minimp3/minimp3.h:mp3d_synth [/tmp/a.out]
80 (40.0%) /lib/libc.so:memcpy
"""
    assert AUDIT.parse_callgrind_attribution(annotation) == {
        "src/third_party/minimp3/minimp3.h:mp3d_synth": 100
    }


def test_callgrind_parser_rejects_mismatched_event_values(tmp_path: Path) -> None:
    output = tmp_path / "callgrind.out"
    output.write_text("events: Ir Bc Bcm\nsummary: 100 20\n", encoding="utf-8")
    with pytest.raises(ValueError, match="shorter"):
        AUDIT.parse_callgrind(output)


def test_callgrind_parser_prefers_complete_totals(tmp_path: Path) -> None:
    output = tmp_path / "callgrind.out"
    output.write_text(
        "events: Ir Bc Bcm\nsummary: 0 0 0\ntotals: 100 20 3\n",
        encoding="utf-8",
    )
    assert AUDIT.parse_callgrind(output).summary == {"Ir": 100, "Bc": 20, "Bcm": 3}


def test_trend_gate_rejects_more_than_five_percent() -> None:
    """Retired instruction count is a property of the code, so it is gated."""
    baseline = AUDIT.load_trend()
    current = json.loads(json.dumps(baseline))
    counters = current["backends"]["minimp3-float"]["host"]["counter_median"]
    host = current["backends"]["minimp3-float"]["host"]
    counters["instructions"] = int(counters["instructions"] * 1.051)
    # perf and Callgrind instruction counts are cross-checked against each
    # other, so both have to move or validation rejects the fixture first.
    host["callgrind"]["instructions"] = int(host["callgrind"]["instructions"] * 1.051)
    counters["ipc"] = round(counters["instructions"] / counters["cycles"], 6)
    with pytest.raises(
        RuntimeError, match="minimp3-float/counter/instructions regressed"
    ):
        AUDIT.check_trend(baseline, current)


def test_cycles_are_reported_but_do_not_fail_the_build(
    capsys: pytest.CaptureFixture[str],
) -> None:
    """Cycles, the IPC derived from them, and per-stage wall-clock timings are
    properties of the machine, not the code (FastLED#4130). Note that
    `counter_median` instructions and branch misses are *not* in this set:
    validate_trend requires them to equal the Callgrind figures, so they are
    simulated and stay gated. Cycles are the only genuinely hardware-measured
    quantity. The runner pool
    moves them by more than the 5% budget between machines reporting the same
    CPU model, which failed PRs that provably could not have caused it. They
    are recorded loudly and no longer gated."""
    baseline = AUDIT.load_trend()
    current = json.loads(json.dumps(baseline))
    counters = current["backends"]["minimp3-float"]["host"]["counter_median"]
    counters["cycles"] = int(counters["cycles"] * 1.30)
    counters["ipc"] = round(counters["instructions"] / counters["cycles"], 6)
    for stage in current["backends"]["minimp3-float"]["host"]["stage_ns_median"]:
        current["backends"]["minimp3-float"]["host"]["stage_ns_median"][stage] *= 1.30

    AUDIT.check_trend(baseline, current)  # a 30% swing must not raise

    printed = capsys.readouterr().out
    assert "UNGATED:minimp3-float/counter/cycles" in printed
    assert "drift=+30.00%" in printed
    assert "worth a look" in printed

    # IPC regresses downwards, so the marker has to follow the metric's own
    # direction. A 30% cycle increase is about -23% IPC, and flagging only
    # positive drift would stay silent on exactly the case worth seeing.
    ipc_line = next(
        line
        for line in printed.splitlines()
        if line.startswith("UNGATED:minimp3-float/counter/ipc")
    )
    assert "drift=-23" in ipc_line
    assert "worth a look" in ipc_line


def test_trend_validation_rejects_inconsistent_derived_counters() -> None:
    trend = AUDIT.load_trend()
    trend["backends"]["minimp3-float"]["host"]["counter_median"]["ipc"] = 0.5
    with pytest.raises(RuntimeError, match="inexact derived host IPC"):
        AUDIT.validate_trend(trend)


def test_unknown_host_still_gates_the_deterministic_metrics(
    capsys: pytest.CaptureFixture[str],
) -> None:
    """An unknown runner no longer fails closed (FastLED#4130).

    It used to, and that was right while cycles were gated: a cycle count from
    an unrecognised machine compares to nothing. After the demotion every gated
    figure is simulated -- the operation ledger, the cross-compiled codegen
    bounds, and the Callgrind numbers that counter_median is required to equal
    -- so the primary baseline applies to any host. The ubuntu-24.04 pool has
    presented at least five CPU models, and each new one used to block
    unrelated PRs until someone harvested a baseline.

    What must not happen is an unknown host silently gating nothing."""
    baseline = AUDIT.load_trend()
    current = json.loads(json.dumps(baseline))
    current["environment"]["cpu_model"] = "some runner nobody has measured"
    current["host_key"] = AUDIT.environment_key(current["environment"])

    AUDIT.check_trend(baseline, current)
    assert "UNKNOWN-HOST:" in capsys.readouterr().out

    # ...and the deterministic gate still fires on that same unknown host.
    host = current["backends"]["minimp3-float"]["host"]
    counters = host["counter_median"]
    counters["instructions"] = int(counters["instructions"] * 1.051)
    host["callgrind"]["instructions"] = int(host["callgrind"]["instructions"] * 1.051)
    counters["ipc"] = round(counters["instructions"] / counters["cycles"], 6)
    with pytest.raises(
        RuntimeError, match="minimp3-float/counter/instructions regressed"
    ):
        AUDIT.check_trend(baseline, current)


def test_trend_gate_selects_known_host_baseline() -> None:
    baseline = AUDIT.load_trend()
    current = json.loads(json.dumps(baseline))
    current["environment"]["cpu_model"] = "alternate hosted runner"
    current["host_key"] = AUDIT.environment_key(current["environment"])
    primary_counters = baseline["backends"]["minimp3-float"]["host"]["counter_median"]
    primary_counters["cycles"] /= 2
    primary_counters["ipc"] = round(
        primary_counters["instructions"] / primary_counters["cycles"], 6
    )
    baseline["host_baselines"] = {
        current["host_key"]: {
            "environment": current["environment"],
            "hosts": json.loads(
                json.dumps(
                    {
                        backend: current["backends"][backend]["host"]
                        for backend in AUDIT.BACKENDS
                    }
                )
            ),
        }
    }
    AUDIT.check_trend(baseline, current)
    counters = current["backends"]["minimp3-float"]["host"]["counter_median"]
    host = current["backends"]["minimp3-float"]["host"]
    counters["instructions"] = int(counters["instructions"] * 1.051)
    # perf and Callgrind instruction counts are cross-checked against each
    # other, so both have to move or validation rejects the fixture first.
    host["callgrind"]["instructions"] = int(host["callgrind"]["instructions"] * 1.051)
    counters["ipc"] = round(counters["instructions"] / counters["cycles"], 6)
    with pytest.raises(
        RuntimeError, match="minimp3-float/counter/instructions regressed"
    ):
        AUDIT.check_trend(baseline, current)


def test_trend_gate_checks_callgrind_function_share() -> None:
    baseline = AUDIT.load_trend()
    current = json.loads(json.dumps(baseline))
    functions = current["backends"]["minimp3-float"]["host"]["callgrind"]["functions"]
    function = next(iter(functions))
    functions[function] = functions[function] * 1051 // 1000
    with pytest.raises(RuntimeError, match=r"callgrind-function/.+ regressed"):
        AUDIT.check_trend(baseline, current)


def test_parse_args_accepts_explicit_argv() -> None:
    args = AUDIT.parse_args(["--operations"])
    assert args.operations


def _load(name: str) -> object:
    path = ROOT / "ci" / "codec_cpu" / f"{name}.py"
    spec = importlib.util.spec_from_file_location(f"codec_cpu_{name}", path)
    assert spec and spec.loader
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def test_every_cpu_audit_build_path_is_scalar() -> None:
    # `-DMINIMP3_NO_SIMD` is what makes these numbers mean anything about a
    # device: MP3D_HAVE_INT_SIMD needs SSE2 or NEON and no target FastLED
    # ships to has either, so a SIMD-on host run measures kernels no board
    # executes. Documented in agents/docs/mp3-decoder-performance.md under
    # "Disable SIMD when tracing on the host", and nothing enforced it.
    for optimization in ("-O0", "-O1", "-Os"):
        assert "-DMINIMP3_NO_SIMD" in AUDIT._common_compile_flags(optimization)
    for name in ("callgrind", "text_size"):
        module = _load(name)
        assert "-DMINIMP3_NO_SIMD" in module.FLAGS, name
    assert "-DMINIMP3_NO_SIMD" in _load("text_size").HOST_FLAGS


def test_the_codegen_flag_filter_keeps_the_scalar_define() -> None:
    # run_codegen_audit() drops three flags from the shared list before
    # cross-compiling. Widening that filter to a prefix or a substring would
    # silently take the SIMD define with it, and the codegen baselines would
    # then be recorded against kernels the device never runs.
    dropped = ("-fno-discard-value-names", "-fno-inline", "-ffp-contract=off")
    kept: list[str] = []
    for flag in AUDIT._common_compile_flags("-Os"):
        if flag not in dropped:
            kept.append(flag)
    assert "-DMINIMP3_NO_SIMD" in kept
