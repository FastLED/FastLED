"""Phase1 conditional RV32 route execution, not SDK factory/device admission.

The committed text fixture contains root-extracted actual ELF slices. Synthetic
instruction mutations below are parser controls, never compiled SDK controls.
Strict full-ELF/SDK factory and actual native atomic/delay counterbuilds remain
separate pending phases; this file does not grant those properties.
"""

import hashlib
import json
import struct
from dataclasses import replace
from pathlib import Path

import pytest


FIXTURE = (
    Path(__file__).resolve().parents[1]
    / "fixtures/software_spi_audit/esp32_c6_rv32_route_selected_v1.json"
)
FIXTURE_SHA = "e356fd5737673d288f1338f0952f960669fb26e0b744ce81d636db390fa4dc1d"
ELF_SHA = "a60c9d0aeb60ac94707e617bcb71750f215a10f2f46730b4afbaa5ce49754100"
WRITE = "_ZN2fl12digitalWriteEiNS_8PinValueE"
READ = "_ZN2fl11digitalReadEi"
MODE = "_ZN2fl7pinModeEiNS_7PinModeE"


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


def _program():
    """Explicit conditional slice model; this constructor authenticates no ELF."""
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
            writable=not item["raw_name"].startswith(("merge_public_", "merge_sdk_")),
        )
        for item in symbols
        if item["type"] == 1
    )
    boundaries = (
        route.ApiBoundary(route.ApiKind.WRITE, _symbol(WRITE)["address"], WRITE),
        route.ApiBoundary(route.ApiKind.READ, _symbol(READ)["address"], READ),
        route.ApiBoundary(route.ApiKind.MODE, _symbol(MODE)["address"], MODE),
    )
    return route.Program(
        code=code,
        data=data,
        boundaries=boundaries,
        zero_initialized_bss=True,
        memory_policy=route.MemoryPolicy.DECLARED_OBJECTS,
    )


def _run(name, argument=None, program=None, step_limit=100000):
    route = _module()
    return route.execute_slice(
        _program() if program is None else program,
        _symbol(name)["address"],
        argument=argument,
        step_limit=step_limit,
    )


def _events(path):
    return [(event.name, tuple(event.arguments)) for event in path.events]


def _bit_events(value):
    # Independent protocol expectation, not a copy of the Generic implementation.
    return [
        ("digitalWrite", (2, value & 1)),
        ("digitalWrite", (3, 1)),
        ("digitalWrite", (3, 0)),
    ]


def _byte_events(value):
    return [
        event for bit in range(7, -1, -1) for event in _bit_events((value >> bit) & 1)
    ]


def _clean(result):
    assert result.authentication_errors == []
    assert result.decode_errors == [] and result.execution_errors == []
    assert result.paths and all(
        path.normal_return and path.stack_restored and path.callee_saved_restored
        for path in result.paths
    )
    assert result.factory_admission is False and result.runtime_proven is False
    assert result.scope == "conditional-rv32-slice-execution"
    assert "normal-callee-ABI-and-nonalias" in result.assumptions
    assert "selected-BSS-zero-initialization" in result.assumptions
    assert "declared-object-memory-permissions" in result.assumptions


def _patch(program, symbol, offset, replacement):
    address = _symbol(symbol)["address"]
    blocks = []
    for block in program.code:
        if block.address == address:
            assert offset + len(replacement) <= len(block.code)
            blocks.append(
                replace(
                    block,
                    code=block.code[:offset]
                    + replacement
                    + block.code[offset + len(replacement) :],
                )
            )
        else:
            blocks.append(block)
    return replace(program, code=tuple(blocks))


