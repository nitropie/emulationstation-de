#!/usr/bin/env python3
"""Fake nitropod configurator implementing the protocol v2 documents for UI tests."""

import json
import os
import sys
import time
from pathlib import Path


def emit_error(code, message, path=None):
    document = {
        "schema": "nitropod.error",
        "version": 1,
        "code": code,
        "message": message,
    }
    if path:
        document["path"] = path
    sys.stderr.write(json.dumps(document) + "\n")
    sys.exit(78)


def find_subcommand(arguments):
    for index, argument in enumerate(arguments):
        if argument in ("options", "presets", "validate", "repair", "run"):
            return index, argument
    return None, None


def option_value(arguments, name):
    if name not in arguments:
        return None
    index = arguments.index(name)
    if index + 1 >= len(arguments):
        return None
    return arguments[index + 1]


def command_delay_ms(command):
    path = Path(__file__).with_name("delay.json")
    if not path.is_file():
        return 0
    try:
        delays = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        emit_error("config_error", f"cannot read the delay fixture: {error}")
    value = delays.get(command, 0) if isinstance(delays, dict) else 0
    if not isinstance(value, (int, float)) or isinstance(value, bool) or value < 0:
        emit_error("config_error", f"invalid delay for {command}")
    return value / 1000.0


def log_invocation(command, system):
    path = os.environ.get("FAKE_CONFIGURATOR_LOG")
    if path:
        try:
            with open(path, "a", encoding="utf-8") as handle:
                handle.write(f"{command} {system}\n")
        except OSError as error:
            emit_error("config_error", f"cannot write the invocation log: {error}")


def read_fixture(name):
    path = Path(__file__).with_name(name)
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        emit_error("config_error", f"cannot read fixture {name}: {error}")


def read_config(config_path):
    if not config_path:
        emit_error("usage", "missing --config")
    try:
        text = Path(config_path).read_text(encoding="utf-8")
        return text, json.loads(text)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        emit_error("config_error", f"invalid preset: {error}")


def problem_for_config(config):
    if not isinstance(config, dict):
        return "unknown-schema", None
    schema = config.get("schema")
    version = config.get("version")
    if schema == "nitropod.preset":
        if isinstance(version, int) and not isinstance(version, bool) and version > 1:
            return "schema-too-new", None
        if version != 1:
            return "unknown-schema", None
        return None, config.get("template")
    return "unknown-schema", None


def apply_selection(document, config):
    selection = config.get("selection", {})
    if not isinstance(selection, dict):
        emit_error("config_error", "preset has no selection object")
    for row in document["rows"]:
        path = row["path"]
        if path in selection:
            row["value"] = selection[path]
            row["explicit"] = True
        else:
            row["value"] = row["default"]
            row["explicit"] = False
    return document


def record_run(arguments, rest, system, config_path, config_text):
    run_log = option_value(arguments, "--run-log")
    if not run_log:
        return
    runtime_dir = os.environ.get("XDG_RUNTIME_DIR", "")
    config_abs = os.path.abspath(config_path)
    runtime_abs = os.path.abspath(runtime_dir) if runtime_dir else ""
    in_runtime = bool(runtime_abs) and (
        config_abs == runtime_abs or config_abs.startswith(runtime_abs + os.sep)
    )
    document = {
        "command": "run",
        "system": system,
        "run_arguments": rest,
        "config_in_runtime": in_runtime,
        "option_set": config_text,
    }
    with open(run_log, "w", encoding="utf-8") as handle:
        json.dump(document, handle, sort_keys=True, indent=2)
        handle.write("\n")


def main():
    arguments = sys.argv[1:]
    index, command = find_subcommand(arguments)
    if command is None:
        if "--emulator" in arguments:
            return 0
        emit_error("usage", "missing subcommand")
    rest = arguments[index + 1 :]
    system = option_value(rest, "--system")
    if not system:
        emit_error("usage", "missing --system")
    log_invocation(command, system)
    delay = command_delay_ms(command)
    if delay > 0:
        time.sleep(delay)

    if system == "slow":
        time.sleep(3)
    elif system == "garbage":
        sys.stdout.write("this is not JSON: {broken")
        return 0
    elif system == "error78":
        emit_error("config_error", "fake configuration error")
    elif system == "nonzero":
        sys.stderr.write("fake diagnostics\n")
        return 2

    if command == "options":
        document = read_fixture("configurator-options.json")
        document["system"] = system
        config_path = option_value(rest, "--config")
        if config_path:
            _text, config = read_config(config_path)
            kind, _template = problem_for_config(config)
            if kind is not None:
                emit_error("unknown_schema_id", "preset is not a supported document")
            apply_selection(document, config)
        print(json.dumps(document))
        return 0

    if command == "presets":
        document = read_fixture("device-presets.json")
        document["system"] = system
        print(json.dumps(document))
        return 0

    config_path = option_value(rest, "--config")
    config_text, config = read_config(config_path)
    kind, template = problem_for_config(config)

    if command == "validate":
        if kind is not None:
            problem = {"path": "$", "kind": kind}
            print(
                json.dumps(
                    {
                        "schema": "nitropod.validate-result",
                        "version": 1,
                        "system": system,
                        "template": None,
                        "status": "incompatible",
                        "problems": [problem],
                    }
                )
            )
            return 0
        selection = config.get("selection", {})
        status = "compatible"
        problems = []
        if isinstance(selection, dict) and selection.get("fake_status") == "incompatible":
            status = "incompatible"
            problems.append(
                {"path": "fake", "kind": "rule-violated", "rule": "fake incompatible"}
            )
        print(
            json.dumps(
                {
                    "schema": "nitropod.validate-result",
                    "version": 1,
                    "system": system,
                    "template": template,
                    "status": status,
                    "problems": problems,
                }
            )
        )
        return 0

    if command == "repair":
        if kind is not None:
            emit_error("unknown_schema_id", "preset is not a supported document")
        selection = config.get("selection", {})
        if not isinstance(selection, dict):
            emit_error("config_error", "preset has no selection object")
        repaired = {}
        for path, value in selection.items():
            if path.startswith("removed.") or value == "removed":
                continue
            if path == "core" and value not in ("fceumm", "nestopia"):
                repaired[path] = "fceumm"
            else:
                repaired[path] = value
        config["selection"] = repaired
        print(json.dumps(config))
        return 0

    if command == "run":
        if "--" not in rest:
            emit_error("usage", "missing -- separator")
        separator = rest.index("--")
        if separator + 1 >= len(rest):
            emit_error("usage", "missing ROM after --")
        record_run(arguments, rest, system, config_path, config_text)
        run_exit = option_value(arguments, "--fake-run-exit")
        try:
            exit_code = int(run_exit) if run_exit is not None else 0
        except ValueError:
            exit_code = 1
        if exit_code == 78:
            message = option_value(arguments, "--fake-run-error") or "fake run configuration error"
            emit_error("config_error", message)
        if exit_code != 0:
            return exit_code
        return 0

    emit_error("usage", "unknown subcommand")


if __name__ == "__main__":
    sys.exit(main())
