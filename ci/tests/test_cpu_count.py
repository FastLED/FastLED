from __future__ import annotations

from pathlib import Path

import pytest

from ci.util import cpu_count as cpu_count_module


def test_cgroup_v2_cpu_max_limits_host_cpu_count(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    cgroup_root = tmp_path / "cgroup"
    cgroup_root.mkdir()
    (cgroup_root / "cpu.max").write_text("1000000 100000\n", encoding="utf-8")
    proc_cgroup = tmp_path / "proc_cgroup"
    proc_cgroup.write_text("0::/\n", encoding="utf-8")

    monkeypatch.setattr(cpu_count_module.sys, "platform", "linux")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) == 10


def test_cgroup_v2_nested_hierarchy_picks_tightest_ancestor(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    cgroup_root = tmp_path / "cgroup"
    nested = cgroup_root / "system.slice" / "runner.scope"
    nested.mkdir(parents=True)
    (cgroup_root / "cpu.max").write_text("max 100000\n", encoding="utf-8")
    (cgroup_root / "system.slice" / "cpu.max").write_text(
        "1200000 100000\n", encoding="utf-8"
    )
    (nested / "cpu.max").write_text("max 100000\n", encoding="utf-8")
    proc_cgroup = tmp_path / "proc_cgroup"
    proc_cgroup.write_text("0::/system.slice/runner.scope\n", encoding="utf-8")

    monkeypatch.setattr(cpu_count_module.sys, "platform", "linux")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) == 12


def test_cgroup_v2_max_returns_none(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    cgroup_root = tmp_path / "cgroup"
    cgroup_root.mkdir()
    (cgroup_root / "cpu.max").write_text("max 100000\n", encoding="utf-8")
    proc_cgroup = tmp_path / "proc_cgroup"
    proc_cgroup.write_text("0::/\n", encoding="utf-8")

    monkeypatch.setattr(cpu_count_module.sys, "platform", "linux")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) is None


def test_cgroup_v1_fallback(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    cgroup_root = tmp_path / "cgroup"
    cpu_dir = cgroup_root / "cpu"
    cpu_dir.mkdir(parents=True)
    (cpu_dir / "cpu.cfs_quota_us").write_text("800000\n", encoding="utf-8")
    (cpu_dir / "cpu.cfs_period_us").write_text("100000\n", encoding="utf-8")
    proc_cgroup = tmp_path / "missing_proc_cgroup"

    monkeypatch.setattr(cpu_count_module.sys, "platform", "linux")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) == 8


def test_cgroup_v1_nested_subgroup_and_parent_quota(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    cgroup_root = tmp_path / "cgroup"
    controller = cgroup_root / "cpu,cpuacct"
    parent_group = controller / "pool"
    child_group = parent_group / "runner"
    child_group.mkdir(parents=True)
    (controller / "cpu.cfs_quota_us").write_text("-1\n", encoding="utf-8")
    (controller / "cpu.cfs_period_us").write_text("100000\n", encoding="utf-8")
    (parent_group / "cpu.cfs_quota_us").write_text("600000\n", encoding="utf-8")
    (parent_group / "cpu.cfs_period_us").write_text("100000\n", encoding="utf-8")
    (child_group / "cpu.cfs_quota_us").write_text("200000\n", encoding="utf-8")
    (child_group / "cpu.cfs_period_us").write_text("100000\n", encoding="utf-8")
    proc_cgroup = tmp_path / "proc_cgroup"
    proc_cgroup.write_text("3:cpu,cpuacct:/pool/runner\n", encoding="utf-8")

    monkeypatch.setattr(cpu_count_module.sys, "platform", "linux")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) == 2

    # Parent quota still constrains child when child is unlimited.
    (child_group / "cpu.cfs_quota_us").write_text("-1\n", encoding="utf-8")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) == 6


def test_cgroup_fractional_quota_clamps_to_at_least_one(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    cgroup_root = tmp_path / "cgroup"
    cgroup_root.mkdir()
    (cgroup_root / "cpu.max").write_text("50000 100000\n", encoding="utf-8")
    proc_cgroup = tmp_path / "proc_cgroup"
    proc_cgroup.write_text("0::/\n", encoding="utf-8")

    monkeypatch.setattr(cpu_count_module.sys, "platform", "linux")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) == 1


def test_effective_cpu_count_bounds_host_and_ignores_no_parallel(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setenv("NO_PARALLEL", "1")
    monkeypatch.setattr(cpu_count_module.os, "cpu_count", lambda: 64)
    monkeypatch.setattr(cpu_count_module, "_cgroup_cpu_limit", lambda: 10)

    assert cpu_count_module.effective_cpu_count() == 10
    assert cpu_count_module.cpu_count() == 1


def test_effective_cpu_count_does_not_exceed_host_cpus(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.delenv("NO_PARALLEL", raising=False)
    monkeypatch.setattr(cpu_count_module.os, "cpu_count", lambda: 4)
    monkeypatch.setattr(cpu_count_module, "_cgroup_cpu_limit", lambda: 16)

    assert cpu_count_module.effective_cpu_count() == 4
    assert cpu_count_module.cpu_count() == 4


def test_non_linux_skips_cgroup_lookup(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    cgroup_root = tmp_path / "cgroup"
    cgroup_root.mkdir()
    (cgroup_root / "cpu.max").write_text("200000 100000\n", encoding="utf-8")
    proc_cgroup = tmp_path / "proc_cgroup"
    proc_cgroup.write_text("0::/\n", encoding="utf-8")

    monkeypatch.setattr(cpu_count_module.sys, "platform", "win32")
    assert cpu_count_module._cgroup_cpu_limit(cgroup_root, proc_cgroup) is None
