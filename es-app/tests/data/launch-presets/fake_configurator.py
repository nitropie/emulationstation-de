#!/usr/bin/env python3
"""Fake nitropod configurator implementing the protocol v2 documents for unit tests."""

import json
import os
import sys
import time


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


def parse_arguments(arguments):
    command = None
    system = None
    config = None
    index = 0
    while index < len(arguments):
        argument = arguments[index]
        if argument == "--launcher":
            if index + 1 >= len(arguments):
                emit_error("usage", "--launcher: expected one argument")
            index += 2
        elif argument in ("options", "presets", "validate", "repair", "run"):
            if command is not None:
                emit_error("usage", f"unrecognized arguments: {argument}")
            command = argument
            index += 1
        elif argument == "--system":
            if index + 1 >= len(arguments):
                emit_error("usage", "--system: expected one argument")
            system = arguments[index + 1]
            index += 2
        elif argument == "--config":
            if index + 1 >= len(arguments):
                emit_error("usage", "--config: expected one argument")
            config = arguments[index + 1]
            index += 2
        else:
            emit_error("usage", f"unrecognized arguments: {argument}")
    if command is None:
        emit_error("usage", "the following arguments are required: command")
    if system is None:
        emit_error("usage", "the following arguments are required: --system")
    if config is not None and command not in ("options", "validate", "repair", "run"):
        emit_error("usage", f"unrecognized arguments: --config for {command}")
    return command, system, config


def log_invocation(command, system):
    path = os.environ.get("FAKE_CONFIGURATOR_LOG")
    if path:
        try:
            with open(path, "a", encoding="utf-8") as handle:
                handle.write(f"{command} {system}\n")
        except OSError as error:
            emit_error("config_error", f"cannot write the invocation log: {error}")


def read_fixture(name):
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), name)
    try:
        with open(path, encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        emit_error("config_error", f"cannot read fixture {name}: {error}")


def read_config(config_path):
    if not config_path:
        emit_error("usage", "missing --config")
    try:
        with open(config_path, encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        emit_error("config_error", f"invalid preset: {error}")


def apply_selection(options, config):
    selection = config.get("selection", {})
    if not isinstance(selection, dict):
        emit_error("config_error", "preset has no selection object")
    for row in options["rows"]:
        path = row["path"]
        if path in selection:
            row["value"] = selection[path]
            row["explicit"] = True
        else:
            row["explicit"] = False
            row["value"] = row["default"]
    return options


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


def main():
    command, system, config_path = parse_arguments(sys.argv[1:])
    if not isinstance(system, str) or not system:
        emit_error("usage", "missing --system")
    log_invocation(command, system)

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
        document = read_fixture("options.json")
        document["system"] = system
        if config_path:
            config = read_config(config_path)
            schema, _ = problem_for_config(config)
            if schema is not None:
                emit_error("unknown_schema_id", "preset is not a supported document")
            apply_selection(document, config)
        print(json.dumps(document))
        return 0

    if command == "presets":
        document = read_fixture(f"presets-{system}.json")
        document["system"] = system
        print(json.dumps(document))
        return 0

    config = read_config(config_path)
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
        if kind is not None:
            emit_error("config_error", f"preset is incompatible: $: {kind}", path="$")
        selection = config.get("selection", {})
        if not isinstance(selection, dict):
            emit_error("invalid_document", "preset has a non-object \"selection\"")
        if selection.get("fake_status") == "incompatible":
            emit_error("config_error",
                       "preset is incompatible: fake: rule-violated (rule fake incompatible)",
                       path="fake")
        return 0

    emit_error("usage", "unknown subcommand")


if __name__ == "__main__":
    sys.exit(main())
