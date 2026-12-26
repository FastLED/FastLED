"""`bash test --py` spreads the Python suite over several processes."""

import os
from unittest.mock import patch

import pytest

from ci.util import cpu_count as cpu_count_module
from ci.util.test_runner import PYTHON_TEST_WORKERS, create_python_test_process


pytest_plugins = ["pytester"]


def command(
    *,
    verbose: bool = False,
    run_slow: bool = False,
    cpus: int = 64,
    no_parallel: str = "",
) -> str:
    with (
        patch.object(os, "cpu_count", return_value=cpus),
        patch.object(cpu_count_module, "_cgroup_cpu_limit", return_value=None),
        patch.dict(os.environ, {"NO_PARALLEL": no_parallel}),
    ):
        process = create_python_test_process(False, run_slow, verbose)
        return str(process.command)


def test_the_suite_runs_in_several_processes() -> None:
    assert f"-n {PYTHON_TEST_WORKERS} --dist loadgroup" in command()


def test_a_small_machine_gets_no_more_workers_than_processors() -> None:
    assert "-n 2 --dist loadgroup" in command(cpus=2)


@pytest.mark.parametrize("value", ["1", "yes"])
def test_no_parallel_runs_the_suite_in_one_process(value: str) -> None:
    """Any value counts, as it does for the runner that starts this suite."""
    assert " -n " not in command(no_parallel=value)


def test_slow_tests_need_one_process() -> None:
    """Browser tests build into the same folder and wait for real time."""
    assert " -n " not in command(run_slow=True)


def test_verbose_output_needs_one_process() -> None:
    """Workers cannot pass the live output of `-s` to the terminal."""
    assert " -n " not in command(verbose=True)


@pytest.mark.parametrize("option", [(), ("--runslow",)])
def test_serial_tests_share_one_process(
    pytester: pytest.Pytester, option: tuple[str, ...]
) -> None:
    pytester.makeini("[pytest]\nmarkers =\n    serial: x\n    slow: x\n")
    pytester.makeconftest(
        "from ci.tests.conftest import pytest_addoption, pytest_collection_modifyitems"
    )
    pytester.makepyfile(
        """
        import os
        import pytest

        @pytest.mark.serial
        @pytest.mark.parametrize("n", range(12))
        def test_serial(n):
            print("pid", os.getpid())
        """
    )
    result = pytester.runpytest("-n", "4", "--dist", "loadgroup", "-rP", *option)
    result.assert_outcomes(passed=12)
    pids = {line for line in result.outlines if line.startswith("pid ")}
    assert len(pids) == 1
