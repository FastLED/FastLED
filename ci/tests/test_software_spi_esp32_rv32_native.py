"""Native actual-byte conditional GPIO model, not ELF/SDK/device admission.

Register addresses come from four compiled export objects in an independently
retained capture. That provenance is fixture data, not a full ELF factory.
Synthetic instruction changes are semantic parser controls, not SDK builds.
"""

import hashlib
import json
from dataclasses import replace
from pathlib import Path

import pytest


FIXTURE = (
    Path(__file__).resolve().parents[1]
    / "fixtures/software_spi_audit/esp32_c6_rv32_native_selected_v1.json"
)
FIXTURE_SHA = "006e7f6d0b1a2d7e41193972dd7353134957b1f5d3b36d27821ad7d30c6d2589"
ELF_SHA = "053f5be10cb06a90de8eec2444d1e050e5a3b216161bd4338a25d1c24545ec8a"
MODE = "_ZN2fl7pinModeEiNS_7PinModeE"
U32 = 0xFFFFFFFF
DATA_MASK, CLOCK_MASK = 4, 8


def _module():
    from ci import software_spi_esp32_rv32_route_proof as route

    return route


def _capture():
    return json.loads(FIXTURE.read_text())


def _symbol(name):
    matches = [
        item
        for item in _capture()["selected_symbols"]
        if item["raw_name"] == name or name in item["demangled_names"]
    ]
    assert len(matches) == 1
    return matches[0]


def _base_program():
    route = _module()
    symbols = _capture()["selected_symbols"]
    code = tuple(
        route.CodeBlock(
            item["raw_name"], item["address"], bytes.fromhex(item["bytes_hex"])
        )
        for item in symbols
        if item["type"] == 2
    )
    data = tuple(
        route.DataBlock(
            item["raw_name"],
            item["address"],
            item["size"],
            None if item["bytes_hex"] is None else bytes.fromhex(item["bytes_hex"]),
            writable=not item["raw_name"].startswith(("merge_sdk_", "merge_public_")),
        )
        for item in symbols
        if item["type"] == 1
    )
    # READ/WRITE portable API symbols are legitimately absent in this native
    # image. PinMode remains an explicit normal-callee summary boundary.
    boundaries = (
        route.ApiBoundary(route.ApiKind.MODE, _symbol(MODE)["address"], MODE),
    )
    return route.Program(
        code=code,
        data=data,
        boundaries=boundaries,
        zero_initialized_bss=True,
        memory_policy=route.MemoryPolicy.DECLARED_OBJECTS,
    )


def _program(initial_out=0, pad_input=0):
    route = _module()
    program = _base_program()
    gpio = route.native_gpio_map(program)
    return replace(
        program, native_gpio=gpio, initial_out=initial_out, pad_input=pad_input
    )


def _run(name, value=None, initial_out=0, pad_input=0, program=None):
    route = _module()
    return route.execute_slice(
        _program(initial_out, pad_input) if program is None else program,
        _symbol(name)["address"],
        argument=value,
    )


def _clean(result):
    assert (
        result.authentication_errors
        == result.decode_errors
        == result.execution_errors
        == []
    )
    assert len(result.paths) == 1
    assert all(
        path.normal_return and path.stack_restored and path.callee_saved_restored
        for path in result.paths
    )
    assert (
        not result.factory_admission
        and not result.runtime_proven
        and not result.native_mmio_qualified
    )
    assert not result.delay_qualified
    assert "declared-native-register-effects" in result.assumptions
    return result.paths[0]


def _writes(path):
    return [event for event in path.mmio_events if event.kind == "write"]


def _register_writes(path):
    return [(event.register, event.value, event.width) for event in _writes(path)]


def _bit_writes(value):
    return [
        ("SET" if value & 1 else "CLEAR", DATA_MASK, 4),
        ("SET", CLOCK_MASK, 4),
        ("CLEAR", CLOCK_MASK, 4),
    ]


