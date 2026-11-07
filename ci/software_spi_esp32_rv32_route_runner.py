"""Owned C6 conditional compiled-route experiment, never device admission.

Only run_c6_route_proof(root) creates an owned attempt. Structural ELF objects
and conditional interpreter results cannot independently authenticate a build.
The two discovery builds freeze this attempt's current SDK, not prior receipts.
"""

import configparser
import hashlib
import json
import shlex
import sys
from dataclasses import asdict, dataclass, field, replace
from pathlib import Path

from ci import software_spi_esp32_rv32_elf as elf
from ci import software_spi_esp32_rv32_route_proof as model
from ci import software_spi_esp32_selection_runner as selection
from ci import software_spi_init_proof as native
from ci import software_spi_my9221_rp2040_runner as vendor


EXAMPLE = "examples/AutoResearch/AutoResearch.ino"
HOOK = "examples/AutoResearch/AutoResearchStartupHook.cpp"
GENERIC = "src/platforms/shared/spi_bitbang/generic_software_spi.h"
STAGES = ("forced-current", "reversed-public-byte", "forced-restored", "native-inverse")
BOOTSTRAPS = ("discover-forced-profile", "discover-native-profile")
COMPLETE_EXECUTED_ARGV = False
PREMISES = frozenset(
    (
        "conditional-setup-entry-not-firmware-startup",
        "normal-callee-abi-and-nonaliasing-caller-memory",
        "isolated-stack-and-declared-object-permissions",
        "startup-zero-initialized-bss-assumed",
        "portable-pad-input-independent-of-output-latch",
        "pinMode-preserves-modeled-latch-register-state-assumed",
    )
)
_LEAVES = frozenset(
    ("init", "bit0", "bit1", "cpp-bit0", "cpp-bit1", "byte-all256", "toggle")
)
_WRITE = "_ZN2fl12digitalWriteEiNS_8PinValueE"
_READ = "_ZN2fl11digitalReadEi"
_MODE = "_ZN2fl7pinModeEiNS_7PinModeE"
_OWNERS = {}


def _sha(raw):
    return hashlib.sha256(raw).hexdigest()


def _is_native(stage):
    if stage not in (*STAGES, *BOOTSTRAPS):
        raise ValueError("unknown closed route stage")
    return stage in ("native-inverse", "discover-native-profile")


def _stage_defines(stage):
    return [] if _is_native(stage) else ["-DFASTLED_FORCE_SOFTWARE_PINS=0"]


def _validate_recipe(stage, tokens):
    # Reuse the reviewed scalar/override parser, supplying its own four oracle
    # definitions only for parsing. They are not submitted or source semantics.
    if not isinstance(tokens, (tuple, list)) or any(
        not isinstance(x, str) for x in tokens
    ):
        raise ValueError("invalid recipe tokens")
    native_cell = _is_native(stage)
    selection.validate_stage_defines(
        "native-inverse-control" if native_cell else "baseline",
        [
            *tokens,
            f"-DEXPECT_FORCED={0 if native_cell else 1}",
            "-DEXPECT_NO_PINMAP=0",
            "-DFASTLED_SELECTION_ASSERT_SCOPE=0",
        ],
        selection._SelectionCell.FORCE0_NOMAP_ABSENT,
    )


def _validate_profile(info):
    selection.selection.validate_c6_profile(info)


def _producer_sources(stage):
    native_cell = _is_native(stage)
    checks = """
#ifdef FASTLED_NO_PINMAP
#error "route-profile-no-pinmap-absent"
#endif
"""
    if native_cell:
        checks += """
#ifdef FASTLED_FORCE_SOFTWARE_PINS
#error "route-profile-force-absent"
#endif
// route-profile-force-literal: native configuration has no operand.
#ifndef HAS_HARDWARE_PIN_SUPPORT
#error "route native provider advertisement missing"
#endif
static_assert(__is_base_of(fl::_ESPPIN<2, (fl::u32(1) << 2), true>, fl::FastPin<2>), "route native GPIO2");
static_assert(__is_base_of(fl::_ESPPIN<3, (fl::u32(1) << 3), true>, fl::FastPin<3>), "route native GPIO3");
static_assert(fl::BitbangPin<fl::FastPin<2>>::kAtomicWrite, "route native data atomic");
static_assert(fl::BitbangPin<fl::FastPin<3>>::kAtomicWrite, "route native clock atomic");
"""
    else:
        checks += """
#ifndef FASTLED_FORCE_SOFTWARE_PINS
#error "route-profile-force-literal missing"
#endif
static_assert(FASTLED_FORCE_SOFTWARE_PINS == 0, "route-profile-force-literal");
#ifdef HAS_HARDWARE_PIN_SUPPORT
#error "route forced provider advertisement present"
#endif
static_assert(__is_base_of(fl::detail::ForcedSoftwarePin<2>, fl::FastPin<2>), "route forced GPIO2");
static_assert(__is_base_of(fl::detail::ForcedSoftwarePin<3>, fl::FastPin<3>), "route forced GPIO3");
static_assert(!fl::BitbangPin<fl::FastPin<2>>::kAtomicWrite, "route portable data policy");
static_assert(!fl::BitbangPin<fl::FastPin<3>>::kAtomicWrite, "route portable clock policy");
"""
    checks += """
static_assert(!fl::BitbangPin<fl::FastPin<2>>::kTwoWriteStream, "route explicit atomic policy");
static_assert(fl::BitbangPin<fl::FastPin<2>>::kMinWriteCycles == 0, "no measured latency credit");
"""
    body = """
extern "C" {
extern const volatile fl::u32 merge_sdk_set __attribute__((used)) = GPIO_OUT_W1TS_REG;
extern const volatile fl::u32 merge_sdk_out __attribute__((used)) = GPIO_OUT_REG;
extern const volatile fl::u32 merge_sdk_input __attribute__((used)) = GPIO_IN_REG;
extern const volatile fl::u32 merge_sdk_clear __attribute__((used)) = GPIO_OUT_W1TC_REG;
extern const volatile fl::u32 merge_public_output __attribute__((used)) = static_cast<fl::u32>(fl::PinMode::Output);
extern const volatile fl::u32 merge_public_high __attribute__((used)) = static_cast<fl::u32>(fl::PinValue::High);
extern const volatile fl::u32 merge_public_low __attribute__((used)) = static_cast<fl::u32>(fl::PinValue::Low);
volatile fl::u8 merge_input0 = 0;
volatile fl::u8 merge_input1 = 1;
volatile fl::u8 merge_byte_a5 = 0xa5;
volatile fl::u8 merge_byte_5a = 0x5a;
volatile fl::u32 merge_delay_enable = 0;
volatile fl::u32 merge_export_sink = 0;
void merge_route_cpp_bit(fl::u8 value);
__attribute__((used,noinline,noipa)) void merge_route_init() {
    fl::GenericSoftwareSPIOutput<2, 3, 4> spi; spi.init();
}
__attribute__((used,noinline,noipa)) void merge_route_bit(fl::u8 value) {
    fl::GenericSoftwareSPIOutput<2, 3, 4>::writeBit<0>(value);
}
__attribute__((used,noinline,noipa)) void merge_route_byte(fl::u8 value) {
    fl::GenericSoftwareSPIOutput<2, 3, 4>::writeByte(value);
}
__attribute__((used,noinline,noipa)) void merge_route_toggle() { fl::FastPin<2>::toggle(); }
__attribute__((used,noinline,noipa)) void merge_delay33() { fl::BitbangPin<fl::FastPin<2>>::delay<33>(); }
__attribute__((used,noinline,noipa)) void merge_delay_wide() { fl::BitbangPin<fl::FastPin<2>>::delay<(1LL << 33) + 1>(); }
}
void setup() {
    merge_export_sink = merge_sdk_set + merge_sdk_clear + merge_sdk_out + merge_sdk_input + merge_public_output + merge_public_high + merge_public_low;
    merge_route_init();
    merge_route_bit(merge_input0); merge_route_bit(merge_input1);
    merge_route_byte(merge_byte_a5); merge_route_byte(merge_byte_5a);
    merge_route_cpp_bit(merge_input0); merge_route_cpp_bit(merge_input1);
    merge_route_toggle();
    if (merge_delay_enable) { merge_delay33(); merge_delay_wide(); }
}
void loop() {}
"""
    sketch = (
        '#include <Arduino.h>\n#include <FastLED.h>\n#include "platforms/shared/spi_bitbang/generic_software_spi.h"\n'
        + checks
        + body
    )
    companion = (
        '#include <FastLED.h>\n#include <Arduino.h>\n#include "platforms/shared/spi_bitbang/generic_software_spi.h"\n'
        + checks
        + """
extern "C" __attribute__((used,noinline,noipa)) void merge_route_cpp_bit(fl::u8 value) {
    fl::GenericSoftwareSPIOutput<2, 3, 4>::writeBit<0>(value);
}
"""
    )
    if not native_cell:
        sketch = sketch.replace(
            "extern const volatile fl::u32 merge_sdk_out __attribute__((used)) = GPIO_OUT_REG;\n",
            "",
        )
        sketch = sketch.replace(
            "extern const volatile fl::u32 merge_sdk_input __attribute__((used)) = GPIO_IN_REG;\n",
            "",
        )
        sketch = sketch.replace(" + merge_sdk_out + merge_sdk_input", "")
    return {EXAMPLE: sketch.encode(), HOOK: companion.encode()}


