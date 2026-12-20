#!/usr/bin/env python3
"""Checks the UI runner's temp-root, sharding, baseline and environment helpers.

These run without a frontend or a display. They pin the temp-root cleanup and failure
preservation helpers, the Mesa thread and job-count defaults, deterministic sharding, cached
scene baselines, and scenario partition coverage.

Run from the repository root:

    python3 es-app/tests/ui/runner_temp_root_check.py
"""

import contextlib
import copy
import importlib.util
import io
import json
import os
import subprocess
import sys
import tempfile
import traceback
import types

HERE = os.path.dirname(os.path.abspath(__file__))
RUNNER = os.path.join(HERE, "run_ui_tests.py")
SCENARIOS = os.path.join(HERE, "scenarios")


def load_runner():
    spec = importlib.util.spec_from_file_location("ui_runner_under_test", RUNNER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def write(path, text="x"):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)


def write_json(path, document):
    write(path, json.dumps(document, indent=2, sort_keys=True) + "\n")


def expect_runner_failure(callback, contains):
    output = io.StringIO()
    try:
        with contextlib.redirect_stdout(output):
            callback()
    except SystemExit as error:
        assert error.code == 1, error.code
    else:
        raise AssertionError("expected the runner to reject the input")
    text = output.getvalue()
    assert contains in text, text


def with_environment(overrides, callback):
    saved = {key: os.environ.get(key) for key in overrides}
    try:
        for key, value in overrides.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
        return callback()
    finally:
        for key, value in saved.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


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
    for option in ("--capture-dir", "--jobs", "--shard", "--baseline-dir", "--baseline-file",
                   "--write-baseline", "--exclude-scenario"):
        assert option in completed.stdout, completed.stdout
    assert "--temp-root" not in completed.stdout, "the internal option stays hidden"


def check_lp_num_threads_default_and_override(runner, root):
    egl_dir = os.path.join(root, "egl")
    mesa_dir = os.path.join(root, "dri")
    glvnd_dir = os.path.join(root, "lib")
    write(os.path.join(egl_dir, "vendor.json"), "{}")
    write(os.path.join(mesa_dir, "swrast_dri.so"))
    write(os.path.join(glvnd_dir, "libEGL.so.1"))
    overrides = {
        "ES_DE_UI_EGL_VENDOR_DIR": egl_dir,
        "ES_DE_UI_MESA_DRIVERS": mesa_dir,
        "ES_DE_UI_LIBGLVND_DIR": glvnd_dir,
        "LP_NUM_THREADS": None,
    }

    def run():
        default_env = with_environment(
            {"LP_NUM_THREADS": None},
            lambda: runner.base_environment(os.path.join(root, "home"),
                                            os.path.join(root, "appdata"),
                                            os.path.join(root, "run")))
        assert default_env["LP_NUM_THREADS"] == "2", default_env.get("LP_NUM_THREADS")
        override_env = with_environment(
            {"LP_NUM_THREADS": "3"},
            lambda: runner.base_environment(os.path.join(root, "home"),
                                            os.path.join(root, "appdata"),
                                            os.path.join(root, "run")))
        assert override_env["LP_NUM_THREADS"] == "3", override_env.get("LP_NUM_THREADS")

    with_environment(overrides, run)


def check_default_jobs(runner, root):
    original = runner.os.cpu_count
    try:
        runner.os.cpu_count = lambda: 8
        assert runner.default_jobs() == 4, runner.default_jobs()
        runner.os.cpu_count = lambda: 7
        assert runner.default_jobs() == 3, runner.default_jobs()
        runner.os.cpu_count = lambda: 1
        assert runner.default_jobs() == 1, runner.default_jobs()
        runner.os.cpu_count = lambda: 0
        assert runner.default_jobs() == 1, runner.default_jobs()
        runner.os.cpu_count = lambda: None
        assert runner.default_jobs() == 1, runner.default_jobs()
    finally:
        runner.os.cpu_count = original


def check_runs_validation(runner, root):
    assert runner.validate_runs(1, "demo") == 1
    assert runner.validate_runs(2, "demo") == 2
    assert runner.scenario_runs({}, "demo") == 1
    assert runner.scenario_runs({"runs": 2}, "demo") == 2
    for value in (0, -1, "2", 2.5, True, False, None, [], {}):
        expect_runner_failure(lambda value=value: runner.validate_runs(value, "demo"),
                              "runs must be a positive integer")
        expect_runner_failure(lambda value=value: runner.scenario_runs({"runs": value}, "demo"),
                              "runs must be a positive integer")


