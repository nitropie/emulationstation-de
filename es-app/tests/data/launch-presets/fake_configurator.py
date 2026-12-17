#!/usr/bin/env python3
"""Fake configurator implementing the options/validate/migrate protocol for unit tests."""

import argparse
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


class ConfiguratorArgumentParser(argparse.ArgumentParser):
    def error(self, message):
        emit_error("usage", message)


def parse_arguments(arguments):
    parser = ConfiguratorArgumentParser(prog="fake_configurator.py", add_help=False)
    parser.add_argument("--launcher")
    subparsers = parser.add_subparsers(
        dest="command", required=True, parser_class=ConfiguratorArgumentParser
    )
    for command in ("options", "validate", "migrate"):
        subparser = subparsers.add_parser(command, add_help=False)
        subparser.add_argument("--system", required=True)
        if command != "options":
            subparser.add_argument("--config", required=True)
    return parser.parse_args(arguments)


def log_invocation(command, system):
    path = os.environ.get("FAKE_CONFIGURATOR_LOG")
    if path:
        try:
            with open(path, "a", encoding="utf-8") as handle:
                handle.write(f"{command} {system}\n")
        except OSError as error:
            emit_error("config_error", f"cannot write the invocation log: {error}")


def read_option_set(config_path):
    try:
        option_set_text = Path(config_path).read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as error:
        emit_error("config_error", f"cannot read the option set: {error}")
    try:
        option_set = json.loads(option_set_text)
    except json.JSONDecodeError as error:
        emit_error("config_error", f"invalid option set: {error}")
    if not isinstance(option_set, dict) or not isinstance(
        option_set.get("components"), dict
    ):
        emit_error("config_error", "option set has no components")
    return option_set, option_set_text


def component_entries(option_set):
    entries = []
    for component_id, component in option_set["components"].items():
        if not isinstance(component_id, str) or not component_id:
            emit_error("config_error", "option set has an empty component id")
        if not isinstance(component, dict):
            emit_error("config_error", f"component {component_id!r} is not an object")
        values = component.get("values", {})
        if not isinstance(values, dict):
            emit_error("config_error", f"component {component_id!r} has invalid values")
        version = component.get("version", 1)
        if isinstance(version, bool) or not isinstance(version, int) or version < 1:
            emit_error("config_error", f"component {component_id!r} has an invalid version")
        entries.append((component_id, component, values, version))
    return entries


def main():
    options = parse_arguments(sys.argv[1:])
    system = options.system
    if not isinstance(system, str) or not system:
        emit_error("usage", "missing --system")
    log_invocation(options.command, system)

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

    if options.command == "options":
        descriptor_path = Path(__file__).with_name("configurator-options.json")
        try:
            descriptor = json.loads(descriptor_path.read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
            emit_error("config_error", f"cannot read the descriptor fixture: {error}")
        descriptor["system"] = system
        print(json.dumps(descriptor))
        return 0

    option_set, _ = read_option_set(options.config)
    entries = component_entries(option_set)

    if options.command == "validate":
        overall = "compatible"
        components = []
        for component_id, component, values, version in entries:
            status = values.get("fake_status", "compatible")
            if not isinstance(status, str) or status not in (
                "compatible",
                "upgradable",
                "incompatible",
            ):
                status = "compatible"
            if status == "incompatible":
                overall = "incompatible"
            elif status == "upgradable" and overall == "compatible":
                overall = "upgradable"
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

    if options.command == "migrate":
        for component_id, component, values, version in entries:
            if values.get("fake_status") == "incompatible":
                emit_error("config_error", "the option set is incompatible")
            values.pop("fake_status", None)
            component["version"] = version + 1
        print(json.dumps(option_set))
        return 0

    emit_error("usage", "unknown subcommand")


if __name__ == "__main__":
    sys.exit(main())