def test_rv32_route_fixture_is_exact_raw_data_not_an_admission_receipt():
    assert hashlib.sha256(FIXTURE.read_bytes()).hexdigest() == FIXTURE_SHA
    capture = _capture()
    assert capture["source_elf_sha256"] == ELF_SHA
    assert not capture["factory_admission"] and not capture["runtime_proven"]
    for symbol in capture["selected_symbols"]:
        raw = bytes.fromhex(symbol["raw_symbol_entry_hex"])
        assert len(raw) == 16
        _, value, size, info, _, index = struct.unpack("<IIIBBH", raw)
        assert value == symbol["address"] and size == symbol["size"]
        assert info & 15 == symbol["type"] and index == symbol["section_index"]
        if symbol["bytes_hex"] is not None:
            code = bytes.fromhex(symbol["bytes_hex"])
            assert len(code) == size
            assert hashlib.sha256(code).hexdigest() == symbol["bytes_sha256"]


@pytest.mark.parametrize("leaf", ["merge_route_bit", "merge_route_cpp_bit"])
@pytest.mark.parametrize("value", [0, 1, 2, 3, 0x80, 0xFF])
def test_rv32_route_actual_bit_cfg_observes_portable_data_high_low(leaf, value):
    result = _run(leaf, value)
    _clean(result)
    assert len(result.paths) == 1
    assert _events(result.paths[0]) == _bit_events(value)
    assert not result.paths[0].mmio_events


def test_rv32_route_actual_init_modes_and_initial_clock_low():
    result = _run("merge_route_init")
    _clean(result)
    assert [_events(path) for path in result.paths] == [
        [("pinMode", (2, 1)), ("pinMode", (3, 1)), ("digitalWrite", (3, 0))]
    ]


@pytest.mark.parametrize("value", [0x96, 0x69, 0x01, 0x80])
def test_rv32_route_byte_order_requires_asymmetric_and_onehot_inputs(value):
    assert value != int(f"{value:08b}"[::-1], 2)
    result = _run("merge_route_byte", value)
    _clean(result)
    assert len(result.paths) == 1 and _events(result.paths[0]) == _byte_events(value)


def test_rv32_route_actual_noipa_byte_leaf_all_256_arguments():
    for value in range(256):
        result = _run("merge_route_byte", value)
        _clean(result)
        assert len(result.paths) == 1 and _events(result.paths[0]) == _byte_events(
            value
        ), value


def test_rv32_route_actual_setup_reachability_is_separate_from_call_entry_inputs():
    result = _run("setup()")
    _clean(result)
    # These two discovery bytes are palindromes: they establish actual setup
    # flow but cannot alone establish MSB-first order (separate tests above).
    prefix = [("pinMode", (2, 1)), ("pinMode", (3, 1)), ("digitalWrite", (3, 0))]
    prefix += (
        _bit_events(0)
        + _bit_events(1)
        + _byte_events(0xA5)
        + _byte_events(0x5A)
        + _bit_events(0)
        + _bit_events(1)
    )
    assert len(result.paths) == 2
    for path in result.paths:
        assert _events(path)[:-2] == prefix
        assert _events(path)[-2] == ("digitalRead", (2,))
        assert _events(path)[-1] in (("digitalWrite", (2, 0)), ("digitalWrite", (2, 1)))
        assert (
            "merge_delay33" not in path.entered_symbols
            and "merge_delay_wide" not in path.entered_symbols
        )
        assert (
            "merge_route_init" in path.entered_symbols
            and "merge_route_byte" in path.entered_symbols
        )


def test_rv32_route_toggle_pad_forks_are_independent_of_output_latch():
    result = _run("merge_route_toggle")
    _clean(result)
    assert sorted(_events(path) for path in result.paths) == sorted(
        [
            [("digitalRead", (2,)), ("digitalWrite", (2, 1))],
            [("digitalRead", (2,)), ("digitalWrite", (2, 0))],
        ]
    )
    assert {tuple(path.pad_samples) for path in result.paths} == {(0,), (1,)}