def check_scenario_runs_policy(runner, root):
    sentinels = {
        "chooser-boot", "favourite", "profilesave", "profilelaunch",
        "preset-picker-list", "wifi-connect-forget", "supervised-switch-roundtrip",
        "gif-replacement",
    }
    present = set()
    for filename in sorted(os.listdir(SCENARIOS)):
        if not filename.endswith(".json"):
            continue
        name = filename[:-5]
        with open(os.path.join(SCENARIOS, filename), encoding="utf-8") as handle:
            document = json.load(handle)
        runs = runner.scenario_runs(document, name)
        if name in sentinels:
            present.add(name)
            assert document.get("runs") == 2, (name, document.get("runs"))
            assert runs == 2, (name, runs)
        else:
            assert "runs" not in document, f"{name} must use the runs=1 default"
            assert runs == 1, (name, runs)
    assert present == sentinels, sorted(sentinels - present)


def observed_run_payload():
    return {
        "captures": [{"scene": {"hashes": ["hash"], "text": ["TEXT"]}}],
        "files": {"file": "bytes"},
        "database": {"profile/profile.db": {"dump": []}},
        "launchDatabase": [{"launch": 1, "state": {"dump": []}}],
        "snapshot": {"checks": 1, "stableAcrossLaunches": True},
        "persisted": {"game": {"favorite": "false"}},
        "wifi": {"requests": []},
        "settings": {"ShowHiddenGames": "false"},
        "request": {"expect": "absent"},
        "unchanged": {"identical": True, "entries": 1},
        "log": {"present": {}},
        "supervised": {"phases": []},
    }


def check_multi_run_divergence(runner, root):
    first = observed_run_payload()
    runner.compare_runs("demo", [first, copy.deepcopy(first)], False)

    def diverges(mutate, contains, chooser=False):
        second = copy.deepcopy(first)
        mutate(second)
        expect_runner_failure(lambda: runner.compare_runs("demo", [first, second], chooser),
                              contains)

    diverges(lambda run: run["captures"].append({}), "different number of times")
    diverges(lambda run: run["captures"][0]["scene"].update(text=["OTHER"]),
             "different scene text")
    diverges(lambda run: run["captures"][0]["scene"].update(hashes=["other"]),
             "different frames", chooser=True)
    # Frame hashes are only part of the comparison for chooser scenarios; other scenarios
    # compare scene text and their persisted state.
    runner.compare_runs(
        "demo",
        [first, {**copy.deepcopy(first),
                 "captures": [{"scene": {"hashes": ["other"], "text": ["TEXT"]}}]}],
        False)
    for field, value, message in (
        ("files", {"file": "other"}, "persisted different files"),
        ("database", {"profile/profile.db": {"dump": ["other"]}}, "different profile database"),
        ("launchDatabase", [{"launch": 1, "state": {"dump": ["other"]}}],
         "different per-launch database state"),
        ("snapshot", {"checks": 2, "stableAcrossLaunches": False},
         "different snapshot state"),
        ("persisted", {"game": {"favorite": "true"}}, "persisted different values"),
        ("wifi", {"requests": [{"action": "other"}]}, "different Wi-Fi configuration"),
        ("settings", {"ShowHiddenGames": "true"}, "different settings"),
        ("request", {"expect": "bytes"}, "different switch request"),
        ("unchanged", {"identical": False, "entries": 2},
         "changed the staged chooser tree differently"),
        ("log", {"present": {"other": 1}}, "different log patterns"),
        ("supervised", {"phases": [{"exit": 1}]}, "different supervised session"),
    ):
        diverges(lambda run, field=field, value=value: run.__setitem__(field, value), message)


def check_shard_validation(runner, root):
    assert runner.parse_shard("1/8") == (1, 8)
    assert runner.parse_shard("8/8") == (8, 8)
    assert runner.parse_shard("1/1") == (1, 1)
    malformed = ("0/4", "5/4", "abc", "", "1", "1/0", "-1/2", "1/-2", "1/2/3", "1/a", "+1/2",
                 " 1/2", "1/2 ")
    for spec in malformed:
        expect_runner_failure(lambda spec=spec: runner.parse_shard(spec), "--shard")


def check_shard_coverage(runner, root):
    names = [
        "profile-reset", "option-editor-edit-latency", "adhoc-marker", "zulu", "alpha",
        "supervised-profile-security", "preset-picker-async-busy-close", "mike", "november",
        "supervised-pattern-b", "config-history-restore-theme", "option-editor-repair-reset",
        "bravo", "kiwi", "echo", "unknown-scenario", "delta", "golf", "hotel", "india",
        "juliet", "lima",
    ]
    ordered = runner.parallel_order(names)
    measured = [name for name in ordered if name in runner.SCENARIO_DURATION_WEIGHTS]
    expected_measured = sorted(measured, key=lambda name: (-runner.scenario_weight(name), name))
    assert measured == expected_measured, measured
    assert len(measured) == sum(name in runner.SCENARIO_DURATION_WEIGHTS for name in names), measured
    for total in (1, 2, 3, 5, 8):
        shards = [runner.shard_scenarios(names, index, total)
                  for index in range(1, total + 1)]
        flattened = [name for shard in shards for name in shard]
        assert len(flattened) == len(names), flattened
        assert set(flattened) == set(names), flattened
        assert len(set(flattened)) == len(names), "shards must not overlap"
        for left in range(total):
            for right in range(left + 1, total):
                assert not (set(shards[left]) & set(shards[right])), (left, right)
        reordered = list(reversed(names))
        assert [runner.shard_scenarios(reordered, index, total)
                for index in range(1, total + 1)] == shards, "shards must be deterministic"
    expect_runner_failure(lambda: runner.shard_scenarios(names, 0, 4), "invalid shard")
    expect_runner_failure(lambda: runner.shard_scenarios(names, 5, 4), "invalid shard")
    expect_runner_failure(lambda: runner.shard_scenarios(names, 1, 0), "invalid shard")