def _byte_writes(value):
    return [
        event for bit in range(7, -1, -1) for event in _bit_writes((value >> bit) & 1)
    ]


def _patch(program, name, offset, replacement):
    address = _symbol(name)["address"]
    blocks = []
    for block in program.code:
        if block.address == address:
            assert offset + len(replacement) <= len(block.code)
            block = replace(
                block,
                code=block.code[:offset]
                + replacement
                + block.code[offset + len(replacement) :],
            )
        blocks.append(block)
    return replace(program, code=tuple(blocks))


def test_rv32_native_fixture_is_verbatim_actual_byte_data_only():
    assert hashlib.sha256(FIXTURE.read_bytes()).hexdigest() == FIXTURE_SHA
    capture = _capture()
    assert capture["source_elf_sha256"] == ELF_SHA
    assert not capture["factory_admission"] and not capture["runtime_proven"]
    assert not any(
        item["raw_name"]
        in ("_ZN2fl11digitalReadEi", "_ZN2fl12digitalWriteEiNS_8PinValueE")
        for item in capture["selected_symbols"]
    )
    for name in (
        "merge_sdk_out",
        "merge_sdk_input",
        "merge_sdk_set",
        "merge_sdk_clear",
    ):
        item = _symbol(name)
        assert item["type"] == 1 and item["size"] == 4
        assert len(bytes.fromhex(item["bytes_hex"])) == 4


def test_rv32_native_map_uses_owned_four_byte_export_words_without_sdk_authentication_claim():
    route = _module()
    program = _base_program()
    gpio = route.native_gpio_map(program)
    for field, symbol in (
        ("out", "merge_sdk_out"),
        ("input", "merge_sdk_input"),
        ("set", "merge_sdk_set"),
        ("clear", "merge_sdk_clear"),
    ):
        assert getattr(gpio, field) == int.from_bytes(
            bytes.fromhex(_symbol(symbol)["bytes_hex"]), "little"
        )
    assert len({gpio.out, gpio.input, gpio.set, gpio.clear}) == 4
    assert all(
        address % 4 == 0 for address in (gpio.out, gpio.input, gpio.set, gpio.clear)
    )
    assert gpio.factory_admission is False


@pytest.mark.parametrize(
    "corruption,error",
    [
        ("missing", "export|symbol"),
        ("duplicate", "export|symbol"),
        ("size", "export|word|bytes"),
        ("bytes", "export|word|bytes"),
        ("writable", "export|readonly"),
        ("same-register", "distinct|alias"),
        ("misaligned", "align"),
        ("zero", "address|range"),
        ("code", "alias|overlap"),
        ("data", "alias|overlap"),
        ("stack", "alias|overlap|stack"),
    ],
)
def test_rv32_native_map_rejects_malformed_or_aliasing_export_objects(
    corruption, error
):
    route = _module()
    program = _base_program()
    exported = next(block for block in program.data if block.symbol == "merge_sdk_out")
    changed = exported
    if corruption == "missing":
        data = tuple(block for block in program.data if block is not exported)
    elif corruption == "duplicate":
        data = (*program.data, exported)
    else:
        if corruption == "size":
            changed = replace(exported, size=2, data=exported.data[:2])
        elif corruption == "bytes":
            changed = replace(exported, data=None)
        elif corruption == "writable":
            changed = replace(exported, writable=True)
        else:
            addresses = {
                "same-register": int.from_bytes(
                    next(
                        block.data
                        for block in program.data
                        if block.symbol == "merge_sdk_set"
                    ),
                    "little",
                ),
                "misaligned": 0x60000001,
                "zero": 0,
                "code": _symbol("setup()")["address"],
                "data": _symbol("merge_public_low")["address"],
                "stack": route._STACK_TOP - 4,
            }
            changed = replace(
                exported, data=addresses[corruption].to_bytes(4, "little")
            )
        data = tuple(changed if block is exported else block for block in program.data)
    with pytest.raises(ValueError, match=error):
        route.native_gpio_map(replace(program, data=data))