@pytest.mark.parametrize(
    "offset,replacement",
    [(0, b"\x00\x00"), (0, b"\x73\x00\x10\x00"), (0x8E, b"\xff\xff\xff\xff")],
)
def test_rv32_route_unknown_opcode_family_or_width_rejects(offset, replacement):
    result = _run(
        "merge_route_bit", 1, _patch(_program(), "merge_route_bit", offset, replacement)
    )
    assert result.decode_errors or result.execution_errors


def test_rv32_route_unknown_bss_read_is_not_silently_zero():
    result = _run("merge_route_bit", 1, replace(_program(), zero_initialized_bss=False))
    assert result.execution_errors and not result.paths


def test_rv32_route_data_and_bss_aliases_reject_before_execution():
    program = _program()
    duplicate = replace(program.data[0], symbol="forged-alias")
    result = _run(
        "merge_route_bit", 1, replace(program, data=(*program.data, duplicate))
    )
    assert result.authentication_errors


def test_rv32_route_unknown_pointer_read_does_not_become_a_portable_route():
    program = _program()
    target = next(
        block
        for block in program.data
        if "ILh2" in block.symbol and "5sPortE" in block.symbol
    )
    poison = replace(target, data=(0x12345678).to_bytes(4, "little"))
    program = replace(
        program,
        data=tuple(poison if block is target else block for block in program.data),
    )
    result = _run("merge_route_bit", 1, program)
    assert result.execution_errors and not result.paths


def test_rv32_route_bounded_executor_does_not_claim_wide_delay_acceleration():
    result = _run("merge_delay_wide", step_limit=1000)
    assert (result.decode_errors or result.execution_errors) and not result.paths
    assert not result.delay_qualified


def _jal(pc, target, rd=1):
    # RV32 J-type immediate fields; encoder is only for synthetic corruption.
    delta = target - pc
    assert delta % 2 == 0 and -(1 << 20) <= delta < (1 << 20)
    immediate = delta & ((1 << 21) - 1)
    word = (
        ((immediate >> 20) & 1) << 31
        | ((immediate >> 1) & 0x3FF) << 21
        | ((immediate >> 11) & 1) << 20
        | ((immediate >> 12) & 0xFF) << 12
        | rd << 7
        | 0x6F
    )
    return word.to_bytes(4, "little")


def _cj(pc, target):
    delta = target - pc
    assert delta % 2 == 0 and -2048 <= delta < 2048
    immediate = delta & 0xFFF
    word = (
        0xA001
        | ((immediate >> 11) & 1) << 12
        | ((immediate >> 4) & 1) << 11
        | ((immediate >> 8) & 3) << 9
        | ((immediate >> 10) & 1) << 8
        | ((immediate >> 6) & 1) << 7
        | ((immediate >> 7) & 1) << 6
        | ((immediate >> 1) & 7) << 3
        | ((immediate >> 5) & 1) << 2
    )
    return word.to_bytes(2, "little")


@pytest.mark.parametrize("replacement", [b"\x41\x01", b"\x01\x11"])
def test_rv32_route_stack_frame_changes_cannot_be_normal_returns(replacement):
    result = _run(
        "merge_route_bit", 1, _patch(_program(), "merge_route_bit", 0, replacement)
    )
    assert result.execution_errors or result.decode_errors


@pytest.mark.parametrize(
    "offset,replacement",
    [(0x8A, b"\x82\x40"), (0x8E, b"\x81\x44"), (0x92, b"\x02\x85")],
)
def test_rv32_route_return_token_and_callee_saved_corruption_rejects(
    offset, replacement
):
    # Three different semantic hazards: load ra from uninitialized SP0,
    # overwrite saved s1 with0, and indirect-return through caller-saved a0.
    result = _run(
        "merge_route_bit", 1, _patch(_program(), "merge_route_bit", offset, replacement)
    )
    assert result.execution_errors or result.decode_errors