def check_shard_lpt_balance(runner, root):
    legacy = [name for name in runner.select_scenarios(SCENARIOS, "legacy")
              if name != "chooser-boot"]

    def load(shard):
        return sum(runner.scenario_weight(name) for name in shard)

    ordered = runner.parallel_order(legacy)
    modulo = [[] for _ in range(12)]
    for position, name in enumerate(ordered):
        modulo[position % 12].append(name)
    modulo_worst = max(load(shard) for shard in modulo)
    lpt = [runner.shard_scenarios(legacy, index, 12) for index in range(1, 13)]
    lpt_loads = [load(shard) for shard in lpt]
    assert len({name for shard in lpt for name in shard}) == len(legacy), "LPT must not overlap"
    assert {name for shard in lpt for name in shard} == set(legacy), "LPT must cover every legacy scenario"
    assert max(lpt_loads) < modulo_worst, (max(lpt_loads), modulo_worst)
    assert modulo_worst - max(lpt_loads) >= 20.0, (max(lpt_loads), modulo_worst)
    assert max(lpt_loads) - min(lpt_loads) <= 15.0, (min(lpt_loads), max(lpt_loads))

    fixture = [
        "option-editor-edit-latency", "preset-picker-async-busy-close",
        "option-editor-repair-reset", "default-a", "default-b", "default-c",
        "default-d", "default-e", "default-f", "default-g", "default-h", "default-i",
        "default-j",
    ]
    fixture_modulo = [[] for _ in range(4)]
    for position, name in enumerate(runner.parallel_order(fixture)):
        fixture_modulo[position % 4].append(name)
    modulo_fixture_worst = max(load(shard) for shard in fixture_modulo)
    fixture_lpt = [runner.shard_scenarios(fixture, index, 4) for index in range(1, 5)]
    lpt_fixture_worst = max(load(shard) for shard in fixture_lpt)
    assert lpt_fixture_worst < modulo_fixture_worst, (lpt_fixture_worst, modulo_fixture_worst)

    equal_names = ["zulu", "alpha", "mike", "bravo", "kilo", "charlie",
                   "hotel", "echo", "golf", "delta", "juliet", "foxtrot", "lima"]
    equal_sorted = sorted(equal_names)
    equal_shards = [runner.shard_scenarios(equal_names, index, 12)
                    for index in range(1, 13)]
    assert equal_shards[0] == [equal_sorted[0], equal_sorted[12]], equal_shards[0]
    for offset in range(1, 12):
        assert equal_shards[offset] == [equal_sorted[offset]], (offset, equal_shards[offset])
    assert [runner.shard_scenarios(list(reversed(equal_names)), index, 12)
            for index in range(1, 13)] == equal_shards, "equal-weight ties must be deterministic"


def check_slow_scenario_order_names(runner, root):
    present = {os.path.splitext(name)[0] for name in os.listdir(SCENARIOS)
               if name.endswith(".json")}
    missing = [name for name in runner.SLOW_SCENARIO_ORDER if name not in present]
    assert not missing, f"slow-scenario order names missing scenarios: {missing}"
    assert len(runner.SLOW_SCENARIO_ORDER) == len(set(runner.SLOW_SCENARIO_ORDER)), \
        "slow-scenario order must not repeat a scenario"


def baseline_captures():
    return {
        "chooser-boot": {"hashes": ["hash-a", "hash-b"], "text": ["CHOOSER", "focus=0"]},
        "extra": {"hashes": ["hash-c"], "text": ["one line"]},
    }