def _byte_block(reverse=False):
    return (
        b"\tstatic void writeByte(u8 b) FL_NO_EXCEPT {\n"
        + b"".join(
            b"\t\twriteBit<" + str(bit).encode() + b">(b);\n"
            for bit in (range(8) if reverse else range(7, -1, -1))
        )
        + b"\t}\n"
    )


def _reverse_public_byte(original):
    before, after = _byte_block(), _byte_block(True)
    if original.count(before) != 1:
        raise ValueError("unreviewed public byte source control")
    return original.replace(before, after)


def _restore_public_byte(mutant):
    if mutant.count(_byte_block(True)) != 1:
        raise ValueError("unreviewed reversed public byte source")
    return mutant.replace(_byte_block(True), _byte_block())


# Code-owned raw identities derived from reviewed compiler forms; no JSON is
# read by the factory. Function extents may relocate/change and are decoded.
_SYMBOL_SPECS = {
    "forced": {
        "merge_public_low": (1, 1, 4),
        "_ZN2fl6detail17ForcedSoftwarePinILh3ENS0_20ForcedSoftwarePinMapILh3EEEE5sPortE": (
            1,
            2,
            4,
        ),
        "gpio_config": (2, 1, None),
        "merge_delay33": (2, 1, None),
        "_ZN2fl11digitalReadEi": (2, 1, None),
        "merge_public_output": (1, 1, 4),
        "_ZN2fl6detail17ForcedSoftwarePinILh3ENS0_20ForcedSoftwarePinMapILh3EEEE8sPinMaskE": (
            1,
            2,
            4,
        ),
        "merge_route_byte": (2, 1, None),
        "merge_route_toggle": (2, 1, None),
        "merge_byte_5a": (1, 1, 1),
        "gpio_set_level": (2, 1, None),
        "_ZN2fl9platforms12digitalWriteEiNS_8PinValueE": (2, 2, None),
        "merge_byte_a5": (1, 1, 1),
        "gpio_get_level": (2, 1, None),
        "merge_public_high": (1, 1, 4),
        "merge_input1": (1, 1, 1),
        "merge_delay_enable": (1, 1, 4),
        "_ZN2fl24GenericSoftwareSPIOutputILh2ELh3ELm4EE9writeByteEh": (2, 2, None),
        "merge_route_bit": (2, 1, None),
        "merge_route_init": (2, 1, None),
        "merge_route_cpp_bit": (2, 1, None),
        "merge_delay_wide": (2, 1, None),
        "_ZN2fl6detail17ForcedSoftwarePinILh2ENS0_20ForcedSoftwarePinMapILh2EEEE8sPinMaskE": (
            1,
            2,
            4,
        ),
        "_ZN2fl6detail17ForcedSoftwarePinILh2ENS0_20ForcedSoftwarePinMapILh2EEEE5sPortE": (
            1,
            2,
            4,
        ),
        "_ZN2fl6detail17ForcedSoftwarePinILh2ENS0_20ForcedSoftwarePinMapILh2EEEE7sInPortE": (
            1,
            2,
            4,
        ),
        "_Z5setupv": (2, 1, None),
        "merge_input0": (1, 1, 1),
        "merge_export_sink": (1, 1, 4),
        "merge_sdk_set": (1, 1, 4),
        "_ZN2fl7pinModeEiNS_7PinModeE": (2, 1, None),
        "_ZN2fl12digitalWriteEiNS_8PinValueE": (2, 1, None),
        "merge_sdk_clear": (1, 1, 4),
    },
    "native": {
        "merge_public_low": (1, 1, 4),
        "gpio_config": (2, 1, None),
        "merge_delay33": (2, 1, None),
        "merge_public_output": (1, 1, 4),
        "merge_route_byte": (2, 1, None),
        "merge_route_toggle": (2, 1, None),
        "merge_byte_5a": (1, 1, 1),
        "gpio_set_level": (2, 1, None),
        "_ZN2fl9platforms12digitalWriteEiNS_8PinValueE": (2, 2, None),
        "merge_sdk_out": (1, 1, 4),
        "merge_byte_a5": (1, 1, 1),
        "merge_public_high": (1, 1, 4),
        "merge_input1": (1, 1, 1),
        "merge_delay_enable": (1, 1, 4),
        "_ZN2fl24GenericSoftwareSPIOutputILh2ELh3ELm4EE9writeByteEh": (2, 2, None),
        "merge_route_bit": (2, 1, None),
        "merge_route_init": (2, 1, None),
        "merge_route_cpp_bit": (2, 1, None),
        "merge_delay_wide": (2, 1, None),
        "_Z5setupv": (2, 1, None),
        "merge_input0": (1, 1, 1),
        "merge_export_sink": (1, 1, 4),
        "merge_sdk_set": (1, 1, 4),
        "_ZN2fl7pinModeEiNS_7PinModeE": (2, 1, None),
        "merge_sdk_clear": (1, 1, 4),
        "merge_sdk_input": (1, 1, 4),
    },
}