@pytest.mark.parametrize("leaf", ["merge_route_bit", "merge_route_cpp_bit"])
@pytest.mark.parametrize("value", [0, 1])
@pytest.mark.parametrize("initial", [0, U32 & ~CLOCK_MASK, 0x96A56961 & ~CLOCK_MASK])
def test_rv32_native_actual_bit_paths_use_w1_commands_and_io_fences(
    leaf, value, initial
):
    route = _module()
    result = _run(leaf, value, initial, pad_input=U32)
    path = _clean(result)
    assert not path.events and not path.pad_samples
    assert _register_writes(path) == _bit_writes(value)
    assert path.initial_out == initial
    assert (
        path.final_out
        == ((initial | DATA_MASK) if value else (initial & ~DATA_MASK)) & ~CLOCK_MASK
    )
    fences = [event for event in path.mmio_events if event.kind == "fence"]
    assert len(fences) == 2 and all(
        event.pred & 4 and event.succ & 4 for event in fences
    )
    assert [event.kind for event in path.mmio_events] == [
        "fence",
        "write",
        "fence",
        "write",
        "write",
    ]
    assessment = route.assess_native_bit(result, value)
    assert assessment.errors == [] and assessment.unrelated_bits_proven
    assert assessment.proof_method == "per-event-symbolic-mask"
    assert assessment.preserved_mask == U32 ^ (DATA_MASK | CLOCK_MASK)


def test_rv32_native_unrelated_bits_preservation_is_per_event_not_a_single_initial_word():
    route = _module()
    for bit in range(32):
        if bit in (2, 3):
            continue
        for initial in (1 << bit, (U32 ^ (1 << bit)) & ~CLOCK_MASK):
            for value in (0, 1):
                result = _run("merge_route_bit", value, initial)
                path = _clean(result)
                for event in _writes(path):
                    assert event.after_out & ~(
                        DATA_MASK | CLOCK_MASK
                    ) == event.before_out & ~(DATA_MASK | CLOCK_MASK)
                    assert event.affected_mask == event.value
                assert route.assess_native_bit(result, value).unrelated_bits_proven


@pytest.mark.parametrize(
    "initial_data,initial_clock,pad_data",
    [(data, clock, pad) for data in (0, 1) for clock in (0, 1) for pad in (0, 1)],
)
def test_rv32_native_bit_clock_low_is_an_explicit_assessor_premise(
    initial_data, initial_clock, pad_data
):
    route = _module()
    initial = initial_data * DATA_MASK | initial_clock * CLOCK_MASK | 0x80000001
    result = _run("merge_route_bit", 1, initial, pad_data * DATA_MASK)
    _clean(result)
    assessment = route.assess_native_bit(result, 1)
    assert ("initial-clock-not-low" in assessment.errors) is bool(initial_clock)


@pytest.mark.parametrize("value", [0x96, 0x69, 0x01, 0x80])
def test_rv32_native_actual_byte_asymmetric_order(value):
    route = _module()
    result = _run("merge_route_byte", value, 0x80000001)
    path = _clean(result)
    assert _register_writes(path) == _byte_writes(value)
    assert route.assess_native_byte(result, value).errors == []


def test_rv32_native_actual_byte_all_256_inputs():
    route = _module()
    for value in range(256):
        result = _run("merge_route_byte", value, U32 & ~CLOCK_MASK)
        path = _clean(result)
        assert _register_writes(path) == _byte_writes(value), value
        assessment = route.assess_native_byte(result, value)
        assert assessment.errors == [] and assessment.unrelated_bits_proven