def check_baseline_round_trip(runner, root):
    path = os.path.join(root, "baselines", "chooser-boot.json")
    captures = baseline_captures()
    runner.write_scene_baseline(path, "chooser-boot", captures)
    loaded = runner.read_scene_baseline(path, "chooser-boot")
    assert loaded == captures
    assert sorted(os.listdir(os.path.dirname(path))) == ["chooser-boot.json"]
    assert runner.baseline_path_for("chooser-boot", {}, os.path.dirname(path)) == path
    explicit = os.path.join(root, "explicit.json")
    runner.write_scene_baseline(explicit, "chooser-boot", captures)
    assert runner.baseline_path_for("chooser-boot", {"chooser-boot": explicit},
                                    os.path.dirname(path)) == explicit
    own = {"chooser-boot": {"hashes": ("hash-a", "hash-b"), "text": ["CHOOSER", "focus=0"]}}
    spec = {"capture": "chooser-boot", "own": "chooser-boot", "addedLines": 0, "frame": "same"}
    runner.check_scene_baseline(own, loaded, spec, "cached baseline")
    different = {"chooser-boot": {"hashes": ["other"], "text": ["CHOOSER", "focus=0"]}}
    expect_runner_failure(lambda: runner.check_scene_baseline(
        different, loaded, spec, "cached baseline"), "frame hash differs from the baseline")


def check_baseline_negative_paths(runner, root):
    missing = os.path.join(root, "missing.json")
    expect_runner_failure(lambda: runner.read_scene_baseline(missing, "chooser-boot"), "missing")
    corrupt = os.path.join(root, "corrupt.json")
    write(corrupt, "{not json")
    expect_runner_failure(lambda: runner.read_scene_baseline(corrupt, "chooser-boot"),
                          "not valid JSON")
    wrong_scenario = os.path.join(root, "wrong-scenario.json")
    runner.write_scene_baseline(wrong_scenario, "other", baseline_captures())
    expect_runner_failure(lambda: runner.read_scene_baseline(wrong_scenario, "chooser-boot"),
                          "is for 'other'")
    wrong_schema = os.path.join(root, "wrong-schema.json")
    write_json(wrong_schema, {"schema": "other", "version": 1, "scenario": "chooser-boot",
                              "captures": baseline_captures()})
    expect_runner_failure(lambda: runner.read_scene_baseline(wrong_schema, "chooser-boot"),
                          "unsupported schema")
    missing_field = os.path.join(root, "missing-field.json")
    write_json(missing_field, {"schema": runner.BASELINE_SCHEMA, "version": 1,
                               "scenario": "chooser-boot", "captures": {}})
    expect_runner_failure(lambda: runner.read_scene_baseline(missing_field, "chooser-boot"),
                          "non-empty object")
    bad_capture = os.path.join(root, "bad-capture.json")
    write_json(bad_capture, {"schema": runner.BASELINE_SCHEMA, "version": 1,
                             "scenario": "chooser-boot",
                             "captures": {"chooser-boot": {"hashes": "not-a-list", "text": []}}})
    expect_runner_failure(lambda: runner.read_scene_baseline(bad_capture, "chooser-boot"),
                          "hashes must be a list of strings")
    malformed_utf8 = os.path.join(root, "malformed-utf8.json")
    os.makedirs(os.path.dirname(malformed_utf8), exist_ok=True)
    with open(malformed_utf8, "wb") as handle:
        handle.write(b'{"schema": "\xff\xfe"}')
    expect_runner_failure(lambda: runner.read_scene_baseline(malformed_utf8, "chooser-boot"),
                          "not valid UTF-8")
    expect_runner_failure(lambda: runner.parse_baseline_files(["not-a-mapping"]), "malformed")
    expect_runner_failure(lambda: runner.parse_baseline_files(["chooser-boot="]), "malformed")
    expect_runner_failure(lambda: runner.parse_baseline_files(["a=one", "a=two"]), "duplicate")


def check_baseline_stale_output(runner, root):
    path = os.path.join(root, "out", "chooser-boot.json")
    write(path, "stale baseline\n")
    runner.clear_baseline_output(path)
    assert not os.path.exists(path), "stale baseline output must be removed"
    runner.clear_baseline_output(path)
    bad = os.path.join(root, "bad.json")
    expect_runner_failure(lambda: runner.write_scene_baseline(bad, "chooser-boot", {}),
                          "non-empty object")
    assert not os.path.exists(bad), "a failed baseline write must not leave output"


def make_scenario(scenarios_dir, name, document):
    write_json(os.path.join(scenarios_dir, f"{name}.json"), document)