def _required_symbols(stage):
    return tuple(_SYMBOL_SPECS["native" if _is_native(stage) else "forced"])


def _program_from_owned_elf(image, stage, sdk_layout_directory):
    parsed = elf.extract_elf_objects(
        image,
        required_symbols=_required_symbols(stage),
        sdk_layout_directory=sdk_layout_directory,
    )
    specs = _SYMBOL_SPECS["native" if _is_native(stage) else "forced"]
    if set(parsed.objects) != set(specs):
        raise ValueError("unowned ELF program object universe")
    code, data = [], []
    for name, (kind, binding, size) in specs.items():
        item = parsed.objects[name]
        if (
            item.raw_name != name
            or item.kind != kind
            or item.binding != binding
            or item.size <= 0
            or size is not None
            and item.size != size
            or item.data is not None
            and len(item.data) != item.size
        ):
            raise ValueError("ELF program kind/binding/extent disagreement")
        if kind == 2:
            if item.data is None:
                raise ValueError("missing reached function storage")
            code.append(model.CodeBlock(name, item.address, item.data))
        else:
            data.append(
                model.DataBlock(
                    name,
                    item.address,
                    item.size,
                    item.data,
                    writable=not name.startswith(("merge_public_", "merge_sdk_")),
                )
            )
    # Selected captures used to design these names do not authorize bytes here.
    # All bytes above came from this owned build's complete structurally parsed ELF.
    boundaries = [
        model.ApiBoundary(model.ApiKind.MODE, parsed.objects[_MODE].address, _MODE)
    ]
    if not _is_native(stage):
        boundaries += [
            model.ApiBoundary(
                model.ApiKind.WRITE, parsed.objects[_WRITE].address, _WRITE
            ),
            model.ApiBoundary(model.ApiKind.READ, parsed.objects[_READ].address, _READ),
        ]
    program = model.Program(
        tuple(code), tuple(data), tuple(boundaries), zero_initialized_bss=True
    )
    if _is_native(stage):
        program = replace(program, native_gpio=model.native_gpio_map(program))
    # Validate ownership/alias/permissions before exposing a model object.
    model._Machine(program).validate()
    return program


@dataclass(frozen=True)
class RouteAnalysis:
    stage: str
    execution_errors: tuple
    byte_counterexamples: tuple[int, ...]
    setup_reached: bool
    leaf_coverage: frozenset[str]
    native_properties_pass: bool
    forced_route_counterexample: bool
    outcomes: tuple
    premises: frozenset[str] = PREMISES
    runtime_proven: bool = False


def _reverse8(value):
    return sum(((value >> bit) & 1) << (7 - bit) for bit in range(8))


def _portable_bit(value):
    return (
        ("digitalWrite", (2, value & 1)),
        ("digitalWrite", (3, 1)),
        ("digitalWrite", (3, 0)),
    )


def _portable_byte(value):
    return sum((_portable_bit((value >> bit) & 1) for bit in range(7, -1, -1)), ())


def _events(path):
    return tuple((event.name, event.arguments) for event in path.events)


def _clean(result, expected_paths):
    required = {
        "normal-callee-ABI-and-nonalias",
        "declared-object-memory-permissions",
        "entry-return-token-and-isolated-stack",
        "selected-BSS-zero-initialization",
    }
    # Exact model assumptions are retained verbatim in every outcome. Require
    # the model's actual nonempty premise list rather than inventing ABI facts.
    if (
        result.authentication_errors
        or result.decode_errors
        or result.execution_errors
        or len(result.paths) != expected_paths
        or not required.issubset(result.assumptions)
    ):
        raise ValueError("unresolved/extra executed model outcome")
    if any(path.initial_out is not None for path in result.paths) and not {
        "declared-native-register-effects",
        "native-pinMode-summary-no-latch-writes",
    }.issubset(result.assumptions):
        raise ValueError("missing native peripheral-effect model premises")
    for path in result.paths:
        if (
            not path.normal_return
            or not path.stack_restored
            or not path.callee_saved_restored
        ):
            raise ValueError("invalid ABI model return")
    return required


def _native_writes(path):
    return tuple(
        (event.register, event.value, event.width)
        for event in path.mmio_events
        if event.kind == "write"
    )


def _native_bit(value):
    return (("SET" if value & 1 else "CLEAR", 4, 4), ("SET", 8, 4), ("CLEAR", 8, 4))


def _native_byte(value):
    return sum((_native_bit(value >> bit) for bit in range(7, -1, -1)), ())