def test_rv32_route_call_interior_is_not_authorized_by_a_real_symbol_name():
    pc = _symbol("merge_route_bit")["address"] + 0x98
    program = _patch(
        _program(), "merge_route_bit", 0x98, _jal(pc, _symbol(WRITE)["address"] + 2)
    )
    result = _run("merge_route_bit", 1, program)
    assert result.authentication_errors or result.execution_errors


def test_rv32_route_forged_api_entry_rejects_even_when_name_matches():
    program = _program()
    forged = replace(program.boundaries[0], address=program.boundaries[0].address + 2)
    result = _run(
        "merge_route_bit",
        1,
        replace(program, boundaries=(forged, *program.boundaries[1:])),
    )
    assert result.authentication_errors


def test_rv32_route_unbound_void_caller_saved_value_cannot_select_a_branch():
    route = _module()
    entry = 0x42010000  # Within JAL range of actual API; no captured object overlap.
    # Verbatim observed prologue/argument/epilogue forms, plus a synthetic BEQ
    # on a0 AFTER void digitalWrite. The API must clobber caller-saved a0.
    code = bytes.fromhex("411106c609458545") + _jal(
        entry + 8, _symbol(WRITE)["address"]
    )
    code += bytes.fromhex("63040500b24041018280")
    program = _program()
    program = replace(
        program,
        code=(*program.code, route.CodeBlock("unit_caller_clobber", entry, code)),
    )
    result = route.execute_slice(program, entry)
    assert "unknown-branch" in result.execution_errors


@pytest.mark.parametrize(
    "offset,replacement,error",
    [
        (0x96, b"\x0d\x45", "data-pin-mismatch"),
        (0x94, b"\x81\x45", "data-value-mismatch"),
    ],
)
def test_rv32_route_behavioral_pin_value_mutants_decode_but_fail_property(
    offset, replacement, error
):
    route = _module()
    result = _run(
        "merge_route_bit", 1, _patch(_program(), "merge_route_bit", offset, replacement)
    )
    _clean(result)
    assert error in route.assess_portable_bit(result, 1).errors


def test_rv32_route_behavioral_redirect_to_read_is_semantic_counterexample():
    route = _module()
    pc = _symbol("merge_route_bit")["address"] + 0x98
    program = _patch(
        _program(), "merge_route_bit", 0x98, _jal(pc, _symbol(READ)["address"])
    )
    result = _run("merge_route_bit", 1, program)
    _clean(result)
    assert "portable-route-missing" in route.assess_portable_bit(result, 1).errors


def test_rv32_route_missing_byte_body_is_not_a_decode_failure():
    route = _module()
    pc = _symbol("merge_route_byte")["address"] + 0x0E
    program = _patch(
        _program(),
        "merge_route_byte",
        0x0E,
        _cj(pc, _symbol("merge_route_bit")["address"]),
    )
    result = _run("merge_route_byte", 0x96, program)
    _clean(result)
    assert "byte-event-count" in route.assess_portable_byte(result, 0x96).errors


def test_rv32_route_first_bit_lsb_mutant_is_visible_with_asymmetric_input():
    route = _module()
    name = "fl::GenericSoftwareSPIOutput<(unsigned char)2, (unsigned char)3, 4ul>::writeByte(unsigned char)"
    program = _patch(_program(), name, 0x0E, bytes.fromhex("1317f501"))
    program = _patch(program, name, 0x16, bytes.fromhex("7d87"))
    result = _run("merge_route_byte", 0x96, program)
    _clean(result)
    assert "byte-data-order-mismatch" in route.assess_portable_byte(result, 0x96).errors


def test_rv32_route_conditional_mapped_ram_path_is_not_portable_api_evidence():
    """Synthetic prior memory state, NOT an actual native SDK/MMIO witness."""
    route = _module()
    program = _program()
    ram = 0x20000000
    data = []
    for block in program.data:
        if "ILh2" in block.symbol and "5sPortE" in block.symbol:
            block = replace(block, data=ram.to_bytes(4, "little"))
        elif "ILh2" in block.symbol and "8sPinMaskE" in block.symbol:
            block = replace(block, data=(4).to_bytes(4, "little"))
        data.append(block)
    data.append(route.DataBlock("unit_conditional_ram", ram, 4, bytes(4)))
    result = _run("merge_route_bit", 1, replace(program, data=tuple(data)))
    _clean(result)
    assert "portable-route-missing" in route.assess_portable_bit(result, 1).errors