def check_baseline_planning(runner, root):
    scenarios_dir = os.path.join(root, "scenarios")
    make_scenario(scenarios_dir, "chooser-boot", {"chooser": {"lastProfile": "david"}})
    make_scenario(scenarios_dir, "chooser-notice-demo", {
        "sceneBaseline": {"scenario": "chooser-boot", "capture": "chooser-boot",
                          "own": "notice", "addedLines": 2, "frame": "differs"}
    })
    make_scenario(scenarios_dir, "plain", {})
    captures = baseline_captures()
    baseline_dir = os.path.join(root, "baselines")
    baseline_path = os.path.join(baseline_dir, "chooser-boot.json")
    runner.write_scene_baseline(baseline_path, "chooser-boot", captures)

    planned, preloaded = runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], True, {}, baseline_dir)
    assert planned == ["chooser-notice-demo"], planned
    assert preloaded == {"chooser-boot": captures}, preloaded

    planned, preloaded = runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], True,
        {"chooser-boot": baseline_path}, None)
    assert planned == ["chooser-notice-demo"], planned
    assert preloaded == {"chooser-boot": captures}, preloaded

    planned, preloaded = runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], True, {}, None)
    assert planned == ["chooser-boot", "chooser-notice-demo"], planned
    assert preloaded == {}, preloaded

    planned, _ = runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo", "chooser-boot", "plain"], False, {}, None)
    assert planned == ["chooser-boot", "chooser-notice-demo", "plain"], planned

    expect_runner_failure(lambda: runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], False, {}, None), "not selected")
    expect_runner_failure(lambda: runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], True, {}, os.path.join(root, "absent")),
        "missing")
    corrupt_dir = os.path.join(root, "corrupt-baselines")
    write(os.path.join(corrupt_dir, "chooser-boot.json"), "{broken")
    expect_runner_failure(lambda: runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], True, {}, corrupt_dir), "not valid JSON")
    utf8_dir = os.path.join(root, "utf8-baselines")
    os.makedirs(utf8_dir, exist_ok=True)
    with open(os.path.join(utf8_dir, "chooser-boot.json"), "wb") as handle:
        handle.write(b'{"schema": "\xff\xfe"}')
    expect_runner_failure(lambda: runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], True, {}, utf8_dir), "not valid UTF-8")
    expect_runner_failure(lambda: runner.plan_scenarios(
        scenarios_dir, ["chooser-notice-demo"], True,
        {"chooser-boot": os.path.join(root, "absent.json")}, None), "missing")


def check_parallel_cached_baseline(runner, root):
    scenarios_dir = os.path.join(root, "scenarios")
    make_scenario(scenarios_dir, "chooser-boot", {"chooser": {"lastProfile": "david"}})
    make_scenario(scenarios_dir, "chooser-notice-demo", {
        "sceneBaseline": {"scenario": "chooser-boot", "capture": "chooser-boot",
                          "own": "notice", "addedLines": 2, "frame": "differs"}
    })
    make_scenario(scenarios_dir, "chooser-notice-second", {
        "sceneBaseline": {"scenario": "chooser-boot", "capture": "chooser-boot",
                          "own": "notice", "addedLines": 2, "frame": "differs"}
    })
    make_scenario(scenarios_dir, "plain", {})
    work_dir = os.path.join(root, "parallel-work")
    os.makedirs(work_dir)
    args = types.SimpleNamespace(
        binary=os.path.join(root, "binary"), fixtures=os.path.join(root, "fixtures"),
        scenarios=scenarios_dir, work_dir=work_dir, timeout=180, capture_dir=None,
        supervisor=None, discard_passed_frames=False, jobs=4, baseline_file=[],
        baseline_dir=None, shard=None)
    calls = []
    original = runner.run_worker

    def fake_worker(worker_args, name, index, baseline_args=(), write_baseline=None):
        calls.append({"name": name, "index": index, "baseline_args": list(baseline_args),
                      "write_baseline": write_baseline})
        if write_baseline is not None:
            runner.write_scene_baseline(write_baseline, name, baseline_captures())
        return 0, (f"[ui-runner] PASS {name} (2 runs, 1.0s, identical scene text and "
                   "persisted files)\n")

    try:
        runner.run_worker = fake_worker
        runner.run_parallel(args, ["plain", "chooser-notice-demo", "chooser-boot",
                                   "chooser-notice-second"])
        names = [call["name"] for call in calls]
        assert names[0] == "chooser-boot", names
        assert names.count("chooser-boot") == 1, names
        assert sorted(names) == ["chooser-boot", "chooser-notice-demo",
                                 "chooser-notice-second", "plain"], names
        baseline_path = os.path.join(work_dir, "baselines", "chooser-boot.json")
        assert os.path.isfile(baseline_path), baseline_path
        assert runner.read_scene_baseline(baseline_path, "chooser-boot") == baseline_captures()
        for call in calls:
            if call["name"] == "chooser-boot":
                assert call["write_baseline"] == baseline_path, call
            else:
                assert "--baseline-dir" in call["baseline_args"], call
                position = call["baseline_args"].index("--baseline-dir")
                assert call["baseline_args"][position + 1] == os.path.dirname(baseline_path), call
        assert len({call["index"] for call in calls}) == len(calls), calls
        with open(os.path.join(work_dir, "results.json"), encoding="utf-8") as handle:
            results = json.load(handle)
        assert set(results) == {"chooser-boot", "chooser-notice-demo",
                                "chooser-notice-second", "plain"}, results
    finally:
        runner.run_worker = original