def _assess_program(stage, program):
    native_cell = _is_native(stage)
    entries = {item.symbol: item.address for item in program.code}
    setup_name = "_Z5setupv"
    needed = (
        setup_name,
        "merge_route_init",
        "merge_route_bit",
        "merge_route_cpp_bit",
        "merge_route_byte",
        "merge_route_toggle",
    )
    if any(name not in entries for name in needed):
        raise ValueError("missing setup/direct-leaf entry")
    outcomes = []
    counters = []
    native_contrasts = []

    def execute(name, argument=None, selected=None, paths=1):
        result = model.execute_slice(
            program if selected is None else selected, entries[name], argument=argument
        )
        _clean(result, paths)
        outcomes.append({"entry": name, "argument": argument, "result": asdict(result)})
        return result

    setup = execute(setup_name, paths=1 if native_cell else 2)
    for path in setup.paths:
        if not all(name in path.entered_symbols for name in needed[1:]):
            raise ValueError("setup does not reach all selected leaves")
        if native_cell:
            expected = (
                (("CLEAR", 8, 4),)
                + _native_bit(0)
                + _native_bit(1)
                + _native_byte(0xA5)
                + _native_byte(0x5A)
                + _native_bit(0)
                + _native_bit(1)
                + (("CLEAR", 4, 4),)
            )
            if _native_writes(path) != expected:
                raise ValueError("wrong native setup trace")
        else:
            # Palindromic setup bytes cannot witness bit order. Direct all256
            # byte executions below are indispensable independent evidence.
            tail = 1 - path.pad_samples[-1]
            expected = (
                (("pinMode", (2, 1)), ("pinMode", (3, 1)), ("digitalWrite", (3, 0)))
                + _portable_bit(0)
                + _portable_bit(1)
                + _portable_byte(0xA5)
                + _portable_byte(0x5A)
                + _portable_bit(0)
                + _portable_bit(1)
                + (("digitalRead", (2,)), ("digitalWrite", (2, tail)))
            )
            if _events(path) != expected:
                raise ValueError("wrong portable setup trace")
    init = execute("merge_route_init")
    for path in init.paths:
        expected_modes = (("pinMode", (2, 1)), ("pinMode", (3, 1)))
        if _events(path) != expected_modes + (
            () if native_cell else (("digitalWrite", (3, 0)),)
        ):
            raise ValueError("wrong init API trace")
        if native_cell and _native_writes(path) != (("CLEAR", 8, 4),):
            raise ValueError("wrong native init clock trace")
    for name in ("merge_route_bit", "merge_route_cpp_bit"):
        for value in (0, 1):
            result = execute(name, value)
            errors = (
                model.assess_native_bit(result, value).errors
                if native_cell
                else model.assess_portable_bit(result, value).errors
            )
            if errors:
                raise ValueError("invalid bit property: " + str(errors))
            if native_cell:
                mismatch = model.assess_portable_bit(result, value).errors
                if not mismatch:
                    raise ValueError(
                        "native inverse lacks concrete forced-route mismatch"
                    )
                native_contrasts.append(tuple(mismatch))
    for value in range(256):
        result = execute("merge_route_byte", value)
        expected_value = _reverse8(value) if stage == "reversed-public-byte" else value
        for path in result.paths:
            trace = _native_writes(path) if native_cell else _events(path)
            expected = (
                _native_byte(expected_value)
                if native_cell
                else _portable_byte(expected_value)
            )
            if trace != expected:
                raise ValueError("wrong exact typed byte trace")
        errors = (
            model.assess_native_byte(result, value).errors
            if native_cell
            else model.assess_portable_byte(result, value).errors
        )
        if errors:
            counters.append(value)
        if stage != "reversed-public-byte" and errors:
            raise ValueError("invalid byte property")
    if native_cell:
        for data in (0, 4):
            for pad in (0, 4):
                selected = replace(program, initial_out=data, pad_input=pad)
                toggle = execute("merge_route_toggle", selected=selected)
                if model.assess_native_toggle(toggle).errors:
                    raise ValueError("wrong native OUT latch toggle")
    else:
        toggle = execute("merge_route_toggle", paths=2)
        if {path.pad_samples for path in toggle.paths} != {(0,), (1,)}:
            raise ValueError("portable toggle lacks independent pad outcomes")
        for path in toggle.paths:
            if _events(path) != (
                ("digitalRead", (2,)),
                ("digitalWrite", (2, 1 - path.pad_samples[0])),
            ):
                raise ValueError("wrong portable toggle trace")
    analysis = RouteAnalysis(
        stage,
        (),
        tuple(counters),
        True,
        _LEAVES,
        native_cell and len(native_contrasts) == 4,
        native_cell and len(native_contrasts) == 4,
        tuple(outcomes),
    )
    _validate_analysis(stage, analysis)
    return analysis


def _validate_analysis(stage, analysis):
    expected = (
        tuple(value for value in range(256) if _reverse8(value) != value)
        if stage == "reversed-public-byte"
        else ()
    )
    if (
        stage not in STAGES
        or getattr(analysis, "stage", stage) != stage
        or analysis.premises != PREMISES
        or analysis.execution_errors
        or analysis.byte_counterexamples != expected
        or not analysis.setup_reached
        or analysis.leaf_coverage != _LEAVES
        or analysis.runtime_proven
        or analysis.native_properties_pass != _is_native(stage)
        or analysis.forced_route_counterexample != _is_native(stage)
    ):
        raise ValueError("invalid exact route stage analysis/scope")


@dataclass
class RouteStage:
    name: str
    actual_returncode: int
    directory: Path
    artifacts: dict[str, str]
    analysis: RouteAnalysis | None = None
    sources: dict[str, str] = field(default_factory=dict)
    configuration: dict = field(default_factory=dict)
    profile: dict = field(default_factory=dict)
    before: dict = field(default_factory=dict)
    after: dict = field(default_factory=dict)
    controlled_sources: dict[str, str] = field(default_factory=dict)


@dataclass(frozen=True)
class RouteProof:
    root: Path
    workspace: Path
    directory: Path
    inputs: dict
    bootstraps: tuple
    stages: tuple
    frozen: dict
    premises: frozenset[str] = PREMISES
    factory_provenance: bool = True
    device_proven: bool = False
    runtime_proven: bool = False
    delay_qualified: bool = False
    bin_mapping_qualified: bool = False
    startup_proven: bool = False
    full_finding_qualified: bool = False
    complete_executed_argv: bool = False


@dataclass
class _BuildContext:
    root: Path
    workspace: Path
    saved: Path
    environment: dict
    tools: dict
    engine_profile: dict
    roots: tuple = ()
    info: dict = field(default_factory=dict)
    expected_profile: dict = field(default_factory=dict)
    bootstrap: bool = False


@dataclass(frozen=True)
class _Window:
    completed: object
    before: dict
    after: dict


_RUNTIME = {}


def _freeze_inputs(root):
    result = native._inputs(root)
    # Include code-owned new helpers before a commit/snapshot manifest can
    # enumerate them. Their presence is mandatory, never a receipt override.
    for name in (
        "ci/software_spi_esp32_rv32_route_runner.py",
        "ci/software_spi_esp32_rv32_route_proof.py",
        "ci/software_spi_esp32_rv32_elf.py",
        "ci/software_spi_audit.py",
    ):
        path = root / name
        if path.is_symlink() or not path.is_file():
            raise ValueError("unsafe owned factory input")
        result[name] = _sha(path.read_bytes())
    return result


