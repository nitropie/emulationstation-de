#!/usr/bin/env python3
"""Checks the UI runner's temp-root cleanup and failure-preservation helpers.

These run without a frontend or a display. They pin the two temp-root behaviours:
a successful process deletes its short temp root, and a failure moves that root into the
work directory's preserved failure tree so the run directories survive.

Run from the repository root:

    python3 es-app/tests/ui/runner_temp_root_check.py
"""

import importlib.util
import os
import subprocess
import sys
import tempfile
import traceback

HERE = os.path.dirname(os.path.abspath(__file__))
RUNNER = os.path.join(HERE, "run_ui_tests.py")


def load_runner():
    spec = importlib.util.spec_from_file_location("ui_runner_under_test", RUNNER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def write(path, text="x"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)


def check_preserve_failure_tree(runner, root):
    work = os.path.join(root, "work")
    temp_root = os.path.join(root, "temp", "esde-ui-1")
    write(os.path.join(work, "parallel", "demo", "monitor.log"))
    write(os.path.join(temp_root, "0", "L", "nitropied.sock"))

    runner.preserve_failure_tree(work, "demo", temp_root)

    failures = os.path.join(work, "failures")
    entries = os.listdir(failures)
    assert len(entries) == 1, entries
    target = os.path.join(failures, entries[0])
    assert os.path.isfile(os.path.join(target, "run", "0", "L", "nitropied.sock")), \
        "the run directories must survive under run/"
    assert os.path.isfile(os.path.join(target, "worker", "monitor.log")), \
        "the monitor tree must survive under worker/"
    assert not os.path.exists(temp_root), "the temp root must be moved, not copied"


def check_success_cleanup(runner, root):
    temp_root = os.path.join(root, "temp-success")
    write(os.path.join(temp_root, "0", "file"))
    runner.finish_temp_root(temp_root, True, True, os.path.join(root, "work"), "demo")
    assert not os.path.exists(temp_root), "a success must delete the temp root"


def check_failure_preservation(runner, root):
    work = os.path.join(root, "work-fail")
    temp_root = os.path.join(root, "temp-fail")
    write(os.path.join(temp_root, "0", "file"))
    runner.finish_temp_root(temp_root, False, True, work, "demo")
    entries = os.listdir(os.path.join(work, "failures"))
    target = os.path.join(work, "failures", entries[0])
    assert os.path.isfile(os.path.join(target, "run", "0", "file")), \
        "a failure must preserve the run directories"


def check_worker_root_left_to_parent(runner, root):
    work = os.path.join(root, "work-worker")
    temp_root = os.path.join(root, "temp-worker")
    write(os.path.join(temp_root, "0", "file"))
    runner.finish_temp_root(temp_root, False, False, work, "demo")
    assert os.path.isfile(os.path.join(temp_root, "0", "file")), \
        "a worker child must leave its root for the parent"
    assert not os.path.exists(os.path.join(work, "failures")), \
        "a worker child must not preserve a root it does not own"


def check_supervisor_partial_tail_live(runner, root):
    path = os.path.join(root, "supervisor-live.err")
    write(path, '{"event":"child-started","detail":"first"}\n{"event":"')
    try:
        events = runner.parse_supervisor_events(path, allow_partial_tail=True)
    except SystemExit as error:
        raise AssertionError(f"live parsing rejected the partial tail: {error}") from error
    assert [event["event"] for event in events] == ["child-started"], events


def check_supervisor_partial_tail_eof(runner, root):
    path = os.path.join(root, "supervisor-eof.err")
    write(path, '{"event":"child-started"}\n{"event":"')
    try:
        runner.parse_supervisor_events(path)
    except SystemExit as error:
        assert error.code == 1, error.code
    else:
        raise AssertionError("an unterminated JSON tail must fail at EOF")


def check_cli_options(runner, root):
    completed = subprocess.run([sys.executable, RUNNER, "--help"], capture_output=True, text=True)
    assert completed.returncode == 0, completed.stderr
    assert "--capture-dir" in completed.stdout, completed.stdout
    assert "--temp-root" not in completed.stdout, "the internal option stays hidden"


def main():
    runner = load_runner()
    checks = [
        ("preserve_failure_tree", check_preserve_failure_tree),
        ("success_cleanup", check_success_cleanup),
        ("failure_preservation", check_failure_preservation),
        ("worker_root_left_to_parent", check_worker_root_left_to_parent),
        ("supervisor_partial_tail_live", check_supervisor_partial_tail_live),
        ("supervisor_partial_tail_eof", check_supervisor_partial_tail_eof),
        ("cli_options", check_cli_options),
    ]
    failures = 0
    with tempfile.TemporaryDirectory(prefix="esde-runner-check-") as root:
        for name, check in checks:
            case_root = os.path.join(root, name)
            os.makedirs(case_root)
            try:
                check(runner, case_root)
                print(f"[runner-check] PASS {name}")
            except Exception:  # noqa: BLE001 - the check reports any failure as a failure
                failures += 1
                print(f"[runner-check] FAIL {name}")
                traceback.print_exc()
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