def check_parallel_baseline_failure_ordering(runner, root):
    scenarios_dir = os.path.join(root, "scenarios")
    make_scenario(scenarios_dir, "chooser-boot", {"chooser": {"lastProfile": "david"}})
    make_scenario(scenarios_dir, "chooser-notice-demo", {
        "sceneBaseline": {"scenario": "chooser-boot", "capture": "chooser-boot",
                          "own": "notice", "addedLines": 2, "frame": "differs"}
    })
    work_dir = os.path.join(root, "parallel-failure-work")
    baseline_path = os.path.join(work_dir, "baselines", "chooser-boot.json")
    write(baseline_path, "stale baseline from an earlier run\n")
    args = types.SimpleNamespace(
        binary=os.path.join(root, "binary"), fixtures=os.path.join(root, "fixtures"),
        scenarios=scenarios_dir, work_dir=work_dir, timeout=180, capture_dir=None,
        supervisor=None, discard_passed_frames=False, jobs=4, baseline_file=[],
        baseline_dir=None, shard=None)
    calls = []
    original = runner.run_worker

    def failing_worker(worker_args, name, index, baseline_args=(), write_baseline=None):
        calls.append(name)
        return 1, ""

    try:
        runner.run_worker = failing_worker
        expect_runner_failure(lambda: runner.run_parallel(args, ["chooser-boot",
                                                                 "chooser-notice-demo"]),
                              "dependent workers were not started")
        assert calls == ["chooser-boot"], calls
        assert not os.path.exists(baseline_path), "a failed generation must not leave a cache"
    finally:
        runner.run_worker = original


def check_worker_root_isolation(runner, root):
    roots = [runner.worker_temp_root(index) for index in range(6)]
    assert len(set(roots)) == len(roots), roots
    for root_path in roots:
        assert os.path.dirname(root_path) == tempfile.gettempdir(), root_path
        assert str(os.getpid()) in os.path.basename(root_path), root_path


def check_scenario_partitions(runner, root):
    legacy = runner.select_scenarios(SCENARIOS, "legacy")
    codec = runner.select_scenarios(SCENARIOS, "codec")
    all_names = sorted(os.path.splitext(name)[0] for name in os.listdir(SCENARIOS)
                       if name.endswith(".json"))
    assert set(legacy) | set(codec) == set(all_names), "legacy and codec must cover all scenarios"
    assert not (set(legacy) & set(codec)), "legacy and codec groups must not overlap"
    assert "chooser-boot" in legacy, "chooser-boot belongs to the legacy group"
    legacy_shards = [runner.shard_scenarios(
        [name for name in legacy if name != "chooser-boot"], index, 12)
        for index in range(1, 13)]
    legacy_flat = [name for shard in legacy_shards for name in shard]
    assert len(legacy_flat) == len(set(legacy_flat)), "legacy shards must not overlap"
    assert set(legacy_flat) == set(legacy) - {"chooser-boot"}, "legacy shards must cover the group"
    assert all("chooser-boot" not in shard for shard in legacy_shards), \
        "chooser-boot belongs only to the baseline target"
    assert runner.parse_shard("4/4") == (4, 4)
    codec_shards = [runner.shard_scenarios(codec, index, 4) for index in range(1, 5)]
    codec_flat = [name for shard in codec_shards for name in shard]
    assert all(codec_shards), "every codec shard must be nonempty"
    assert len(codec_flat) == len(set(codec_flat)), "codec shards must not overlap"
    assert set(codec_flat) == set(codec), "codec shards must cover the codec group"
    assert len(codec) == 23, "expected 23 codec scenarios across four shards"
    assert all("chooser-boot" not in shard for shard in codec_shards), \
        "chooser-boot must not run in the codec shards"
    assert 1 + len(legacy_shards) + len(codec_shards) == 17, \
        "expected 17 UI targets (22 CTest targets total)"
    assert sum(len(shard) for shard in legacy_shards) == len(legacy) - 1
    legacy_loads = [sum(runner.scenario_weight(name) for name in shard)
                    for shard in legacy_shards]
    assert max(legacy_loads) - min(legacy_loads) <= 15.0, legacy_loads


