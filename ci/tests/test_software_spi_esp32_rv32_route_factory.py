"""Closed route-factory contracts; orchestration spies are NOT SDK receipts.

Actual acceptance requires the separately opt-in fresh six-build attempt. These
unit fixtures cannot authenticate a compiler, installed SDK, or device.
"""

import hashlib
import importlib
import inspect
import json
import os
from dataclasses import replace
from pathlib import Path
from types import SimpleNamespace

import pytest


ROOT = Path(__file__).resolve().parents[2]
EXAMPLE = "examples/AutoResearch/AutoResearch.ino"
HOOK = "examples/AutoResearch/AutoResearchStartupHook.cpp"
GENERIC = "src/platforms/shared/spi_bitbang/generic_software_spi.h"
STAGES = ("forced-current", "reversed-public-byte", "forced-restored", "native-inverse")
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


def _module():
    return importlib.import_module("ci.software_spi_esp32_rv32_route_runner")


def _sha(payload):
    return hashlib.sha256(payload).hexdigest()


def test_rv32_route_factory_has_only_closed_root_entry_and_current_profile_bootstraps():
    module = _module()
    assert tuple(inspect.signature(module.run_c6_route_proof).parameters) == ("root",)
    assert module.STAGES == STAGES
    assert module.BOOTSTRAPS == ("discover-forced-profile", "discover-native-profile")
    assert module.PREMISES == PREMISES
    assert module.COMPLETE_EXECUTED_ARGV is False


@pytest.mark.parametrize(
    "extra", ["capture", "command", "board", "validator", "receipt"]
)
def test_rv32_route_factory_rejects_external_inputs_before_build(tmp_path, extra):
    module = _module()
    with pytest.raises(TypeError):
        module.run_c6_route_proof(tmp_path, **{extra: {"status": "PASS"}})


def test_rv32_route_factory_missing_checkout_has_no_snapshot_or_publication(
    tmp_path, monkeypatch
):
    module = _module()
    touched = []
    monkeypatch.setattr(module.native, "_snapshot", lambda *args: touched.append(args))
    with pytest.raises(ValueError):
        module.run_c6_route_proof(tmp_path)
    assert touched == []
    assert list(tmp_path.iterdir()) == []


@pytest.mark.parametrize("stage", STAGES)
def test_rv32_route_factory_owned_tus_have_ungated_literal_profile_and_real_body(stage):
    module = _module()
    sources = module._producer_sources(stage)
    assert set(sources) == {EXAMPLE, HOOK}
    forced = stage != "native-inverse"
    for path, raw in sources.items():
        assert isinstance(raw, bytes)
        text = raw.decode()
        assert '#include "FastLED.h"' in text or "#include <FastLED.h>" in text
        assert "FASTLED_FORCE_SOFTWARE_PINS" in text
        assert "FASTLED_NO_PINMAP" in text
        assert "route-profile-force-literal" in text
        assert "route-profile-no-pinmap-absent" in text
        assert (
            "route-profile-force-absent" in text
            if not forced
            else "FASTLED_FORCE_SOFTWARE_PINS == 0" in text
        )
        # Profile guards cannot be hidden behind selection-assert scope gates.
        assert "ASSERT_SCOPE" not in text
        assert "#define FASTLED_FORCE_SOFTWARE_PINS" not in text
        if path == EXAMPLE:
            assert "GenericSoftwareSPIOutput<2, 3, 4" in text
            assert all(
                name in text
                for name in (
                    "merge_route_init",
                    "merge_route_bit",
                    "merge_route_byte",
                    "merge_route_toggle",
                )
            )
        else:
            assert text.index("FastLED.h") < text.index("merge_route_cpp_bit")


def test_rv32_route_factory_source_control_changes_only_public_eight_bit_indices():
    module = _module()
    original = (ROOT / GENERIC).read_bytes()
    mutant = module._reverse_public_byte(original)
    assert mutant != original
    assert module._restore_public_byte(mutant) == original
    prefix = b"static void writeByte(u8 b) FL_NO_EXCEPT {"
    start = original.index(prefix)
    finish = original.index(b"\n\t}", start) + len(b"\n\t}")
    after_start = mutant.index(prefix)
    after_finish = mutant.index(b"\n\t}", after_start) + len(b"\n\t}")
    assert original[:start] == mutant[:after_start]
    assert original[finish:] == mutant[after_finish:]
    assert [f"writeBit<{i}>(b);".encode() for i in range(8)] == [
        line.strip() for line in mutant[after_start:after_finish].splitlines()[1:-1]
    ]


@pytest.mark.parametrize("stage", STAGES)
def test_rv32_route_factory_global_recipe_closed_presence_and_numeric_cell(stage):
    module = _module()
    flags = module._stage_defines(stage)
    assert "-DFASTLED_NO_PINMAP=0" not in flags
    assert "-DFASTLED_NO_PINMAP=1" not in flags
    assert ("-DFASTLED_FORCE_SOFTWARE_PINS=0" in flags) == (stage != "native-inverse")
    module._validate_recipe(stage, flags)
    wrong = list(flags) + ["-DFASTLED_NO_PINMAP=0"]
    with pytest.raises(ValueError):
        module._validate_recipe(stage, wrong)
    if stage != "native-inverse":
        with pytest.raises(ValueError):
            module._validate_recipe(
                stage,
                [
                    flag.replace(
                        "FASTLED_FORCE_SOFTWARE_PINS=0", "FASTLED_FORCE_SOFTWARE_PINS=1"
                    )
                    for flag in flags
                ],
            )


@pytest.mark.parametrize(
    "bad",
    [
        "-UFASTLED_FORCE_SOFTWARE_PINS",
        "-Wp,-DFASTLED_FORCE_SOFTWARE_PINS=1",
        "-DFASTLED_FORCE_SOFTWARE_PINS(x)=0",
        "-DFASTLED_FORCE_SOFTWARE_PINS=0",
    ],
)
def test_rv32_route_factory_recipe_rejects_override_and_duplicate_forms(bad):
    module = _module()
    with pytest.raises(ValueError):
        module._validate_recipe(
            "forced-current", [*module._stage_defines("forced-current"), bad]
        )


def _files(tmp_path):
    """Synthetic retained objects, explicitly NOT compiler output."""
    saved = tmp_path / "attempt" / "forced-current"
    saved.mkdir(parents=True)
    records = {}
    for name in (
        "firmware.elf",
        "build.log",
        "build-info.json",
        "actual-platformio.ini",
        "compile_commands.raw.json",
        "model-input.json",
        "sources/producer.ino",
        "sources/StartupHook.cpp",
    ):
        path = saved / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(("SYNTHETIC not SDK: " + name).encode())
        records[name] = _sha(path.read_bytes())
    return saved, records