def test_rv32_native_actual_init_and_setup_follow_real_cfg():
    initial = U32
    init = _clean(_run("merge_route_init", initial_out=initial))
    assert [(event.name, tuple(event.arguments)) for event in init.events] == [
        ("pinMode", (2, 1)),
        ("pinMode", (3, 1)),
    ]
    assert _register_writes(init) == [("CLEAR", CLOCK_MASK, 4)]
    assert init.final_out == initial & ~CLOCK_MASK
    setup = _clean(_run("setup()", initial_out=initial, pad_input=0))
    expected = [("CLEAR", CLOCK_MASK, 4)] + _bit_writes(0) + _bit_writes(1)
    expected += (
        _byte_writes(0xA5) + _byte_writes(0x5A) + _bit_writes(0) + _bit_writes(1)
    )
    # Last direct toggle reads the OUT latch, whose data bit is HIGH here.
    assert _register_writes(setup) == expected + [("CLEAR", DATA_MASK, 4)]
    assert [event.register for event in setup.mmio_events if event.kind == "read"] == [
        "OUT"
    ]
    assert (
        "merge_delay33" not in setup.entered_symbols
        and "merge_delay_wide" not in setup.entered_symbols
    )


@pytest.mark.parametrize(
    "initial_data,pad_data", [(out, pad) for out in (0, 1) for pad in (0, 1)]
)
def test_rv32_native_toggle_reads_out_latch_not_independent_pad(initial_data, pad_data):
    initial = 0xA5A50008 | initial_data * DATA_MASK
    path = _clean(
        _run("merge_route_toggle", initial_out=initial, pad_input=pad_data * DATA_MASK)
    )
    assert path.final_out == initial ^ DATA_MASK and not path.pad_samples
    assert [event.register for event in path.mmio_events if event.kind == "read"] == [
        "OUT"
    ]
    assert _register_writes(path) == [
        ("CLEAR" if initial_data else "SET", DATA_MASK, 4)
    ]


@pytest.mark.parametrize(
    "value,error", [(0, "data-mask-mismatch"), (8, "data-mask-mismatch")]
)
def test_rv32_native_wrong_and_zero_masks_execute_cleanly_but_fail_semantics(
    value, error
):
    route = _module()
    encoded = 0x4781 | value << 2  # Actual C.LI a5,mask family.
    program = _patch(_program(), "merge_route_bit", 0x1C, encoded.to_bytes(2, "little"))
    result = _run("merge_route_bit", 0, program=program)
    path = _clean(result)
    assert _writes(path)[0].value == value
    if value == 0:
        assert _writes(path)[0].before_out == _writes(path)[0].after_out
    assert error in route.assess_native_bit(result, 0).errors


@pytest.mark.parametrize("initial", [0, U32 & ~CLOCK_MASK])
def test_rv32_native_full_out_assignment_is_concrete_nonatomic_counterexample(initial):
    route = _module()
    # Two legal instructions force the data-store pointer to exported OUT.
    # With initial0/value1, the observed final data/clock levels are correct;
    # rejection must use the full assignment's symbolic all-bits footprint.
    program = _patch(_program(initial), "merge_route_bit", 0x16, bytes.fromhex("9106"))
    program = _patch(program, "merge_route_bit", 0x18, bytes.fromhex("0189"))
    # a3 is reused by the final clock store. It now holds OUT, so retain
    # the intended CLEAR command with c.sw a2,8(a3): 0xc690 (little endian).
    # C.SW: quadrant00/funct3=110, base'=5 (a3), source'=4 (a2),
    # offset[5:3]=001, offset[2]=0, offset[6]=0 => byte offset8.
    program = _patch(program, "merge_route_bit", 0x48, bytes.fromhex("90c6"))
    result = _run("merge_route_bit", 1, program=program)
    path = _clean(result)
    first = _writes(path)[0]
    assert first.register == "OUT" and first.value == DATA_MASK
    assert first.affected_mask == U32
    assert _register_writes(path) == [
        ("OUT", DATA_MASK, 4),
        ("SET", CLOCK_MASK, 4),
        ("CLEAR", CLOCK_MASK, 4),
    ]
    assessment = route.assess_native_bit(result, 1)
    assert "non-atomic-output-store" in assessment.errors
    assert not assessment.unrelated_bits_proven
    if initial == 0:
        assert path.final_out == DATA_MASK