def check_masked_database_canonicalization(runner, root):
    uuid_alpha = "11111111-1111-4111-8111-111111111111"
    uuid_beta = "22222222-2222-4222-8222-222222222222"
    with open(os.path.join(SCENARIOS, "option-editor-save-preset.json"),
              encoding="utf-8") as handle:
        scenario = json.load(handle)
    assert scenario["database"][0].get("canonicalizeUserPresets") is True
    masks = scenario["database"][0]["mask"]
    with open(os.path.join(SCENARIOS, "adhoc-success.json"), encoding="utf-8") as handle:
        playtime_masks = json.load(handle)["database"][0]["mask"]

    def row(uuid, name, threaded, launcher="RetroArch"):
        option_set = (
            '{"schema":"nitropod.preset","version":1,"uuid":"' + uuid + '","name":"' + name +
            '","origin":"user","template":"nes-retroarch","selection":{"core":"fceumm",'
            '"fake_status":"compatible","fceumm.game_genie":"false",'
            '"retroarch.video_threaded":"' + threaded + '"}}')
        return {
            "launcher_label": launcher,
            "name": name,
            "option_set_json": option_set,
            "system": "nes",
            "uuid": uuid,
        }

    def dump(document):
        return json.dumps(document, indent=2, sort_keys=True, ensure_ascii=False) + "\n"

    def document(rows):
        return {
            "ad_hoc_configs": [{"system": "snes"}, {"system": "nes"}],
            "user_presets": rows,
            "user_version": 2,
        }

    golden_rows = [
        row(uuid_alpha, "Alpha", "false"),
        row(uuid_beta, "Beta", "true"),
    ]
    reversed_rows = [copy.deepcopy(golden_rows[1]), copy.deepcopy(golden_rows[0])]
    golden_text = dump(document(golden_rows))
    actual_text = dump(document(reversed_rows))
    original_dump = runner.database_dump_text
    case_index = 0
    absent = object()

    def compare(actual, golden, entry_masks, opt_in=absent):
        nonlocal case_index
        case_index += 1
        case_root = os.path.join(root, f"case-{case_index}")
        fixtures = os.path.join(case_root, "fixtures")
        run_dir = os.path.join(case_root, "run")
        write(os.path.join(fixtures, "golden.json"), golden)
        runner.database_dump_text = lambda path: actual
        entry = {"path": "profile/profile.db", "golden": "golden.json"}
        if entry_masks is not None:
            entry["mask"] = entry_masks
        if opt_in is not absent:
            entry["canonicalizeUserPresets"] = opt_in
        return runner.check_databases(run_dir, fixtures, [entry], {}, "demo")

    try:
        # Opt-in with UUID masks canonicalizes and sorts the reversed masked row order.
        observed = compare(actual_text, golden_text, masks, True)
        masked_dump = observed["profile/profile.db"]["dump"]
        masked_document = json.loads(masked_dump)
        assert [row["name"] for row in masked_document["user_presets"]] == ["Alpha", "Beta"]
        assert all(row["uuid"] == "<UUID>" for row in masked_document["user_presets"])
        assert masked_document["user_presets"][0]["launcher_label"] == "RetroArch"
        assert '"uuid":"<UUID>"' in masked_document["user_presets"][0]["option_set_json"]
        assert masked_document["ad_hoc_configs"] == [{"system": "snes"}, {"system": "nes"}]

        # Same uuid/system/name sorts deterministically by option_set_json, keeping every field.
        same_name = [
            row(uuid_alpha, "Same", "true"),
            row(uuid_beta, "Same", "false"),
        ]
        canonical = json.loads(runner.canonicalize_masked_database_dump(
            dump(document(same_name))))
        assert [entry["option_set_json"] for entry in canonical["user_presets"]] == sorted(
            entry["option_set_json"] for entry in same_name)
        assert all(set(entry) == {"launcher_label", "name", "option_set_json", "system", "uuid"}
                   for entry in canonical["user_presets"])

        # No user_presets rows leaves the canonical document unchanged.
        no_rows = document([])
        assert runner.canonicalize_masked_database_dump(dump(no_rows)) == dump(no_rows)

        # A differing field is still a mismatch after opt-in canonicalization.
        changed = copy.deepcopy(golden_rows)
        changed[0]["launcher_label"] = "OtherLauncher"
        expect_runner_failure(
            lambda: compare(dump(document(changed)), golden_text, masks, True),
            "does not match golden.json")

        # Added and missing rows are still mismatches after opt-in canonicalization.
        extra = copy.deepcopy(golden_rows)
        extra.append(row(uuid_alpha, "Gamma", "false"))
        expect_runner_failure(
            lambda: compare(dump(document(extra)), golden_text, masks, True),
            "does not match golden.json")
        expect_runner_failure(
            lambda: compare(dump(document(golden_rows[:1])), golden_text, masks, True),
            "does not match golden.json")

        # Without the opt-in flag (or with explicit false), masked text stays verbatim and
        # reversed masked row order still mismatches.
        expect_runner_failure(
            lambda: compare(actual_text, golden_text, masks),
            "does not match golden.json")
        expect_runner_failure(
            lambda: compare(actual_text, golden_text, masks, False),
            "does not match golden.json")

        # Without masks the existing order-sensitive comparison is unchanged.
        expect_runner_failure(
            lambda: compare(actual_text, golden_text, None),
            "does not match golden.json")

        # Strict validation of the opt-in flag.
        expect_runner_failure(
            lambda: compare(golden_text, golden_text, masks, "true"),
            "canonicalizeUserPresets must be a boolean")
        expect_runner_failure(
            lambda: compare(golden_text, golden_text, masks, 1),
            "canonicalizeUserPresets must be a boolean")
        expect_runner_failure(
            lambda: compare(golden_text, golden_text, None, True),
            "canonicalizeUserPresets requires a mask")

        # Opting in to a non-JSON masked dump must fail closed, never silently skip parsing.
        play_document = document(golden_rows)
        play_document["play_status"] = [{
            "completed": 0,
            "favorite": 0,
            "lastplayed": "20261215T160534",
            "playcount": 1,
            "playtime_sec": 0,
            "record_path": "Test Game.nes",
            "record_type": "game",
            "system": "nes",
        }]
        play_text = dump(play_document)
        play_entry = {"path": "profile/profile.db", "mask": playtime_masks}
        masked_play = runner.apply_masks(play_text, runner.parse_masks(play_entry), "play")
        assert '"playtime_sec": <PT>' in masked_play
        try:
            runner.canonicalize_masked_database_dump(masked_play)
        except json.JSONDecodeError:
            pass
        else:
            raise AssertionError("canonicalize_masked_database_dump must reject non-JSON text")
        try:
            compare(play_text, play_text, playtime_masks, True)
        except json.JSONDecodeError:
            pass
        else:
            raise AssertionError("opted-in non-JSON masked dump must fail closed")
    finally:
        runner.database_dump_text = original_dump