@pytest.mark.parametrize(
    "change",
    [
        "missing",
        "extra",
        "stale-elf",
        "log",
        "config",
        "producer",
        "model-input",
        "foreign-owner",
    ],
)
def test_rv32_route_factory_revalidates_every_retained_byte_and_exact_universe(
    tmp_path, change
):
    module = _module()
    saved, records = _files(tmp_path)
    module._verify_retained_files(saved, records)
    if change == "missing":
        records = {**records, "missing.file": "0" * 64}
    elif change == "extra":
        (saved / "unexpected.file").write_bytes(b"extra")
    elif change == "foreign-owner":
        outside = tmp_path / "outside"
        outside.write_bytes(b"outside")
        (saved / "escape").symlink_to(outside)
    else:
        names = {
            "stale-elf": "firmware.elf",
            "log": "build.log",
            "config": "actual-platformio.ini",
            "producer": "sources/producer.ino",
            "model-input": "model-input.json",
        }
        (saved / names[change]).write_bytes(b"changed")
    with pytest.raises(ValueError):
        module._verify_retained_files(saved, records)


def test_rv32_route_factory_retained_hash_paths_cannot_escape_attempt(tmp_path):
    module = _module()
    saved, records = _files(tmp_path)
    with pytest.raises(ValueError):
        module._verify_retained_files(saved, {**records, "../outside": "0" * 64})


def test_rv32_route_factory_actual_parser_is_required_not_selected_json(monkeypatch):
    module = _module()
    observed = []

    def parse(image, **kwargs):
        observed.append((image, kwargs))
        raise ValueError("structural parser sentinel")

    monkeypatch.setattr(module.elf, "extract_elf_objects", parse)
    with pytest.raises(ValueError, match="structural parser sentinel"):
        module._program_from_owned_elf(
            b"actual retained ELF bytes", "forced-current", Path("sdk")
        )
    assert observed[0][0] == b"actual retained ELF bytes"
    assert observed[0][1]["required_symbols"] == module._required_symbols(
        "forced-current"
    )
    assert observed[0][1]["sdk_layout_directory"] == Path("sdk")


@pytest.mark.parametrize(
    "bad", [{"factory_admission": True}, {"scope": "PASS", "paths": []}, "capture.json"]
)
def test_rv32_route_factory_never_admits_serialized_or_caller_selected_capture(bad):
    module = _module()
    with pytest.raises((TypeError, ValueError)):
        module.validate_owned_route_proof(ROOT, bad)


def test_rv32_route_factory_facade_invokes_closed_factory(monkeypatch):
    from ci import software_spi_audit as audit

    module = _module()
    token = object()
    observed = []
    monkeypatch.setattr(
        module, "run_c6_route_proof", lambda root: observed.append(root) or token
    )
    assert audit._run_esp32_c6_route_proof(ROOT) is token
    assert observed == [ROOT]


def test_rv32_route_factory_partial_receipt_cannot_clear_required_finding_groups():
    from ci import software_spi_audit as audit

    finding = next(row for row in audit.REQUIRED_FINDINGS if row["issue"] == 5067)
    claims = [
        {
            "finding": finding["id"],
            "configuration": value,
            "scope": "owned-c6-conditional-route",
            "status": "PASS",
        }
        for value in finding["required_configurations"]
    ]
    errors = audit.check_evidence([finding], claims, audit._current_sources(audit.ROOT))
    assert any("external" in error for error in errors)
    assert all(
        any(f"/{value}: unresolved" in error for error in errors)
        for value in finding["required_configurations"]
    )