def test_rv32_route_branch_into_middle_of_four_byte_instruction_rejects():
    # Actual branch at bit+0x2e now targets bit+0x32, inside LUI at+0x30.
    result = _run(
        "merge_route_bit",
        1,
        _patch(_program(), "merge_route_bit", 0x2E, bytes.fromhex("91c3")),
    )
    assert (
        result.authentication_errors or result.decode_errors or result.execution_errors
    )


def test_rv32_route_local_redirect_skipping_clock_low_is_semantic_failure():
    route = _module()
    entry = _symbol("merge_route_bit")["address"]
    program = _patch(
        _program(), "merge_route_bit", 0xBE, _cj(entry + 0xBE, entry + 0x70)
    )
    result = _run("merge_route_bit", 1, program)
    _clean(result)
    assert "clock-phase-missing" in route.assess_portable_bit(result, 1).errors


def test_rv32_route_competing_partial_code_alias_cannot_authorize_instruction_fetch():
    route = _module()
    program = _program()
    original = next(
        block for block in program.code if block.symbol == "merge_route_bit"
    )
    alias = route.CodeBlock(
        "unit_partial_code_alias", original.address + 2, original.code[2:]
    )
    result = _run("merge_route_bit", 1, replace(program, code=(*program.code, alias)))
    assert result.authentication_errors


def _li32(register, value):
    """Synthetic RV32 LUI/ADDI pair; no SDK type or writer reconstruction."""
    high = (value + 0x800) >> 12
    low = value - (high << 12)
    lui = (high & 0xFFFFF) << 12 | register << 7 | 0x37
    addi = (low & 0xFFF) << 20 | register << 15 | register << 7 | 0x13
    return lui.to_bytes(4, "little") + addi.to_bytes(4, "little")


def _memory_probe(address, *, load=False, x0_store=False):
    route = _module()
    entry = 0x1000
    code = _li32(5, address)
    if x0_store:
        code += bytes.fromhex("13001000")  # ADDI x0,x0,1 must discard rd0.
    else:
        code += bytes.fromhex("13031000")  # ADDI t1,x0,1.
    if load:
        code += bytes.fromhex("03a30200")  # LW t1,0(t0).
    else:
        code += bytes.fromhex("23a00200" if x0_store else "23a06200")
    code += bytes.fromhex("8280")
    program = _program()
    program = replace(
        program, code=(*program.code, route.CodeBlock("unit_memory_probe", entry, code))
    )
    return route, program, entry


def test_rv32_route_memory_unknown_store_without_unknown_load_rejects():
    route, program, entry = _memory_probe(0x12345000)
    result = route.execute_slice(program, entry)
    assert result.authentication_errors == [] and result.decode_errors == []
    assert "unknown-store" in result.execution_errors and not result.paths


@pytest.mark.parametrize("load", [False, True])
@pytest.mark.parametrize("boundary", ["misaligned", "cross-object"])
def test_rv32_route_memory_alignment_and_object_boundaries_are_model_premises(
    load, boundary
):
    # These are declared-object model restrictions, NOT a claim that this SDK
    # or physical RV32 device necessarily faults on every unaligned access.
    base = 0x20002000
    route, program, entry = _memory_probe(
        base + int(boundary == "misaligned"), load=load
    )
    if boundary == "misaligned":
        blocks = (route.DataBlock("unit_eight_bytes", base, 8, bytes(8)),)
    else:
        blocks = (
            route.DataBlock("unit_left", base, 2, bytes(2)),
            route.DataBlock("unit_right", base + 2, 2, bytes(2)),
        )
    result = route.execute_slice(replace(program, data=(*program.data, *blocks)), entry)
    assert result.authentication_errors == [] and result.decode_errors == []
    assert result.execution_errors and not result.paths
    assert "declared-object-memory-permissions" in result.assumptions