def _verify_retained_files(directory, expected):
    if (
        not isinstance(expected, dict)
        or not expected
        or directory.is_symlink()
        or not directory.is_dir()
    ):
        raise ValueError("missing retained artifact universe")
    observed = {}
    for path in directory.rglob("*"):
        if path.is_symlink():
            raise ValueError("foreign retained artifact symlink")
        if path.is_file():
            observed[path.relative_to(directory).as_posix()] = _sha(path.read_bytes())
    if (
        any(
            not isinstance(name, str)
            or Path(name).is_absolute()
            or ".." in Path(name).parts
            for name in expected
        )
        or observed != expected
    ):
        raise ValueError("retained artifact hash/universe changed")


def _hash_files(directory):
    result = {}
    for path in directory.rglob("*"):
        if path.is_symlink():
            raise ValueError("unsafe retained artifact path")
        if path.is_file():
            result[path.relative_to(directory).as_posix()] = _sha(path.read_bytes())
    return result


def _compile_window(context, stage):
    _is_native(stage)
    workspace, saved = context.workspace, context.saved
    environment, tools, engine = (
        context.environment,
        context.tools,
        context.engine_profile,
    )
    saved.mkdir(parents=True, exist_ok=True)
    command = ["bash", "compile", "esp32c6", "--examples", "AutoResearch"]
    if _stage_defines(stage):
        command += [
            "--defines",
            ",".join(token.removeprefix("-D") for token in _stage_defines(stage)),
        ]
    command += ["-v", "--build-info", str(saved / "build-info.json")]
    vendor._json(
        saved / "invocation.json",
        {
            "argv": command,
            "cwd": workspace,
            "complete_executed_argv": False,
            "logical_stage": stage,
        },
    )
    vendor._ensure_stage_engine(workspace, saved, environment, tools, engine)
    before = vendor._daemon_identity(
        workspace, saved, "build-before", environment, tools
    )
    vendor._verify_engine_profile(saved, "build-before", engine, before)
    try:
        completed = native._run(
            command, workspace, saved / "build.log", build=True, environment=environment
        )
    finally:
        pending = sys.exc_info()[1]
        try:
            after = vendor._daemon_identity(
                workspace, saved, "build-after", environment, tools
            )
            vendor._verify_serving_engine(saved, "build-after", before, after)
        except (OSError, ValueError, KeyError, TypeError) as error:
            failure = {
                "complete": False,
                "compile_error": str(pending) if pending else None,
                "after_engine_error": str(error),
            }
            if isinstance(pending, KeyboardInterrupt):
                try:
                    vendor._json(saved / "build-session-failure.json", failure)
                finally:
                    raise pending from error
            vendor._json(saved / "build-session-failure.json", failure)
            if pending is not None:
                raise pending from error
            raise
    selection._verify_submission_route(workspace, environment, completed.stdout)
    return _Window(completed, before, after)


def _configuration(info, workspace, saved, stage):
    project = workspace / ".build/fbuild/esp32c6"
    release = Path(info["prog_path"]).parent
    if not release.is_relative_to(project) or release.is_symlink():
        raise ValueError("foreign compiled artifact directory")
    ini = project / "platformio.ini"
    parser = configparser.ConfigParser(
        interpolation=None, inline_comment_prefixes=("#", ";"), strict=True
    )
    parser.read_string(ini.read_text())
    if (
        parser.get("env:esp32c6", "platform", raw=True)
        != "https://github.com/pioarduino/platform-espressif32/releases/download/55.03.35/platform-espressif32.zip"
    ):
        raise ValueError("unbound current C6 platform pin")
    if parser.defaults() or [
        section for section in parser.sections() if section.startswith("env:")
    ] != ["env:esp32c6"]:
        raise ValueError("ambiguous actual project recipe")
    _validate_recipe(
        stage,
        shlex.split(parser.get("env:esp32c6", "build_flags", raw=True), comments=True),
    )
    (saved / "actual-platformio.ini").write_bytes(ini.read_bytes())
    raw_db = release / "compile_commands.raw.json"
    rows = json.loads(raw_db.read_text())
    if not isinstance(rows, list) or not rows:
        raise ValueError("missing actual planned database")
    rsp = {}
    normalized = []
    for row in rows:
        if not isinstance(row, dict) or "directory" not in row or "file" not in row:
            raise ValueError("malformed planned recipe")
        cwd = Path(row["directory"])
        if not cwd.is_absolute() or not cwd.resolve().is_relative_to(project.resolve()):
            raise ValueError("foreign planned recipe directory")
        tokens = row.get("arguments")
        if tokens is None:
            tokens = shlex.split(row["command"])
        if (
            "command" in row
            and "arguments" in row
            and tokens != shlex.split(row["command"])
        ):
            raise ValueError("contradictory planned recipe")
        expanded = _expand_response(tokens, cwd, project, rsp, ())
        _validate_recipe(stage, expanded)
        # Keep the actual source path/output/SDK/options; remove exactly the
        # one reviewed FORCE operand when comparing native and forced cells.
        normalized.append(
            {**row, "arguments": _normalized_tokens(expanded), "command": None}
        )
    (saved / "compile_commands.raw.json").write_bytes(raw_db.read_bytes())
    for name, raw in rsp.items():
        target = saved / "response-files" / Path(name).relative_to(project)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(raw)
    return {
        "normalized_rows": normalized,
        "response_sha256": {name: _sha(raw) for name, raw in rsp.items()},
        "planned_only": True,
        "complete_executed_argv": False,
    }


def _normalized_tokens(tokens):
    result = []
    index = 0
    while index < len(tokens):
        if tokens[index] == "-DFASTLED_FORCE_SOFTWARE_PINS=0":
            index += 1
            continue
        if (
            tokens[index] == "-D"
            and index + 1 < len(tokens)
            and tokens[index + 1] == "FASTLED_FORCE_SOFTWARE_PINS=0"
        ):
            index += 2
            continue
        result.append(tokens[index])
        index += 1
    return result


def _compatible_route_recipes(forced, native_profile):
    if set(forced) != set(native_profile) or set(
        forced.get("response_sha256", {})
    ) != set(native_profile.get("response_sha256", {})):
        raise ValueError("native/forced response recipe identity differs")
    if any(
        forced[key] != native_profile[key] for key in forced if key != "response_sha256"
    ):
        raise ValueError("route recipes differ beyond reviewed FORCE operand")


def _expand_response(tokens, cwd, project, captured, active):
    if not isinstance(tokens, list) or any(
        not isinstance(token, str) for token in tokens
    ):
        raise ValueError("invalid planned tokens")
    result = []
    for token in tokens:
        if not token.startswith("@"):
            result.append(token)
            continue
        path = Path(token[1:])
        path = path if path.is_absolute() else cwd / path
        if (
            path.is_symlink()
            or not path.resolve().is_relative_to(project.resolve())
            or not path.is_file()
            or path in active
        ):
            raise ValueError("unbound/cyclic response file")
        raw = path.read_bytes()
        captured[str(path)] = raw
        result.extend(
            _expand_response(
                shlex.split(raw.decode()), cwd, project, captured, (*active, path)
            )
        )
    return result