def check_legacy_masked_database_text_comparison(runner, root):
    with open(os.path.join(SCENARIOS, "adhoc-success.json"), encoding="utf-8") as handle:
        playtime_masks = json.load(handle)["database"][0]["mask"]

    def dump(document):
        return json.dumps(document, indent=2, sort_keys=True, ensure_ascii=False) + "\n"

    def play_row(path="Test Game.nes"):
        return {
            "completed": 0,
            "favorite": 0,
            "lastplayed": "20261215T160534",
            "playcount": 1,
            "playtime_sec": 0,
            "record_path": path,
            "record_type": "game",
            "system": "nes",
        }

    def document(rows):
        return {"play_status": rows, "user_version": 2}

    golden_text = dump(document([play_row()]))
    masked_text = runner.apply_masks(
        golden_text, runner.parse_masks({"path": "profile/profile.db", "mask": playtime_masks}),
        "play")
    assert '"playtime_sec": <PT>' in masked_text
    original_dump = runner.database_dump_text
    case_index = 0

    def compare(actual, golden):
        nonlocal case_index
        case_index += 1
        case_root = os.path.join(root, f"case-{case_index}")
        fixtures = os.path.join(case_root, "fixtures")
        run_dir = os.path.join(case_root, "run")
        write(os.path.join(fixtures, "golden.json"), golden)
        runner.database_dump_text = lambda path: actual
        entry = {
            "path": "profile/profile.db",
            "golden": "golden.json",
            "mask": playtime_masks,
        }
        return runner.check_databases(run_dir, fixtures, [entry], {}, "demo")

    try:
        # Legacy masked non-JSON placeholders keep the exact text-vs-text path and pass.
        observed = compare(golden_text, golden_text)
        assert observed["profile/profile.db"]["dump"] == masked_text

        # Real field and row changes in a legacy masked dump are still detected.
        expect_runner_failure(
            lambda: compare(dump(document([play_row(path="Changed Game.nes")])), golden_text),
            "does not match golden.json")
        expect_runner_failure(
            lambda: compare(dump(document([play_row(), play_row(path="Extra Game.nes")])),
                            golden_text),
            "does not match golden.json")
    finally:
        runner.database_dump_text = original_dump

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
        ("lp_num_threads_default_and_override", check_lp_num_threads_default_and_override),
        ("default_jobs", check_default_jobs),
        ("runs_validation", check_runs_validation),
        ("scenario_runs_policy", check_scenario_runs_policy),
        ("multi_run_divergence", check_multi_run_divergence),
        ("shard_validation", check_shard_validation),
        ("shard_coverage", check_shard_coverage),
        ("shard_lpt_balance", check_shard_lpt_balance),
        ("slow_scenario_order_names", check_slow_scenario_order_names),
        ("baseline_round_trip", check_baseline_round_trip),
        ("baseline_negative_paths", check_baseline_negative_paths),
        ("baseline_stale_output", check_baseline_stale_output),
        ("baseline_planning", check_baseline_planning),
        ("parallel_cached_baseline", check_parallel_cached_baseline),
        ("parallel_baseline_failure_ordering", check_parallel_baseline_failure_ordering),
        ("worker_root_isolation", check_worker_root_isolation),
        ("scenario_partitions", check_scenario_partitions),
        ("masked_database_canonicalization", check_masked_database_canonicalization),
        ("legacy_masked_database_text_comparison", check_legacy_masked_database_text_comparison),
    ]
    failures = 0
    with tempfile.TemporaryDirectory(prefix="esde-runner-check-") as root:
        for name, check in checks:
            case_root = os.path.join(root, name)
            os.makedirs(case_root)
            try:
                check(runner, case_root)
                print(f"[runner-check] PASS {name}")
            except (Exception, SystemExit):  # noqa: BLE001 - the check reports any failure
                failures += 1
                print(f"[runner-check] FAIL {name}")
                traceback.print_exc()
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