@pytest.mark.parametrize("target", ["code", "readonly-data"])
def test_rv32_route_memory_readonly_store_is_rejected_before_memory_changes(target):
    # Executable slices are model-readonly even if a real ELF segment is RWE.
    # Const-export data permissions are declared here; no MMU fact is inferred.
    address = 0x1000 if target == "code" else 0x20003000
    route, program, entry = _memory_probe(address)
    if target == "readonly-data":
        program = replace(
            program,
            data=(
                *program.data,
                route.DataBlock("unit_const", address, 4, bytes(4), writable=False),
            ),
        )
    result = route.execute_slice(program, entry)
    assert result.authentication_errors == [] and result.decode_errors == []
    assert "readonly-store" in result.execution_errors and not result.paths


def test_rv32_route_register_x0_is_immutable_under_generic_destination_writes():
    address = 0x20004000
    route, program, entry = _memory_probe(address, x0_store=True)
    program = replace(
        program,
        data=(
            *program.data,
            route.DataBlock("unit_writable_ram", address, 4, b"\x11\x22\x33\x44"),
        ),
    )
    result = route.execute_slice(program, entry)
    _clean(result)
    assert len(result.paths) == 1
    assert result.paths[0].final_memory["unit_writable_ram"] == bytes(4)


def test_rv32_route_register_generic_ra_write_cannot_preserve_a_fabricated_return_token():
    route = _module()
    program = _program()
    entry = 0x1000
    # ADDI ra,x0,0 destroys the entry return token; RET cannot be waved through.
    code = bytes.fromhex("930000008280")
    program = replace(
        program, code=(*program.code, route.CodeBlock("unit_ra_clobber", entry, code))
    )
    result = route.execute_slice(program, entry)
    assert result.authentication_errors == [] and result.decode_errors == []
    assert result.execution_errors and not result.paths


@pytest.mark.parametrize("kind", ["ordinary", "api-call", "api-tail"])
def test_rv32_route_abi_call_alignment_rejects_before_callee_api_events(kind):
    """16-byte SP is an ABI/model precondition, not a physical fault claim."""
    route = _module()
    entry = 0x42010000
    callee = entry + 0x100
    api = _symbol(WRITE)["address"]
    # SP-=4, SW ra,0(sp), known pin/value: accesses are word-aligned and
    # final SP can be restored, so final-frame checks alone are insufficient.
    prefix = bytes.fromhex("1301c1ff2320110009458545")
    if kind == "api-tail":
        caller = prefix + _jal(entry + len(prefix), api, rd=0)
    else:
        target = callee if kind == "ordinary" else api
        caller = prefix + _jal(entry + len(prefix), target)
        caller += bytes.fromhex("83200100130141008280")
    program = _program()
    blocks = [*program.code, route.CodeBlock("unit_misaligned_caller", entry, caller)]
    if kind == "ordinary":
        # A bad ordinary callee could repair its SP temporarily and emit an
        # aligned API call. Require rejection BEFORE entering this body, rather
        # than a late failure after that observable event.
        body = bytes.fromhex("130141ff2324110009458545")
        body += _jal(callee + len(body), api)
        body += bytes.fromhex("832081001301c1008280")
        blocks.append(route.CodeBlock("unit_temporarily_aligned_callee", callee, body))
    result = route.execute_slice(replace(program, code=tuple(blocks)), entry)
    assert result.authentication_errors == [] and result.decode_errors == []
    assert "misaligned-call-stack" in result.execution_errors
    assert not result.paths
    assert result.failure_event_prefixes == [()], (
        "ABI failure must precede API observation"
    )