def _observe_final_dependencies(root, workspace, frozen):
    runtime = _RUNTIME.get(workspace)
    if runtime is None:
        raise ValueError("missing owned final dependency context")
    provider = asdict(selection._verify_provider_cohort())
    environment = selection._selection_environment(workspace)
    tools = {
        name: {
            "path": str(tool.path),
            "sha256": _sha(tool.path.read_bytes()),
            "version": tool.version,
        }
        for name, tool in runtime["tools"].items()
    }
    configuration = {}
    ini = workspace / ".build/fbuild/esp32c6/platformio.ini"
    if ini.exists():
        if ini.is_symlink():
            raise ValueError("unsafe restored project configuration")
        configuration[str(ini)] = _sha(ini.read_bytes())
    else:
        configuration[str(ini)] = "absent"
    native._verify_inputs(root, frozen["inputs"])
    native._verify_inputs(workspace, frozen["inputs"])
    profiles = {
        key: vendor._base_state(
            info,
            environment,
            runtime["tools"],
            runtime["roots"],
            workspace / ".build/fbuild/esp32c6",
        )
        for key, info in runtime["info"].items()
    }
    if set(profiles) != {"forced", "native"}:
        raise ValueError("missing final discovery profile observation")
    return {
        "inputs": _freeze_inputs(root),
        "sdk": vendor._tree_hashes(runtime["roots"]),
        "tools": tools,
        "environment": {
            key: _sha(value.encode()) for key, value in environment.items()
        },
        "provider": provider,
        "configuration": configuration,
        "profiles": profiles,
    }


def _verify_final_dependencies(root, workspace, frozen):
    keys = ("inputs", "sdk", "tools", "environment", "provider", "configuration")
    if not isinstance(frozen, dict) or any(
        not isinstance(frozen.get(key), dict) or not frozen[key] for key in keys
    ):
        raise ValueError("missing final dependency freeze")
    observed = _observe_final_dependencies(root, workspace, frozen)
    if (
        any(observed.get(key) != frozen[key] for key in keys)
        or "profiles" in frozen
        and (not frozen["profiles"] or observed.get("profiles") != frozen["profiles"])
    ):
        raise ValueError(
            "final source/SDK/tool/environment/provider/configuration drift"
        )


def _install_sources(workspace, stage):
    sources = _producer_sources(stage)
    others = tuple(
        sorted(
            path.relative_to(workspace).as_posix()
            for path in (workspace / "examples/AutoResearch").rglob("*.cpp")
            if path != workspace / HOOK
        )
    )
    if not others:
        raise ValueError("missing controlled AutoResearch application universe")
    for name in others:
        (workspace / name).write_bytes(
            b"// Owned minimal application fixture; real FastLED/SDK unchanged.\n"
        )
    for name, payload in sources.items():
        (workspace / name).write_bytes(payload)
    return (*sources, *others)


def _copy_layout(info, directory):
    framework, _ = selection._selection_sdk_roots(info, selection._SelectionProfile.C6)
    source = framework / "tools/esp32-arduino-libs/esp32c6/ld"
    directory.mkdir(parents=True, exist_ok=True)
    for filename, expected in vendor.mode_check._LAYOUT_HASHES.items():
        path = source / filename
        if (
            path.is_symlink()
            or not path.is_file()
            or _sha(path.read_bytes()) != expected
        ):
            raise ValueError("unbound current SDK layout script: " + filename)
        (directory / filename).write_bytes(path.read_bytes())


def _stage_profile(info, environment, tools, roots, project):
    return vendor._base_state(info, environment, tools, roots, project)


def _profile_equal(expected, observed):
    if any(
        not expected.get(key) or observed.get(key) != expected[key]
        for key in ("sdk", "tools", "environment", "configuration")
    ):
        raise ValueError("current route SDK/tool/environment/configuration drift")


def _compile_stage(context, stage):
    workspace, saved = context.workspace, context.saved
    changed = _install_sources(workspace, stage)
    staged = _freeze_inputs(workspace)
    runtime = _RUNTIME[workspace]
    native._verify_inputs(context.root, runtime["inputs"])
    expected_inputs = dict(runtime["inputs"])
    for relative in changed:
        expected_inputs[relative] = _sha((workspace / relative).read_bytes())
    original_header = runtime["original_header"]
    expected_inputs[GENERIC] = _sha(
        _reverse_public_byte(original_header)
        if stage == "reversed-public-byte"
        else original_header
    )
    if staged != expected_inputs:
        raise ValueError("uncontrolled staged input/source transition")
    if not context.bootstrap:
        _profile_equal(
            context.expected_profile,
            _stage_profile(
                context.info,
                context.environment,
                context.tools,
                context.roots,
                workspace / ".build/fbuild/esp32c6",
            ),
        )
    for name in (*changed, GENERIC):
        target = saved / "controlled-sources" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((workspace / name).read_bytes())
    window = _compile_window(context, stage)
    if window.completed.returncode != 0:
        raise ValueError("owned route build must compile successfully")
    native._verify_inputs(workspace, staged)
    info = selection._positive_info(workspace, saved, window.completed)
    _validate_profile(info)
    project = workspace / ".build/fbuild/esp32c6"
    vendor._check_staged_sources(
        workspace, staged, project, _producer_sources(stage)[EXAMPLE]
    )
    configuration = _configuration(info, workspace, saved, stage)
    roots = selection._selection_sdk_roots(info, selection._SelectionProfile.C6)
    tools = (
        vendor._tool_identities(
            info, workspace, context.environment, saved / "tool-identities"
        )
        if context.bootstrap
        else context.tools
    )
    profile = _stage_profile(info, context.environment, tools, roots, project)
    if not context.bootstrap:
        _profile_equal(context.expected_profile, profile)
        expected_configuration = _RUNTIME[workspace]["configurations"][
            "native" if _is_native(stage) else "forced"
        ]
        if configuration != expected_configuration:
            raise ValueError("stage planned recipe differs from its current bootstrap")
    vendor._retain_artifacts(info, saved, project, vendor._PropertyKind.ESP32_C6_MODE)
    _copy_layout(info, saved / "sdk-layout")
    # Retain actual SDK inspection commands as diagnostics; parser uses the
    # immutable full ELF directly rather than textual disassembly authority.
    for label, tool, options in (
        ("symbols", "nm", ["-C", "-S", "--defined-only"]),
        ("layout", "readelf", ["-W", "-S", "-l", "-s"]),
        ("disassembly", "objdump", ["-d", "-C", "-z"]),
    ):
        command = [str(tools[tool].path), *options, str(saved / "firmware.elf")]
        vendor._json(saved / (label + "-invocation.json"), {"argv": command})
        result = native._run(
            command,
            workspace,
            saved / (label + ".txt"),
            build=False,
            environment=context.environment,
        )
        if result.returncode != 0:
            raise ValueError("owned SDK inspection failed")
    record = RouteStage(
        stage,
        window.completed.returncode,
        saved,
        {},
        sources=staged,
        configuration=configuration,
        profile=profile,
        before=window.before,
        after=window.after,
        controlled_sources={name: staged[name] for name in (*changed, GENERIC)},
    )
    vendor._json(
        saved / "stage-bindings.json",
        {
            "name": stage,
            "sources": record.sources,
            "controlled_sources": record.controlled_sources,
            "configuration": configuration,
            "profile": profile,
            "before": window.before,
            "after": window.after,
        },
    )
    record.artifacts = _hash_files(saved)
    if context.bootstrap:
        _RUNTIME.setdefault(workspace, {}).update(tools=tools, roots=roots)
        _RUNTIME[workspace].setdefault("info", {})[
            "native" if _is_native(stage) else "forced"
        ] = info
    return record


