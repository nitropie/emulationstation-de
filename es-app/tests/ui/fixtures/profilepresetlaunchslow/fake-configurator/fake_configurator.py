#!/usr/bin/env python3
"""Fake configurator implementing the options/validate/migrate/run protocol for UI tests."""

import json
import os
import sys
import time
from pathlib import Path


def emit_error(code, message):
    sys.stderr.write(
        json.dumps(
            {
                "schema": "nitropie.configurator.error",
                "version": 1,
                "code": code,
                "message": message,
            }
        )
        + "\n"
    )
    sys.exit(78)


def find_subcommand(arguments):
    for index, argument in enumerate(arguments):
        if argument in ("options", "validate", "migrate", "run"):
            return index, argument
    return None, None


def option_value(arguments, name):
    if name not in arguments:
        return None
    index = arguments.index(name)
    if index + 1 >= len(arguments):
        return None
    return arguments[index + 1]


def log_invocation(command, system):
    path = os.environ.get("FAKE_CONFIGURATOR_LOG")
    if path:
        with open(path, "a", encoding="utf-8") as handle:
            handle.write(f"{command} {system}\n")


def record_run(arguments, rest, system, config_path, option_set_text):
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
        "option_set": option_set_text,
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

    # Slow validation/options so the picker open takes noticeable time.
    if command in ("validate", "options"):
        time.sleep(0.25)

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
        descriptor_path = Path(__file__).with_name("configurator-options.json")
        descriptor = json.loads(descriptor_path.read_text(encoding="utf-8"))
        descriptor["system"] = system
        print(json.dumps(descriptor))
        return 0

    config_path = option_value(rest, "--config")
    if not config_path:
        emit_error("usage", "missing --config")
    try:
        option_set_text = Path(config_path).read_text(encoding="utf-8")
        option_set = json.loads(option_set_text)
    except Exception as error:
        emit_error("config_error", f"invalid option set: {error}")

    if not isinstance(option_set, dict) or not isinstance(
        option_set.get("components"), dict
    ):
        emit_error("config_error", "option set has no components")

    if command == "validate":
        overall = "compatible"
        components = []
        for component_id, component in option_set["components"].items():
            values = component.get("values", {})
            status = values.get("fake_status", "compatible")
            if status not in ("compatible", "upgradable", "incompatible"):
                status = "compatible"
            if status == "incompatible":
                overall = "incompatible"
            elif status == "upgradable" and overall == "compatible":
                overall = "upgradable"
            version = int(component.get("version", 1))
            components.append(
                {
                    "id": component_id,
                    "version": version,
                    "status": status,
                    "targetVersion": version + 1 if status == "upgradable" else None,
                    "reason": "fake incompatible" if status == "incompatible" else None,
                }
            )
        print(
            json.dumps(
                {
                    "schema": "nitropie.configurator.validate-result",
                    "version": 1,
                    "system": system,
                    "status": overall,
                    "components": components,
                }
            )
        )
        return 0

    if command == "migrate":
        for component in option_set["components"].values():
            values = component.get("values", {})
            if values.get("fake_status") == "incompatible":
                emit_error("config_error", "the option set is incompatible")
            values.pop("fake_status", None)
            component["version"] = int(component.get("version", 1)) + 1
        print(json.dumps(option_set))
        return 0

    if command == "run":
        if "--" not in rest:
            emit_error("usage", "missing -- separator")
        separator = rest.index("--")
        if separator + 1 >= len(rest):
            emit_error("usage", "missing ROM after --")
        record_run(arguments, rest, system, config_path, option_set_text)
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
