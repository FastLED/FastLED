import os
import sys
from pathlib import Path


def _parse_cgroup_v2_cpu_max(path: Path) -> int | None:
    try:
        parts = path.read_text(encoding="utf-8").strip().split()
    except OSError:
        return None
    if len(parts) < 2 or parts[0] == "max":
        return None
    try:
        quota = int(parts[0])
        period = int(parts[1])
    except ValueError:
        return None
    if quota <= 0 or period <= 0:
        return None
    return max(1, quota // period)


def _cgroup_v2_limit(cgroup_root: Path, proc_cgroup: Path) -> int | None:
    """Return the tightest Linux cgroup v2 CPU quota (in whole CPUs), if any."""
    candidates: list[Path] = []
    try:
        for line in proc_cgroup.read_text(encoding="utf-8").splitlines():
            if line.startswith("0::"):
                rel = line[3:].strip().lstrip("/")
                current = cgroup_root / rel if rel else cgroup_root
                while True:
                    candidates.append(current / "cpu.max")
                    if current == cgroup_root or current.parent == current:
                        break
                    current = current.parent
                break
    except OSError:
        pass

    root_cpu_max = cgroup_root / "cpu.max"
    if root_cpu_max not in candidates:
        candidates.append(root_cpu_max)

    limits = [
        limit
        for path in candidates
        if (limit := _parse_cgroup_v2_cpu_max(path)) is not None
    ]
    return min(limits) if limits else None


def _parse_cgroup_v1_quota(group_dir: Path) -> int | None:
    quota_path = group_dir / "cpu.cfs_quota_us"
    period_path = group_dir / "cpu.cfs_period_us"
    try:
        quota = int(quota_path.read_text(encoding="utf-8").strip())
        period = int(period_path.read_text(encoding="utf-8").strip())
    except (OSError, ValueError):
        return None
    if quota > 0 and period > 0:
        return max(1, quota // period)
    return None


def _cgroup_v1_limit(cgroup_root: Path, proc_cgroup: Path) -> int | None:
    """Return the tightest Linux cgroup v1 CFS CPU quota (in whole CPUs), if any."""
    proc_rel_by_controller: dict[str, str] = {}
    try:
        for line in proc_cgroup.read_text(encoding="utf-8").splitlines():
            parts = line.split(":", 2)
            if len(parts) != 3 or not parts[1]:
                continue
            controllers = parts[1].split(",")
            rel = parts[2].strip().lstrip("/")
            if "cpu" in controllers:
                proc_rel_by_controller[parts[1]] = rel
                proc_rel_by_controller.setdefault("cpu", rel)
    except OSError:
        pass

    limits: list[int] = []
    for subdir in ("cpu", "cpu,cpuacct"):
        controller_root = cgroup_root / subdir
        candidates: list[Path] = []
        rel = proc_rel_by_controller.get(subdir) or proc_rel_by_controller.get("cpu")
        if rel:
            current = controller_root / rel
            while True:
                candidates.append(current)
                if current == controller_root or current.parent == current:
                    break
                current = current.parent
        if controller_root not in candidates:
            candidates.append(controller_root)

        for group_dir in candidates:
            limit = _parse_cgroup_v1_quota(group_dir)
            if limit is not None:
                limits.append(limit)
    return min(limits) if limits else None


def _cgroup_cpu_limit(
    cgroup_root: Path = Path("/sys/fs/cgroup"),
    proc_cgroup: Path = Path("/proc/self/cgroup"),
) -> int | None:
    """Return the container cgroup CPU limit on Linux, or None when unbounded."""
    if not sys.platform.startswith("linux"):
        return None
    limit = _cgroup_v2_limit(cgroup_root, proc_cgroup)
    if limit is not None:
        return limit
    return _cgroup_v1_limit(cgroup_root, proc_cgroup)


def effective_cpu_count() -> int:
    """Get available CPUs bounded by Linux cgroup quota (ignores NO_PARALLEL)."""
    host = os.cpu_count() or 1
    limit = _cgroup_cpu_limit()
    if limit is not None:
        return max(1, min(host, limit))
    return max(1, host)


def cpu_count() -> int:
    """Get the number of CPUs to use for parallel work."""
    # Force sequential execution if NO_PARALLEL is set
    no_parallel = os.environ.get("NO_PARALLEL", "0") in ["1", "true", "True"]
    if no_parallel:
        return 1
    return effective_cpu_count()