def _bootstrap_profiles(root, workspace, saved, frozen):
    environment = selection._selection_environment(workspace)
    clients = vendor._client_tools(environment)
    launcher = saved / "launcher"
    launcher.mkdir()
    desired = vendor._observe_launcher(workspace, launcher, environment, clients)
    engine = vendor._prepare_bootstrap_engine(
        workspace, launcher, environment, clients, desired
    )
    _RUNTIME[workspace] = {
        "inputs": dict(frozen["inputs"]),
        "original_header": (workspace / GENERIC).read_bytes(),
        "tools": clients,
        "roots": (),
        "environment": environment,
        "engine": engine,
        "configurations": {},
        "profiles": {},
    }
    records = []
    for name in BOOTSTRAPS:
        directory = saved / name
        directory.mkdir()
        runtime = _RUNTIME[workspace]
        if records:
            before = _stage_profile(
                runtime["info"]["forced"],
                environment,
                runtime["tools"],
                runtime["roots"],
                workspace / ".build/fbuild/esp32c6",
            )
            _profile_equal(records[0].profile, before)
        context = _BuildContext(
            root,
            workspace,
            directory,
            environment,
            runtime["tools"],
            engine,
            bootstrap=True,
        )
        record = _compile_stage(context, name)
        key = "native" if _is_native(name) else "forced"
        runtime["configurations"][key] = record.configuration
        runtime["profiles"][key] = record.profile
        records.append(record)
    # Profiles are producer-independent SDK context; only the exact reviewed
    # global FORCE operand may differ in independently parsed planned recipes.
    selection._compatible_cell_profiles(records[1].profile, records[0].profile)
    _compatible_route_recipes(records[0].configuration, records[1].configuration)
    runtime = _RUNTIME[workspace]
    frozen = {
        **frozen,
        "sdk": vendor._tree_hashes(runtime["roots"]),
        "tools": {
            name: {
                "path": str(tool.path),
                "sha256": _sha(tool.path.read_bytes()),
                "version": tool.version,
            }
            for name, tool in runtime["tools"].items()
        },
        "environment": {
            key: _sha(value.encode()) for key, value in environment.items()
        },
        "provider": asdict(selection._verify_provider_cohort()),
        "profiles": runtime["profiles"],
    }
    return tuple(records), frozen


def _analyze_stage(stage):
    _verify_retained_files(stage.directory, stage.artifacts)
    original = dict(stage.artifacts)
    outputs = {"model-input.json", "analysis.json"}
    if outputs.intersection(original):
        raise ValueError("analysis outputs already exist")
    program = _program_from_owned_elf(
        (stage.directory / "firmware.elf").read_bytes(),
        stage.name,
        stage.directory / "sdk-layout",
    )
    analysis = _assess_program(stage.name, program)
    # Verify the old immutable universe again after model execution, BEFORE
    # appending the two exact code-owned output files.
    _verify_retained_files(stage.directory, original)
    vendor._json(
        stage.directory / "model-input.json",
        {"program": asdict(program), "premises": sorted(PREMISES)},
    )
    vendor._json(stage.directory / "analysis.json", asdict(analysis))
    appended = {name: _sha((stage.directory / name).read_bytes()) for name in outputs}
    stage.artifacts = {**original, **appended}
    _verify_retained_files(stage.directory, stage.artifacts)
    stage.analysis = analysis
    return analysis


def _validate_stage(stage, workspace=None):
    if stage.name not in (*STAGES, *BOOTSTRAPS) or stage.actual_returncode != 0:
        raise ValueError("wrong owned route stage/status")
    _verify_retained_files(stage.directory, stage.artifacts)
    bindings = json.loads((stage.directory / "stage-bindings.json").read_text())
    if bindings != json.loads(
        json.dumps(
            {
                "name": stage.name,
                "sources": stage.sources,
                "controlled_sources": stage.controlled_sources,
                "configuration": stage.configuration,
                "profile": stage.profile,
                "before": stage.before,
                "after": stage.after,
            },
            default=str,
        )
    ):
        raise ValueError("stage bindings were modified")
    if (
        not stage.controlled_sources
        or not {EXAMPLE, HOOK, GENERIC}.issubset(stage.controlled_sources)
        or any(
            stage.sources.get(name) != digest
            for name, digest in stage.controlled_sources.items()
        )
    ):
        raise ValueError("invalid controlled-copy subset of staged inputs")
    copy_root = stage.directory / "controlled-sources"
    actual_copies = {
        path.relative_to(copy_root).as_posix(): _sha(path.read_bytes())
        for path in copy_root.rglob("*")
        if path.is_file() and not path.is_symlink()
    }
    if actual_copies != stage.controlled_sources or any(
        path.is_symlink() for path in copy_root.rglob("*")
    ):
        raise ValueError("retained controlled source copy missing/changed")
    # Pure replay: the live helper writes diagnostics, so do not mutate an
    # already frozen artifact universe while verifying its original window.
    if stage.before != stage.after or any(
        record.get("pid") != record.get("health_pid")
        or record.get("pid") != record.get("image_pid")
        for record in (stage.before, stage.after)
    ):
        raise ValueError("retained same-engine window binding changed")
    _validate_profile(stage.profile["configuration"])
    if stage.name in STAGES:
        analysis = _assess_program(
            stage.name,
            _program_from_owned_elf(
                (stage.directory / "firmware.elf").read_bytes(),
                stage.name,
                stage.directory / "sdk-layout",
            ),
        )
        if analysis != stage.analysis:
            raise ValueError("retained model result changed")
        _validate_analysis(stage.name, analysis)