@pytest.mark.skipif(
    os.environ.get("FASTLED_RUN_C6_ROUTE_PROOF") != "1",
    reason="root-owned fresh six-build SDK attempt only",
)
def test_rv32_route_factory_real_current_reverse_restored_native_acceptance():
    module = _module()
    proof = module.run_c6_route_proof(ROOT)
    module.validate_owned_route_proof(ROOT, proof)
    assert tuple(stage.name for stage in proof.stages) == STAGES
    assert len(proof.bootstraps) == 2
    assert all(
        stage.actual_returncode == 0 for stage in (*proof.bootstraps, *proof.stages)
    )
    assert proof.stages[1].analysis.byte_counterexamples == tuple(
        value for value in range(256) if int(f"{value:08b}"[::-1], 2) != value
    )
    assert len(proof.stages[1].analysis.byte_counterexamples) == 240
    assert proof.stages[3].analysis.native_properties_pass
    assert proof.stages[3].analysis.forced_route_counterexample
    assert proof.factory_provenance is True
    assert proof.premises == PREMISES
    assert not any(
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


@pytest.mark.parametrize("kind", ["forced", "native"])
def test_rv32_route_factory_analysis_uses_actual_byte_models_and_exact_scope(kind):
    module = _module()
    if kind == "forced":
        from ci.tests.test_software_spi_esp32_rv32_route import _program

        program = _program()
        stage = "forced-current"
    else:
        from ci.tests.test_software_spi_esp32_rv32_native import _program

        program = _program()
        stage = "native-inverse"
    analysis = module._assess_program(stage, program)
    assert analysis.execution_errors == ()
    assert analysis.premises == PREMISES
    assert analysis.setup_reached
    assert analysis.leaf_coverage == frozenset(
        ("init", "bit0", "bit1", "cpp-bit0", "cpp-bit1", "byte-all256", "toggle")
    )
    assert analysis.native_properties_pass == (kind == "native")
    assert analysis.forced_route_counterexample == (kind == "native")
    assert not analysis.runtime_proven


def _attempt(tmp_path, monkeypatch, *, fail=None, final_tamper=False):
    """Exercise real orchestration with fake external observations only.

    The unit return is not a positive SDK proof. All fbuild/SDK observations
    are explicitly replaced; real opt-in admission remains mandatory.
    """
    module = _module()
    root, workspace, saved = (
        tmp_path / name for name in ("root", "workspace", "saved")
    )
    root.mkdir()
    workspace.mkdir()
    saved.mkdir()
    original = {
        EXAMPLE: b"original ino",
        HOOK: b"original hook",
        GENERIC: (ROOT / GENERIC).read_bytes(),
        ".build/fbuild/esp32c6/platformio.ini": b"original project flags",
    }
    for relative, raw in original.items():
        path = workspace / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(raw)
    events = []
    stages = []
    frozen = {
        "inputs": {name: _sha(raw) for name, raw in original.items()},
        "sdk": {"SYNTHETIC SDK": "1" * 64},
        "tools": {"SYNTHETIC compiler": "2" * 64},
        "environment": {"FBUILD_SELF_EVICTION_SECS": "900"},
        "provider": {"SYNTHETIC pinned cohort": "3" * 64},
    }

    def discover(*args):
        events.append("bootstrap")
        records = []
        for name in module.BOOTSTRAPS:
            directory = saved / name
            directory.mkdir()
            artifact = directory / "firmware.elf"
            artifact.write_bytes(b"SYNTHETIC not SDK bootstrap")
            records.append(
                SimpleNamespace(
                    name=name,
                    actual_returncode=0,
                    directory=directory,
                    artifacts={"firmware.elf": _sha(artifact.read_bytes())},
                )
            )
        return tuple(records), frozen

    def compile_stage(*args, **kwargs):
        name = kwargs.get("stage")
        if name is None:
            name = next(
                value for value in args if isinstance(value, str) and value in STAGES
            )
        events.append("compile:" + name)
        if fail == name:
            raise ValueError("synthetic build failure")
        if fail == "interrupt" and name == STAGES[1]:
            raise KeyboardInterrupt()
        artifact = saved / name / "firmware.elf"
        artifact.parent.mkdir()
        artifact.write_bytes(("SYNTHETIC not SDK " + name).encode())
        record = SimpleNamespace(
            name=name,
            actual_returncode=0,
            artifacts={"firmware.elf": _sha(artifact.read_bytes())},
            directory=artifact.parent,
        )
        stages.append(record)
        return record

    def validate_stage(stage, *args):
        events.append("validate:" + stage.name)
        assert (
            _sha((stage.directory / "firmware.elf").read_bytes())
            == stage.artifacts["firmware.elf"]
        ), "retained stage tampered"

    def final(*args):
        events.append("final-dependencies")
        for name, raw in original.items():
            if (workspace / name).read_bytes() != raw:
                raise ValueError("restored source hash mismatch")
        if fail == "dependencies":
            raise ValueError("final SDK/tool/env drift")
        if final_tamper:
            (stages[0].directory / "firmware.elf").write_bytes(b"changed after cleanup")

    def publish(*args):
        events.append("publish")
        return args[0]

    monkeypatch.setattr(module, "_bootstrap_profiles", discover)
    monkeypatch.setattr(module, "_compile_stage", compile_stage)
    monkeypatch.setattr(module, "_validate_stage", validate_stage)
    monkeypatch.setattr(
        module, "_analyze_stage", lambda *args: SimpleNamespace(premises=PREMISES)
    )
    monkeypatch.setattr(module, "_verify_final_dependencies", final)
    monkeypatch.setattr(module, "_publish_proof", publish)
    return module, root, workspace, saved, original, frozen, events


def test_rv32_route_factory_actual_attempt_runs_both_bootstraps_and_four_fixed_stages(
    tmp_path, monkeypatch
):
    module, root, workspace, saved, original, frozen, events = _attempt(
        tmp_path, monkeypatch
    )
    module._execute_owned_attempt(root, workspace, saved, frozen)
    assert [event for event in events if event.startswith("compile:")] == [
        "compile:" + stage for stage in STAGES
    ]
    assert events.count("bootstrap") == 1
    assert events[-1] == "publish"
    final_index = events.index("final-dependencies")
    assert events[final_index + 1 : -1] == [
        "validate:" + stage for stage in (*module.BOOTSTRAPS, *STAGES)
    ]
    for name, raw in original.items():
        assert (workspace / name).read_bytes() == raw


@pytest.mark.parametrize("failure", [*STAGES, "dependencies", "interrupt"])
def test_rv32_route_factory_failure_and_interrupt_restore_every_entry_input_without_publication(
    tmp_path, monkeypatch, failure
):
    module, root, workspace, saved, original, frozen, events = _attempt(
        tmp_path, monkeypatch, fail=failure
    )
    with pytest.raises(KeyboardInterrupt if failure == "interrupt" else ValueError):
        module._execute_owned_attempt(root, workspace, saved, frozen)
    assert "publish" not in events
    for name, raw in original.items():
        assert (workspace / name).read_bytes() == raw


def test_rv32_route_factory_reassesses_earliest_artifact_after_final_dependencies(
    tmp_path, monkeypatch
):
    module, root, workspace, saved, _, frozen, events = _attempt(
        tmp_path, monkeypatch, final_tamper=True
    )
    with pytest.raises((ValueError, AssertionError), match="tamper|changed|retained"):
        module._execute_owned_attempt(root, workspace, saved, frozen)
    assert "publish" not in events


def test_rv32_route_factory_provider_guard_precedes_snapshot_and_any_build(
    tmp_path, monkeypatch
):
    module = _module()
    events = []

    def reject():
        events.append("provider")
        raise ValueError("foreign provider cohort")

    monkeypatch.setattr(module.selection, "_verify_provider_cohort", reject)
    monkeypatch.setattr(
        module.native, "_snapshot", lambda *args: events.append("snapshot")
    )
    monkeypatch.setattr(
        module.native, "_run", lambda *args, **kwargs: events.append("process")
    )
    with pytest.raises(ValueError):
        module.run_c6_route_proof(ROOT)
    assert events == ["provider"]


@pytest.mark.parametrize(
    "field", ["inputs", "sdk", "tools", "environment", "provider", "configuration"]
)
def test_rv32_route_factory_final_dependency_observation_must_equal_current_freeze(
    tmp_path, monkeypatch, field
):
    module = _module()
    frozen = {
        name: {"SYNTHETIC " + name: "1" * 64}
        for name in (
            "inputs",
            "sdk",
            "tools",
            "environment",
            "provider",
            "configuration",
        )
    }
    monkeypatch.setattr(module, "_observe_final_dependencies", lambda *args: frozen)
    module._verify_final_dependencies(tmp_path, tmp_path, frozen)
    observed = {**frozen, field: {"changed": "2" * 64}}
    monkeypatch.setattr(module, "_observe_final_dependencies", lambda *args: observed)
    with pytest.raises(ValueError):
        module._verify_final_dependencies(tmp_path, tmp_path, frozen)


@pytest.mark.parametrize(
    "field", ["inputs", "sdk", "tools", "environment", "provider", "configuration"]
)
def test_rv32_route_factory_empty_or_missing_freeze_never_qualifies(
    tmp_path, monkeypatch, field
):
    module = _module()
    frozen = {
        name: {"SYNTHETIC " + name: "1" * 64}
        for name in (
            "inputs",
            "sdk",
            "tools",
            "environment",
            "provider",
            "configuration",
        )
    }
    frozen[field] = {}
    monkeypatch.setattr(module, "_observe_final_dependencies", lambda *args: frozen)
    with pytest.raises(ValueError):
        module._verify_final_dependencies(tmp_path, tmp_path, frozen)


def _window(tmp_path, monkeypatch, *, failure=None, foreign=False):
    module = _module()
    events = []
    workspace, saved = tmp_path / "workspace", tmp_path / "saved"
    workspace.mkdir()
    saved.mkdir()
    context = SimpleNamespace(
        workspace=workspace,
        saved=saved,
        environment={"FBUILD_SELF_EVICTION_SECS": "900"},
        tools={"compiler": "SYNTHETIC"},
        engine_profile={
            "image_sha256": "1" * 64,
            "startup_environment": {"idle": "900"},
        },
    )

    def ensure(*args):
        events.append("ensure")
        if foreign:
            raise ValueError("foreign live startup environment")

    def identity(*args):
        label = args[2]
        events.append(label)
        if label == "build-after" and failure == "after":
            raise ValueError("after engine identity failure")
        return {"pid": 9, "process_start_ticks": 99, "image_sha256": "1" * 64}

    def run(argv, cwd, log, **kwargs):
        events.append("compile")
        assert cwd == workspace
        assert argv[:4] == ["bash", "compile", "esp32c6", "--examples"]
        assert "AutoResearch" in argv
        assert "FASTLED_FORCE_SOFTWARE_PINS=0" in argv[
            argv.index("--defines") + 1
        ].split(",")
        assert kwargs["environment"] == context.environment
        if failure == "timeout":
            raise ValueError("actual process timeout")
        if failure == "interrupt":
            raise KeyboardInterrupt()
        return SimpleNamespace(returncode=0, stdout="SYNTHETIC bound submit")

    monkeypatch.setattr(module.vendor, "_ensure_stage_engine", ensure)
    monkeypatch.setattr(module.vendor, "_daemon_identity", identity)
    monkeypatch.setattr(
        module.vendor,
        "_verify_engine_profile",
        lambda *args: events.append("verify-before"),
    )
    monkeypatch.setattr(
        module.vendor,
        "_verify_serving_engine",
        lambda *args: events.append("verify-after"),
    )
    monkeypatch.setattr(module.native, "_run", run)
    monkeypatch.setattr(
        module.selection,
        "_verify_submission_route",
        lambda *args: events.append("submission-route"),
    )
    return module, context, events


def test_rv32_route_factory_actual_compile_window_is_immediate_and_fixed_command(
    tmp_path, monkeypatch
):
    module, context, events = _window(tmp_path, monkeypatch)
    result = module._compile_window(context, "forced-current")
    assert result.completed.returncode == 0
    assert events == [
        "ensure",
        "build-before",
        "verify-before",
        "compile",
        "build-after",
        "verify-after",
        "submission-route",
    ]


@pytest.mark.parametrize("failure", ["timeout", "interrupt", "after"])
def test_rv32_route_factory_compile_window_after_observation_even_on_exception(
    tmp_path, monkeypatch, failure
):
    module, context, events = _window(tmp_path, monkeypatch, failure=failure)
    with pytest.raises(KeyboardInterrupt if failure == "interrupt" else ValueError):
        module._compile_window(context, "forced-current")
    assert events.index("build-after") == events.index("compile") + 1
    assert "submission-route" not in events


def test_rv32_route_factory_foreign_live_engine_is_rejected_before_compile(
    tmp_path, monkeypatch
):
    module, context, events = _window(tmp_path, monkeypatch, foreign=True)
    with pytest.raises(ValueError, match="foreign"):
        module._compile_window(context, "forced-current")
    assert events == ["ensure"]


def test_rv32_route_factory_cleanup_error_blocks_publication_even_after_all_stages(
    tmp_path, monkeypatch
):
    module, root, workspace, saved, _, frozen, events = _attempt(tmp_path, monkeypatch)
    monkeypatch.setattr(
        module.native, "_restore_sources", lambda *args: ["synthetic cleanup failure"]
    )
    with pytest.raises(ValueError, match="restor|cleanup"):
        module._execute_owned_attempt(root, workspace, saved, frozen)
    assert "publish" not in events


@pytest.mark.parametrize(
    "field,value",
    [
        ("premises", frozenset()),
        ("execution_errors", ("unknown-opcode",)),
        ("byte_counterexamples", tuple(range(240))),
        ("byte_counterexamples", tuple()),
        ("setup_reached", False),
        ("runtime_proven", True),
    ],
)
def test_rv32_route_factory_analysis_cannot_relabel_unknown_or_incomplete_countercontrol(
    field, value
):
    module = _module()
    expected = tuple(
        value for value in range(256) if int(f"{value:08b}"[::-1], 2) != value
    )
    analysis = SimpleNamespace(
        stage="reversed-public-byte",
        premises=PREMISES,
        execution_errors=(),
        byte_counterexamples=expected,
        setup_reached=True,
        leaf_coverage=frozenset(
            ("init", "bit0", "bit1", "cpp-bit0", "cpp-bit1", "byte-all256", "toggle")
        ),
        native_properties_pass=False,
        forced_route_counterexample=False,
        runtime_proven=False,
    )
    module._validate_analysis("reversed-public-byte", analysis)
    setattr(analysis, field, value)
    with pytest.raises(ValueError):
        module._validate_analysis("reversed-public-byte", analysis)


def test_rv32_route_factory_native_result_cannot_be_relabelled_as_forced_success():
    module = _module()
    from ci.tests.test_software_spi_esp32_rv32_native import _program

    analysis = module._assess_program("native-inverse", _program())
    with pytest.raises(ValueError):
        module._validate_analysis("forced-current", analysis)


def _parsed_fixture(kind):
    """Conditional parser-output UNIT data, never authenticated build evidence."""
    import json

    from ci.software_spi_esp32_rv32_elf import ElfObject, ElfObjects

    name = "route" if kind == "forced" else "native"
    path = (
        ROOT / f"ci/fixtures/software_spi_audit/esp32_c6_rv32_{name}_selected_v1.json"
    )
    capture = json.loads(path.read_text())
    return ElfObjects(
        {
            item["raw_name"]: ElfObject(
                item["raw_name"],
                item["address"],
                item["size"],
                item["section_index"],
                item["binding"],
                item["type"],
                None if item["bytes_hex"] is None else bytes.fromhex(item["bytes_hex"]),
            )
            for item in capture["selected_symbols"]
        },
        capture["source_elf_sha256"],
    )


@pytest.mark.parametrize("kind", ["forced", "native"])
@pytest.mark.parametrize(
    "change",
    [
        "kind",
        "binding",
        "zero-size",
        "truncated",
        "missing-code",
        "missing-bss",
        "missing-export",
        "extra-conflicting-owner",
    ],
)
def test_rv32_route_factory_program_builder_checks_owned_parser_objects(
    tmp_path, monkeypatch, kind, change
):
    module = _module()
    parsed = _parsed_fixture(kind)
    stage = "forced-current" if kind == "forced" else "native-inverse"
    monkeypatch.setattr(
        module.elf, "extract_elf_objects", lambda *args, **kwargs: parsed
    )
    # This good UNIT control establishes object schema before corruption.
    program = module._program_from_owned_elf(
        b"synthetic unit ELF placeholder", stage, tmp_path
    )
    assert program.code and program.data
    objects = dict(parsed.objects)
    target = "merge_route_bit"
    obj = objects[target]
    if change == "kind":
        objects[target] = replace(obj, kind=1)
    elif change == "binding":
        objects[target] = replace(obj, binding=2)
    elif change == "zero-size":
        objects[target] = replace(obj, size=0, data=b"")
    elif change == "truncated":
        objects[target] = replace(obj, data=obj.data[:-1])
    elif change == "missing-code":
        del objects[target]
    elif change == "missing-bss":
        del objects["merge_export_sink"]
    elif change == "missing-export":
        del objects["merge_sdk_clear"]
    else:
        objects["unowned_partial_alias"] = replace(
            obj,
            raw_name="unowned_partial_alias",
            address=obj.address + 2,
            size=2,
            data=obj.data[2:4],
        )
    malformed = replace(parsed, objects=objects)
    monkeypatch.setattr(
        module.elf, "extract_elf_objects", lambda *args, **kwargs: malformed
    )
    with pytest.raises(ValueError):
        module._program_from_owned_elf(
            b"synthetic unit ELF placeholder", stage, tmp_path
        )


@pytest.mark.parametrize("kind", ["forced", "native"])
def test_rv32_route_factory_real_assessor_executes_setup_and_every_typed_leaf_input(
    monkeypatch, kind
):
    module = _module()
    if kind == "forced":
        from ci.tests.test_software_spi_esp32_rv32_route import _program

        stage = "forced-current"
    else:
        from ci.tests.test_software_spi_esp32_rv32_native import _program

        stage = "native-inverse"
    program = _program()
    actual = module.model.execute_slice
    calls = []
    native_contrast = []
    bit = next(
        item.address for item in program.code if item.symbol == "merge_route_bit"
    )

    def observe(program, entry, *args, **kwargs):
        calls.append((program, entry, args, kwargs))
        result = actual(program, entry, *args, **kwargs)
        argument = kwargs.get("argument", args[0] if args else None)
        if kind == "native" and entry == bit and argument == 0:
            assert (
                not result.authentication_errors
                and not result.decode_errors
                and not result.execution_errors
            )
            assert result.paths
            assert not module.model.assess_native_bit(result, 0).errors
            assert module.model.assess_portable_bit(result, 0).errors
            native_contrast.append(True)
        return result

    monkeypatch.setattr(module.model, "execute_slice", observe)
    analysis = module._assess_program(stage, program)
    assert not analysis.execution_errors
    if kind == "native":
        assert native_contrast
    entries = {item.symbol: item.address for item in program.code}
    assert entries.get("setup", entries.get("_Z5setupv")) in [call[1] for call in calls]
    for name in (
        "merge_route_init",
        "merge_route_bit",
        "merge_route_cpp_bit",
        "merge_route_byte",
        "merge_route_toggle",
    ):
        assert entries[name] in [call[1] for call in calls]
    byte_calls = [call for call in calls if call[1] == entries["merge_route_byte"]]
    values = []
    for _, _, args, kwargs in byte_calls:
        values.append(kwargs.get("argument", args[0] if args else None))
    assert set(values) == set(range(256))
    for name in ("merge_route_bit", "merge_route_cpp_bit"):
        values = []
        for _, entry, args, kwargs in calls:
            if entry == entries[name]:
                values.append(kwargs.get("argument", args[0] if args else None))
        assert {0, 1} <= set(values)


@pytest.mark.parametrize(
    "change",
    [
        "missing-path",
        "extra-path",
        "decode-error",
        "missing-premise",
        "wrong-byte-trace",
    ],
)
def test_rv32_route_factory_actual_analysis_rejects_unresolved_or_wrong_executed_outcomes(
    monkeypatch, change
):
    module = _module()
    from ci.tests.test_software_spi_esp32_rv32_route import _program

    program = _program()
    actual = module.model.execute_slice
    byte = next(
        item.address for item in program.code if item.symbol == "merge_route_byte"
    )

    def corrupt(program, entry, *args, **kwargs):
        result = actual(program, entry, *args, **kwargs)
        if entry != byte:
            return result
        if change == "missing-path":
            result.paths.clear()
        elif change == "extra-path":
            result.paths.append(result.paths[0])
        elif change == "decode-error":
            result.decode_errors.append("unsupported")
        elif change == "missing-premise":
            result.assumptions = ()
        else:
            result.paths[0] = replace(result.paths[0], events=())
        return result

    monkeypatch.setattr(module.model, "execute_slice", corrupt)
    with pytest.raises(ValueError):
        module._assess_program("forced-current", program)


def test_rv32_route_factory_preserves_original_and_cleanup_failures(
    tmp_path, monkeypatch
):
    module, root, workspace, saved, _, frozen, events = _attempt(
        tmp_path, monkeypatch, fail=STAGES[0]
    )
    monkeypatch.setattr(
        module.native, "_restore_sources", lambda *args: ["synthetic cleanup failure"]
    )
    with pytest.raises(ValueError) as error:
        module._execute_owned_attempt(root, workspace, saved, frozen)
    assert "synthetic build failure" in str(error.value)
    assert "synthetic cleanup failure" in str(error.value)
    assert "publish" not in events


@pytest.mark.parametrize(
    "error_kind", ["bootstrap", "setup-analysis", "bootstrap-interrupt"]
)
def test_rv32_route_factory_early_failures_restore_inputs_before_certification(
    tmp_path, monkeypatch, error_kind
):
    module, root, workspace, saved, original, frozen, events = _attempt(
        tmp_path, monkeypatch
    )

    def fail(*args):
        (workspace / EXAMPLE).write_bytes(b"temporarily controlled")
        if error_kind == "bootstrap-interrupt":
            raise KeyboardInterrupt()
        raise ValueError("synthetic " + error_kind)

    monkeypatch.setattr(
        module,
        "_bootstrap_profiles"
        if error_kind.startswith("bootstrap")
        else "_analyze_stage",
        fail,
    )
    with pytest.raises(
        KeyboardInterrupt if error_kind == "bootstrap-interrupt" else ValueError
    ):
        module._execute_owned_attempt(root, workspace, saved, frozen)
    for name, raw in original.items():
        assert (workspace / name).read_bytes() == raw
    assert "publish" not in events


def test_rv32_route_factory_bootstrap_artifacts_are_revalidated_after_final_dependencies(
    tmp_path, monkeypatch
):
    module, root, workspace, saved, _, frozen, events = _attempt(tmp_path, monkeypatch)
    bootstraps = []

    def bootstrap(*args):
        for name in module.BOOTSTRAPS:
            directory = saved / name
            directory.mkdir()
            path = directory / "firmware.elf"
            path.write_bytes(b"SYNTHETIC bootstrap")
            bootstraps.append(
                SimpleNamespace(
                    name=name,
                    actual_returncode=0,
                    directory=directory,
                    artifacts={"firmware.elf": _sha(path.read_bytes())},
                )
            )
        return tuple(bootstraps), frozen

    def final(*args):
        events.append("final-dependencies")
        (bootstraps[0].directory / "firmware.elf").write_bytes(b"late tamper")

    monkeypatch.setattr(module, "_bootstrap_profiles", bootstrap)
    monkeypatch.setattr(module, "_verify_final_dependencies", final)
    with pytest.raises((ValueError, AssertionError), match="tamper|changed|retained"):
        module._execute_owned_attempt(root, workspace, saved, frozen)
    assert "publish" not in events


@pytest.mark.parametrize(
    "change",
    [
        "wrong-root",
        "wrong-attempt",
        "relabel-stages",
        "modified-typed-record",
        "caller-minted-typed-copy",
        "late-source",
        "late-model",
        "late-bootstrap",
    ],
)
def test_rv32_route_factory_owned_typed_result_cannot_be_rebound_or_modified(
    tmp_path, monkeypatch, change
):
    module, root, workspace, saved, _, frozen, _ = _attempt(tmp_path, monkeypatch)
    proof = module._execute_owned_attempt(root, workspace, saved, frozen)
    # This is a SYNTHETIC orchestration control under patched build/dependency
    # observations, never an actual accepted compiler/SDK receipt.
    module.validate_owned_route_proof(root, proof)
    target_root = root
    if change == "wrong-root":
        target_root = tmp_path / "foreign-root"
        target_root.mkdir()
    elif change == "wrong-attempt":
        proof = replace(proof, workspace=tmp_path / "foreign-attempt")
    elif change == "relabel-stages":
        proof = replace(proof, stages=tuple(reversed(proof.stages)))
    elif change == "modified-typed-record":
        proof = replace(proof, factory_provenance=True, inputs={"forged": "0" * 64})
    elif change == "caller-minted-typed-copy":
        proof = replace(proof)
    elif change == "late-source":
        (workspace / EXAMPLE).write_bytes(b"late source mutation")
    elif change == "late-model":
        first = proof.stages[0]
        (first.directory / "model-input.json").write_bytes(b"unbound model result")
    else:
        first = proof.bootstraps[0]
        # The ordinary synthetic bootstrap fixture has no retained files;
        # injecting an extra object is still a changed exact attempt universe.
        (saved / first.name).mkdir(exist_ok=True)
        (saved / first.name / "late.txt").write_bytes(b"late bootstrap bytes")
    with pytest.raises(ValueError):
        module.validate_owned_route_proof(target_root, proof)


def test_rv32_route_factory_all_inputs_frozen_before_snapshot(tmp_path, monkeypatch):
    module = _module()
    events = []
    monkeypatch.setattr(
        module.selection, "_verify_provider_cohort", lambda: events.append("provider")
    )

    def freeze(root):
        events.append("inputs")
        raise ValueError("freeze sentinel")

    monkeypatch.setattr(module.native, "_inputs", freeze)
    monkeypatch.setattr(
        module.native, "_snapshot", lambda *args: events.append("snapshot")
    )
    with pytest.raises(ValueError, match="freeze sentinel"):
        module.run_c6_route_proof(ROOT)
    assert events == ["provider", "inputs"]


def test_rv32_route_factory_untracked_helpers_are_in_explicit_input_freeze(monkeypatch):
    module = _module()
    monkeypatch.setattr(module.native, "_inputs", lambda *args: {})
    inputs = module._freeze_inputs(ROOT)
    for relative in (
        "ci/software_spi_esp32_rv32_route_runner.py",
        "ci/software_spi_esp32_rv32_route_proof.py",
        "ci/software_spi_esp32_rv32_elf.py",
        "ci/software_spi_audit.py",
    ):
        assert inputs[relative] == _sha((ROOT / relative).read_bytes())


@pytest.mark.parametrize(
    "field,value",
    [
        ("env", "esp32dev"),
        ("board", "esp32dev"),
        ("cxx_flags", ["-DF_CPU=240000000L", "-mlongcalls"]),
        ("cc_path", "/foreign/compiler"),
    ],
)
def test_rv32_route_factory_current_profile_cannot_be_relabelled_cross_architecture(
    field, value
):
    module = _module()
    # Retained metadata's CPU/ISA-only subset is diagnostic parser input,
    # never an installed SDK/cohort or complete recipe qualification.
    path = (
        ROOT / "ci/fixtures/software_spi_audit/esp32_c6_selection_actual_namespace.json"
    )
    profile = json.loads(path.read_text())["profile"]
    module._validate_profile(profile)
    wrong = {**profile, field: value}
    with pytest.raises(ValueError):
        module._validate_profile(wrong)


def test_rv32_route_factory_reverse_requires_exact_trace_not_only_240_counter_indices(
    monkeypatch,
):
    module = _module()
    from ci.tests import test_software_spi_esp32_rv32_route as conditional

    fixture = (
        ROOT
        / "ci/fixtures/software_spi_audit/esp32_c6_rv32_reversed_byte_selected_v1.json"
    )
    raw = fixture.read_bytes()
    assert (
        _sha(raw) == "ef0866f83213d2668b62bf74c977cb037e7d1126511f2b9a9eb89be0da448994"
    )
    # Verbatim independently captured real mutant instructions, but still only
    # conditional model input here: no SDK/ELF/factory admission from JSON.
    monkeypatch.setattr(conditional, "_capture", lambda: json.loads(raw))
    program = conditional._program()
    baseline = module._assess_program("reversed-public-byte", program)
    expected = tuple(
        value for value in range(256) if int(f"{value:08b}"[::-1], 2) != value
    )
    assert baseline.execution_errors == ()
    assert baseline.byte_counterexamples == expected
    actual = module.model.execute_slice
    byte = next(
        item.address for item in program.code if item.symbol == "merge_route_byte"
    )
    altered = []

    def different_wrong_trace(program, entry, *args, **kwargs):
        result = actual(program, entry, *args, **kwargs)
        argument = kwargs.get("argument", args[0] if args else None)
        if entry == byte and argument == 0x96:
            assert (
                not result.authentication_errors
                and not result.decode_errors
                and not result.execution_errors
            )
            for index, path in enumerate(result.paths):
                events = list(path.events)
                position = next(
                    i
                    for i, event in enumerate(events)
                    if event.name == "digitalWrite" and event.arguments[0] == 2
                )
                event = events[position]
                events[position] = replace(event, arguments=(2, 1 - event.arguments[1]))
                result.paths[index] = replace(path, events=tuple(events))
                altered.append(argument)
        return result

    monkeypatch.setattr(module.model, "execute_slice", different_wrong_trace)
    with pytest.raises(ValueError):
        module._assess_program("reversed-public-byte", program)
    assert altered == [0x96]


def test_rv32_route_factory_every_setup_consumed_export_is_in_owned_program_closure():
    import re

    module = _module()
    for stage in ("forced-current", "native-inverse"):
        source = module._producer_sources(stage)[EXAMPLE].decode()
        setup = source[source.index("void setup()") : source.index("void loop()")]
        exports = set(re.findall(r"\bmerge_(?:sdk|public)_[a-z_]+\b", setup))
        assert exports <= set(module._required_symbols(stage))
        if stage == "forced-current":
            assert "merge_sdk_out" not in source and "merge_sdk_input" not in source
        else:
            assert {
                "merge_sdk_out",
                "merge_sdk_input",
                "merge_sdk_set",
                "merge_sdk_clear",
            } <= exports


@pytest.mark.parametrize(
    "missing",
    ["declared-native-register-effects", "native-pinMode-summary-no-latch-writes"],
)
def test_rv32_route_factory_native_premises_cannot_be_invented_by_summary(
    monkeypatch, missing
):
    module = _module()
    from ci.tests.test_software_spi_esp32_rv32_native import _program

    actual = module.model.execute_slice

    def omit(*args, **kwargs):
        result = actual(*args, **kwargs)
        assert missing in result.assumptions
        result.assumptions = tuple(
            value for value in result.assumptions if value != missing
        )
        return result

    monkeypatch.setattr(module.model, "execute_slice", omit)
    with pytest.raises(ValueError):
        module._assess_program("native-inverse", _program())


def test_rv32_route_factory_retains_actual_native_peripheral_effect_premises():
    module = _module()
    from ci.tests.test_software_spi_esp32_rv32_native import _program

    analysis = module._assess_program("native-inverse", _program())
    for outcome in analysis.outcomes:
        assert {
            "declared-native-register-effects",
            "native-pinMode-summary-no-latch-writes",
        } <= set(outcome["result"]["assumptions"])


def _bound_stage(tmp_path, monkeypatch):
    """Real RouteStage schema, synthetic artifact bytes, mocked pure analysis.

    Full input hashes include CI/tool inputs not copied into the staged library.
    Only the explicitly controlled application/header subset has retained copies.
    """
    module = _module()
    saved = tmp_path / "forced-current"
    saved.mkdir()
    controlled = {
        EXAMPLE: b"synthetic owned ino",
        HOOK: b"synthetic owned cpp",
        GENERIC: b"synthetic owned header",
    }
    sources = {
        **{name: _sha(raw) for name, raw in controlled.items()},
        "ci/tool.py": _sha(b"uncontrolled input identity"),
    }
    for name, raw in controlled.items():
        path = saved / "controlled-sources" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(raw)
    for name in (
        "firmware.elf",
        "build.log",
        "actual-platformio.ini",
        "compile_commands.raw.json",
    ):
        (saved / name).write_bytes(("SYNTHETIC not SDK " + name).encode())
    profile = json.loads(
        (
            ROOT
            / "ci/fixtures/software_spi_audit/esp32_c6_selection_actual_namespace.json"
        ).read_text()
    )["profile"]
    engine = {"pid": 7, "health_pid": 7, "image_pid": 7}
    analysis = module.RouteAnalysis(
        "forced-current",
        (),
        (),
        True,
        frozenset(
            ("init", "bit0", "bit1", "cpp-bit0", "cpp-bit1", "byte-all256", "toggle")
        ),
        False,
        False,
        (),
    )
    stage = module.RouteStage(
        "forced-current",
        0,
        saved,
        {},
        analysis=analysis,
        sources=sources,
        configuration={"synthetic": True},
        profile={"configuration": profile},
        before=engine,
        after=dict(engine),
    )
    # This field is an explicit subset, NOT a claim that every root input was
    # staged under the application's lib directory.
    stage.controlled_sources = {name: sources[name] for name in controlled}
    binding = {
        "name": stage.name,
        "sources": stage.sources,
        "controlled_sources": stage.controlled_sources,
        "configuration": stage.configuration,
        "profile": stage.profile,
        "before": stage.before,
        "after": stage.after,
    }
    (saved / "stage-bindings.json").write_text(json.dumps(binding, sort_keys=True))
    stage.artifacts = {
        path.relative_to(saved).as_posix(): _sha(path.read_bytes())
        for path in saved.rglob("*")
        if path.is_file()
    }
    from ci.tests.test_software_spi_esp32_rv32_route import _program

    monkeypatch.setattr(module, "_program_from_owned_elf", lambda *args: _program())
    monkeypatch.setattr(module, "_assess_program", lambda *args: analysis)
    return module, stage


def test_rv32_route_factory_real_record_distinguishes_full_input_and_controlled_copies(
    tmp_path, monkeypatch
):
    module, stage = _bound_stage(tmp_path, monkeypatch)
    assert (
        "ci/tool.py" in stage.sources and "ci/tool.py" not in stage.controlled_sources
    )
    module._validate_stage(stage)


@pytest.mark.parametrize(
    "change", ["controlled-copy-missing", "uncontrolled-input-drift"]
)
def test_rv32_route_factory_real_record_preserves_both_input_binding_layers(
    tmp_path, monkeypatch, change
):
    module, stage = _bound_stage(tmp_path, monkeypatch)
    if change == "controlled-copy-missing":
        # Keep metadata coherent but add a required controlled copy that is not
        # physically present; this must fail even if no program reads it.
        stage.controlled_sources["examples/AutoResearch/missing.cpp"] = "1" * 64
    else:
        stage.sources["ci/tool.py"] = "2" * 64
    with pytest.raises((ValueError, FileNotFoundError)):
        module._validate_stage(stage)


@pytest.mark.parametrize(
    "name",
    [
        "firmware.elf",
        "build.log",
        "actual-platformio.ini",
        "controlled-sources/" + EXAMPLE,
        "unexpected-analysis-output",
    ],
)
def test_rv32_route_factory_analysis_boundary_cannot_refresh_old_artifact_hashes(
    tmp_path, monkeypatch, name
):
    module, stage = _bound_stage(tmp_path, monkeypatch)
    # Reach real _analyze_stage with a valid original manifest. It may append
    # exactly model-input.json and analysis.json, never rebind existing bytes.
    target = stage.directory / name
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(b"tamper before analysis")
    with pytest.raises(ValueError):
        module._analyze_stage(stage)


def test_rv32_route_factory_analysis_boundary_appends_only_two_owned_outputs(
    tmp_path, monkeypatch
):
    module, stage = _bound_stage(tmp_path, monkeypatch)
    original = dict(stage.artifacts)
    module._analyze_stage(stage)
    assert {name: stage.artifacts[name] for name in original} == original
    assert set(stage.artifacts) - set(original) == {"model-input.json", "analysis.json"}
    module._verify_retained_files(stage.directory, stage.artifacts)


def _final_context(tmp_path, monkeypatch):
    """Synthetic full-current-profile observation, no SDK/process invocation."""
    module = _module()
    workspace = tmp_path / "workspace"
    workspace.mkdir()
    compiler = tmp_path / "compiler"
    compiler.write_bytes(b"SYNTHETIC compiler bytes")
    tools = {
        "compiler": module.native.ToolIdentity(
            compiler, _sha(compiler.read_bytes()), "synthetic version"
        )
    }
    provider = module.selection._ProviderCohort(
        "synthetic",
        "synthetic",
        {"image": "1" * 64},
        "2" * 64,
        {"compiler": str(compiler)},
    )
    environment = {"PATH": str(tmp_path), "FBUILD_SELF_EVICTION_SECS": "900"}
    info = {"env": "esp32c6", "selected": "synthetic base configuration"}
    base = {
        "sdk": {"synthetic SDK": "3" * 64},
        "tools": {
            "compiler": {
                "path": str(compiler),
                "resolved_path": str(compiler),
                "lookup_path": str(compiler),
                "symlink_target": None,
                "sha256": _sha(compiler.read_bytes()),
                "version": "synthetic version",
            }
        },
        "environment": {
            key: _sha(value.encode()) for key, value in environment.items()
        },
        "configuration": info,
    }
    frozen = {
        "inputs": {"synthetic-input": "4" * 64},
        "sdk": base["sdk"],
        "tools": {
            "compiler": {
                "path": str(compiler),
                "sha256": _sha(compiler.read_bytes()),
                "version": "synthetic version",
            }
        },
        "environment": base["environment"],
        "provider": module.asdict(provider),
        "configuration": {
            str(workspace / ".build/fbuild/esp32c6/platformio.ini"): "absent"
        },
        "profiles": {"forced": base, "native": base},
    }
    runtime = {
        "tools": tools,
        "roots": (tmp_path,),
        "info": {"forced": info, "native": info},
        "profiles": frozen["profiles"],
    }
    monkeypatch.setitem(module._RUNTIME, workspace, runtime)
    monkeypatch.setattr(module.selection, "_verify_provider_cohort", lambda: provider)
    monkeypatch.setattr(
        module.selection, "_selection_environment", lambda *args: environment
    )
    monkeypatch.setattr(module.native, "_verify_inputs", lambda *args: None)
    monkeypatch.setattr(module, "_freeze_inputs", lambda *args: frozen["inputs"])
    monkeypatch.setattr(module.vendor, "_tree_hashes", lambda *args: base["sdk"])
    monkeypatch.setattr(module.vendor, "_base_state", lambda *args: base)
    return module, workspace, frozen, base


@pytest.mark.parametrize(
    "change", ["resolved-alias", "lookup-shadow", "selected-configuration"]
)
def test_rv32_route_factory_final_full_current_profile_is_reobserved_after_restore(
    tmp_path, monkeypatch, change
):
    import copy

    module, workspace, frozen, base = _final_context(tmp_path, monkeypatch)
    module._verify_final_dependencies(tmp_path, workspace, frozen)
    observed = copy.deepcopy(base)
    if change == "resolved-alias":
        observed["tools"]["compiler"]["resolved_path"] = "/foreign/same-byte-image"
    elif change == "lookup-shadow":
        observed["tools"]["compiler"]["lookup_path"] = "/shadow/compiler"
    else:
        observed["configuration"] = {
            **base["configuration"],
            "selected": "changed flags",
        }
    monkeypatch.setattr(module.vendor, "_base_state", lambda *args: observed)
    with pytest.raises(ValueError):
        module._verify_final_dependencies(tmp_path, workspace, frozen)


def test_rv32_route_factory_final_profile_observer_binds_discovery_tools_too(
    tmp_path, monkeypatch
):
    module, workspace, frozen, base = _final_context(tmp_path, monkeypatch)
    calls = []

    def observe(info, environment, tools, roots, project):
        calls.append((info, tools, project))
        return base

    monkeypatch.setattr(module.vendor, "_base_state", observe)
    module._verify_final_dependencies(tmp_path, workspace, frozen)
    assert len(calls) == 2
    assert all(call[2] == workspace / ".build/fbuild/esp32c6" for call in calls)
    assert all("compiler" in call[1] for call in calls)


def test_rv32_route_factory_response_profiles_compare_effective_tokens_not_raw_hashes(
    tmp_path,
):
    module = _module()
    workspace = tmp_path / "workspace"
    project = workspace / ".build/fbuild/esp32c6"
    release = project / "release"
    release.mkdir(parents=True)
    response = project / "flags.rsp"
    (project / "src").mkdir()
    (project / "src/main.cpp").write_bytes(
        b"// synthetic planned source, never compiled\n"
    )
    row = {
        "directory": str(project),
        "file": str(project / "src/main.cpp"),
        "arguments": ["compiler", "@flags.rsp", "-c", "src/main.cpp"],
    }
    (release / "compile_commands.raw.json").write_text(json.dumps([row]))
    info = {"prog_path": str(release / "firmware.elf")}
    configurations = []
    for stage in ("forced-current", "native-inverse"):
        flags = [*module._stage_defines(stage), "-DOTHER=1"]
        response.write_text(" ".join(flags))
        (project / "platformio.ini").write_text(
            "[env:esp32c6]\nplatform = https://github.com/pioarduino/platform-espressif32/releases/download/55.03.35/platform-espressif32.zip\nbuild_flags = "
            + " ".join(flags)
            + "\n"
        )
        saved = tmp_path / stage
        saved.mkdir()
        configurations.append(module._configuration(info, workspace, saved, stage))
    forced, native = configurations
    assert forced["response_sha256"] != native["response_sha256"]
    assert forced["normalized_rows"] == native["normalized_rows"]
    before = json.dumps(configurations, sort_keys=True)
    module._compatible_route_recipes(forced, native)
    assert json.dumps(configurations, sort_keys=True) == before
    wrong = {
        **native,
        "normalized_rows": [
            {**native["normalized_rows"][0], "arguments": ["changed-compiler"]}
        ],
    }
    with pytest.raises(ValueError):
        module._compatible_route_recipes(forced, wrong)