@pytest.mark.parametrize("offset", [0x08, 0x20])
@pytest.mark.parametrize("word", [0x0330000F, 0x0BF0000F, 0x0FB0000F])
def test_rv32_native_weak_fence_decodes_but_lacks_io_output_ordering(offset, word):
    route = _module()
    program = _patch(_program(), "merge_route_bit", offset, word.to_bytes(4, "little"))
    result = _run("merge_route_bit", 1, program=program)
    path = _clean(result)
    assert _register_writes(path) == _bit_writes(1)
    assert "missing-io-output-fence" in route.assess_native_bit(result, 1).errors


def test_rv32_native_skipped_clock_low_is_semantic_counterexample():
    route = _module()
    program = _patch(_program(), "merge_route_bit", 0x48, bytes.fromhex("0100"))
    result = _run("merge_route_bit", 1, program=program)
    _clean(result)
    assert "clock-phase-missing" in route.assess_native_bit(result, 1).errors


def _clw(rd, base, offset):
    assert 8 <= rd <= 15 and 8 <= base <= 15 and offset % 4 == 0 and 0 <= offset <= 124
    word = (
        0x4000
        | (base - 8) << 7
        | (rd - 8) << 2
        | ((offset >> 6) & 1) << 5
        | ((offset >> 3) & 7) << 10
        | ((offset >> 2) & 1) << 6
    )
    return word.to_bytes(2, "little")


def test_rv32_native_pad_read_substitution_cannot_satisfy_latch_toggle():
    route = _module()
    program = _program(DATA_MASK, pad_input=0)
    gpio = program.native_gpio
    base = gpio.out & ~0xFFF
    program = _patch(
        program, "merge_route_toggle", 0x0C, _clw(15, 15, gpio.input - base)
    )
    result = _run("merge_route_toggle", program=program)
    path = _clean(result)
    assert [event.register for event in path.mmio_events if event.kind == "read"] == [
        "IN"
    ]
    assert "toggle-latch-source" in route.assess_native_toggle(result).errors


def _li32(register, value):
    high = (value + 0x800) >> 12
    low = value - (high << 12)
    return ((high & 0xFFFFF) << 12 | register << 7 | 0x37).to_bytes(4, "little") + (
        ((low & 0xFFF) << 20 | register << 15 | register << 7 | 0x13).to_bytes(
            4, "little"
        )
    )


@pytest.mark.parametrize("access", ["byte", "misaligned-word", "input-write"])
def test_rv32_native_register_width_alignment_and_input_permissions_fail_closed(access):
    route = _module()
    program = _program()
    gpio = program.native_gpio
    address = (
        gpio.set
        if access == "byte"
        else gpio.set + 2
        if access == "misaligned-word"
        else gpio.input
    )
    entry = 0x42010000
    code = _li32(5, address) + bytes.fromhex("13031000")
    # SB t1,0(t0) versus SW t1,0(t0), then a normal root return.
    code += bytes.fromhex(
        "23806200" if access == "byte" else "23a06200"
    ) + bytes.fromhex("8280")
    program = replace(
        program, code=(*program.code, route.CodeBlock("unit_native_width", entry, code))
    )
    result = route.execute_slice(program, entry)
    assert result.authentication_errors == [] and result.decode_errors == []
    assert result.execution_errors and not result.paths


def test_rv32_native_supplied_map_cannot_disagree_with_its_owned_exports():
    route = _module()
    program = _program()
    forged = replace(program.native_gpio, out=program.native_gpio.out + 0x1000)
    result = _run("merge_route_bit", 1, program=replace(program, native_gpio=forged))
    assert result.authentication_errors and not result.paths