def _original_sources(workspace):
    names = {EXAMPLE, HOOK, GENERIC}
    names.update(
        path.relative_to(workspace).as_posix()
        for path in (workspace / "examples/AutoResearch").rglob("*.cpp")
    )
    result = {}
    for name in names:
        path = workspace / name
        if path.is_symlink() or not path.is_file():
            raise ValueError("unsafe original controlled source")
        result[name] = path.read_bytes()
    return result


def _execute_owned_attempt(root, workspace, saved, frozen):
    originals = _original_sources(workspace)
    ini = workspace / ".build/fbuild/esp32c6/platformio.ini"
    existed = ini.exists()
    if ini.is_symlink() or existed and not ini.is_file():
        raise ValueError("unsafe entry project configuration")
    if existed:
        originals[ini.relative_to(workspace).as_posix()] = ini.read_bytes()
    frozen = {
        **frozen,
        "configuration": {str(ini): _sha(ini.read_bytes()) if existed else "absent"},
    }
    records = []
    bootstraps = ()
    errors = []
    try:
        bootstraps, frozen = _bootstrap_profiles(root, workspace, saved, frozen)
        for name in STAGES:
            header = (
                _reverse_public_byte(originals[GENERIC])
                if name == "reversed-public-byte"
                else originals[GENERIC]
            )
            (workspace / GENERIC).write_bytes(header)
            directory = saved / name
            runtime = _RUNTIME.get(workspace, {})
            key = "native" if _is_native(name) else "forced"
            context = _BuildContext(
                root,
                workspace,
                directory,
                runtime.get("environment", {}),
                runtime.get("tools", {}),
                runtime.get("engine", {}),
                runtime.get("roots", ()),
                runtime.get("info", {}).get(key, {}),
                runtime.get("profiles", {}).get(key, {}),
            )
            stage = _compile_stage(context, stage=name)
            analysis = _analyze_stage(stage)
            if hasattr(stage, "analysis"):
                stage.analysis = analysis
            records.append(stage)
            _validate_stage(stage)
    finally:
        pending = sys.exc_info()[1]
        errors.extend(native._restore_sources(workspace, originals))
        try:
            if not existed and ini.exists():
                ini.rename(saved / "created-project-platformio.ini")
            _verify_final_dependencies(root, workspace, frozen)
        except (OSError, ValueError, KeyError, TypeError) as error:
            errors.append(str(error))
        vendor._json(
            saved / "restoration.json",
            {
                "errors": errors,
                "original_error": str(pending) if pending else None,
                "restored": not errors,
            },
        )
        if isinstance(pending, KeyboardInterrupt):
            raise pending
        if errors:
            raise ValueError(
                "restoration/cleanup failed: "
                + str(errors)
                + ("; original: " + str(pending) if pending else "")
            ) from pending
    if (
        len(records) != 4
        or tuple(stage.name for stage in records) != STAGES
        or len(bootstraps) != 2
        or tuple(stage.name for stage in bootstraps) != BOOTSTRAPS
    ):
        raise ValueError("incomplete owned route experiment")
    for stage in (*bootstraps, *records):
        _validate_stage(stage)
    proof = RouteProof(
        root.resolve(),
        workspace.resolve(),
        saved.resolve(),
        frozen["inputs"],
        tuple(bootstraps),
        tuple(records),
        frozen,
    )
    _OWNERS[id(proof)] = (
        proof,
        root.resolve(),
        workspace.resolve(),
        saved.resolve(),
        _proof_seal(proof),
    )
    return _publish_proof(proof)


def _proof_seal(proof):
    return _sha(json.dumps(asdict(proof), sort_keys=True, default=str).encode())


def _publish_proof(proof):
    validate_owned_route_proof(proof.root, proof)
    vendor._json(proof.directory / "proof.json", asdict(proof))
    return proof


def validate_owned_route_proof(root, proof):
    if not isinstance(proof, RouteProof):
        raise ValueError("external route receipts cannot authenticate an owned build")
    owner = _OWNERS.get(id(proof))
    if (
        owner is None
        or owner[0] is not proof
        or root.resolve() != owner[1]
        or proof.root != owner[1]
        or proof.workspace != owner[2]
        or proof.directory != owner[3]
        or proof.inputs != proof.frozen.get("inputs")
    ):
        raise ValueError("foreign/modified owned route proof identity")
    if owner[4] != _proof_seal(proof):
        raise ValueError("modified owned route binding metadata")
    if (
        tuple(stage.name for stage in proof.stages) != STAGES
        or tuple(stage.name for stage in proof.bootstraps) != BOOTSTRAPS
        or proof.premises != PREMISES
        or not proof.factory_provenance
        or any(
            (
                proof.device_proven,
                proof.runtime_proven,
                proof.delay_qualified,
                proof.bin_mapping_qualified,
                proof.startup_proven,
                proof.full_finding_qualified,
                proof.complete_executed_argv,
            )
        )
    ):
        raise ValueError("invalid route proof scope/sequence")
    _verify_final_dependencies(root, proof.workspace, proof.frozen)
    for stage in (*proof.bootstraps, *proof.stages):
        if (
            stage.directory.parent.resolve() != proof.directory
            or stage.directory.name != stage.name
        ):
            raise ValueError("foreign retained route stage ownership")
        _verify_retained_files(stage.directory, stage.artifacts)
        _validate_stage(stage)


def run_c6_route_proof(root):
    # This is a Linux candidate-cohort proof, not a global dependency floor.
    root = Path(root).absolute()
    if not (root / "CLAUDE.md").is_file() or not (root / GENERIC).is_file():
        raise ValueError("missing fixed route checkout")
    provider = selection._verify_provider_cohort()
    inputs = _freeze_inputs(root)
    workspace, _ = native._snapshot(
        root, selection._profile_spec(selection._SelectionProfile.C6).snapshot_kind
    )
    native._verify_inputs(workspace, inputs)
    saved = root / ".build/spi-esp32-c6-route-proof" / workspace.name
    if saved.exists():
        raise ValueError("owned attempt output already exists")
    saved.mkdir(parents=True)
    frozen = {"inputs": inputs, "provider": asdict(provider)}
    vendor._json(saved / "input-freeze.json", frozen)
    return _execute_owned_attempt(root, workspace, saved, frozen)
