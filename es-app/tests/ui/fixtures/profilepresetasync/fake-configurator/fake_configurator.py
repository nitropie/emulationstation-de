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


def log_invocation(command, system):
    path = os.environ.get("FAKE_CONFIGURATOR_LOG")
    if path:
        try:
            with open(path, "a", encoding="utf-8") as handle:
                handle.write(f"{command} {system}\n")
        except OSError as error:
            emit_error("config_error", f"cannot write the invocation log: {error}")


def log_completion(command, system, detail=""):
    path = os.environ.get("FAKE_CONFIGURATOR_LOG")
    if path:
        try:
            with open(path, "a", encoding="utf-8") as handle:
                line = f"done {command} {system}"
                if detail:
                    line += f" {detail}"
                handle.write(line + "\n")
        except OSError as error:
            emit_error("config_error", f"cannot write the completion log: {error}")


def invocation_count(command, system):
    path = os.environ.get("FAKE_CONFIGURATOR_LOG")
    if not path:
        return 1
    try:
        with open(path, encoding="utf-8") as handle:
            record = f"{command} {system}"
            return sum(1 for line in handle if line.rstrip("\n") == record)
    except OSError as error:
        emit_error("config_error", f"cannot read the invocation log: {error}")


def selection_detail(config):
    if not isinstance(config, dict):
        return ""
    selection = config.get("selection")
    if not isinstance(selection, dict) or not selection:
        return ""
    values = []
    for key in sorted(selection):
        value = selection[key]
        if isinstance(value, bool):
            text = "true" if value else "false"
        elif value is None:
            text = "null"
        else:
            text = str(value)
        values.append(f"{key}={text}")
    return " ".join(values)



def wait_for_release(name, timeout=10.0):
    marker = Path(__file__).with_name(name)
    deadline = time.monotonic() + timeout
    while not marker.is_dir():
        if time.monotonic() >= deadline:
            emit_error("config_error", f"timed out waiting for release {name}")
        time.sleep(0.01)


def read_fixture(name):
    path = Path(__file__).with_name(name)
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        emit_error("config_error", f"cannot read fixture {name}: {error}")


def safe_template_name(template):
    if not isinstance(template, str) or not template:
        return None
    if any(character not in "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_." for character in template):
        return None
    return template


def options_fixture(template):
    template_name = safe_template_name(template)
    if template_name is not None:
        candidate = Path(__file__).with_name(f"configurator-options-{template_name}.json")
        if candidate.is_file():
            return read_fixture(candidate.name)
    return read_fixture("configurator-options.json")


def delay_seconds(command, config=None):
    path = Path(__file__).with_name("delay.json")
    if not path.is_file():
        return 0
    try:
        delays = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        emit_error("config_error", f"cannot read the delay fixture: {error}")
    if not isinstance(delays, dict):
        emit_error("config_error", "delay fixture is not an object")
    value = delays.get(command, 0)
    if isinstance(value, dict):
        selection = config.get("selection", {}) if isinstance(config, dict) else {}
        if not isinstance(selection, dict):
            selection = {}
        chosen = None
        overrides = value.get("overrides", [])
        if not isinstance(overrides, list):
            emit_error("config_error", f"invalid delay overrides for {command}")
        for override in overrides:
            if not isinstance(override, dict):
                emit_error("config_error", f"invalid delay override for {command}")
            if override.get("path") in selection and selection.get(override.get("path")) == override.get("value"):
                chosen = override.get("ms", value.get("default_ms", 0))
                break
        if chosen is None:
            chosen = value.get("default_ms", 0)
        value = chosen
    if not isinstance(value, (int, float)) or isinstance(value, bool) or value < 0:
        emit_error("config_error", f"invalid delay for {command}")
    return value / 1000.0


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


def problem_message(kind):
    messages = {
        "removed-option": "option is no longer available",
        "value-not-allowed": "value is not allowed",
        "missing-ref": "reference is missing",
        "rule-violated": "rule requirement is not satisfied",
        "schema-too-new": "schema is newer than supported",
        "unknown-schema": "schema is unknown",
        "unknown-template": "template is unknown",
    }
    return messages.get(kind, kind)


def row_problem_json(problem):
    payload = {"kind": problem["kind"], "message": problem_message(problem["kind"])}
    for key in ("rule", "paths", "fix"):
        if key in problem:
            payload[key] = problem[key]
    return payload


def validation_problems(config, template):
    kind, _ = problem_for_config(config)
    if kind is not None:
        return [{"path": "$", "kind": kind}]
    selection = config.get("selection", {})
    if not isinstance(selection, dict):
        emit_error("config_error", "preset has no selection object")
    document = options_fixture(template)
    rows = {row["path"]: row for row in document.get("rows", [])}

    def effective_value(path):
        if path in selection:
            return selection[path]
        row = rows.get(path)
        return row.get("default") if row is not None else None

    problems = []
    for path, value in selection.items():
        if path.startswith("fake_") or path == "fake_status":
            continue
        row = rows.get(path)
        if row is None:
            problem = {"path": path, "kind": "removed-option",
                       "fix": {"kind": "drop"}}
            if value is not None:
                problem["value"] = value
            problems.append(problem)
            continue
        choices = []
        if "choices" in row:
            choices = [choice.get("value") for choice in row.get("choices", [])]
        elif row.get("widget") == "switch":
            choices = [row.get("on"), row.get("off")]
        if choices and value not in choices:
            if path == "core" and isinstance(value, str) and "@" in value:
                prefix = value.split("@", 1)[0]
                candidates = [choice for choice in choices
                              if isinstance(choice, str) and choice.startswith(prefix + "@")]
                target = prefix + "@latest"
                if target not in candidates:
                    target = candidates[0] if candidates else (choices[0] if choices else "fceumm")
                problems.append({
                    "path": path,
                    "kind": "missing-ref",
                    "value": value,
                    "fix": {"kind": "repoint", "to": target},
                })
            else:
                fix = {"kind": "reset"}
                if "default" in row:
                    fix["to"] = row.get("default")
                problems.append({
                    "path": path,
                    "kind": "value-not-allowed",
                    "value": value,
                    "fix": fix,
                })
    rules = document.get("fakeRules", [])
    if not isinstance(rules, list):
        emit_error("config_error", "fakeRules fixture is not an array")
    for rule in rules:
        if not isinstance(rule, dict):
            emit_error("config_error", "fake rule is not an object")
        trigger = rule.get("if", {})
        if not isinstance(trigger, dict) or "path" not in trigger:
            emit_error("config_error", "fake rule has no trigger path")
        if effective_value(trigger["path"]) != trigger.get("equals"):
            continue
        requires = rule.get("requires")
        required_path = None
        if isinstance(requires, dict):
            required_path = requires.get("path") or requires.get("tool")
        if required_path is not None and effective_value(required_path) is not None:
            continue
        target = rule.get("target", required_path)
        problem = {"path": target, "kind": rule.get("kind", "rule-violated")}
        if rule.get("rule"):
            problem["rule"] = rule["rule"]
        if rule.get("paths"):
            problem["paths"] = rule["paths"]
        if rule.get("fix"):
            problem["fix"] = rule["fix"]
        problems.append(problem)
    if selection.get("fake_status") == "incompatible":
        problems.append({"path": "fake", "kind": "rule-violated", "rule": "fake incompatible"})
    return problems


def require_preset_document(config):
    if not isinstance(config, dict):
        emit_error("invalid_document", "preset document is not an object")
    allowed = {"schema", "version", "uuid", "name", "origin", "aliases", "template",
               "selection"}
    unknown = sorted(set(config) - allowed)
    if unknown:
        emit_error("invalid_document", f"preset has an unknown field \"{unknown[0]}\"")
    for key in ("uuid", "name", "origin", "template"):
        value = config.get(key)
        if not isinstance(value, str) or not value:
            emit_error("invalid_document", f"preset has an invalid \"{key}\"")
    if config.get("origin") not in ("user", "device"):
        emit_error("invalid_document", "preset has an invalid \"origin\"")
    if "aliases" in config:
        aliases = config.get("aliases")
        if not isinstance(aliases, list) or any(
                not isinstance(alias, str) or not alias for alias in aliases):
            emit_error("invalid_document", "preset has invalid \"aliases\"")
    selection = config.get("selection")
    if not isinstance(selection, dict):
        emit_error("invalid_document", "preset has a non-object \"selection\"")
    for path, value in selection.items():
        if not isinstance(path, str) or not path:
            emit_error("invalid_document", "preset has an invalid selection path")
        if value is not None and not isinstance(value, str):
            emit_error("invalid_document",
                       f"preset selection value for \"{path}\" is not a string or null")


def incompatible_problem_summary(problems):
    parts = []
    for problem in problems:
        item = f"{problem.get('path')}: {problem.get('kind')}"
        if problem.get("rule"):
            item += f" (rule {problem['rule']})"
        parts.append(item)
    return "preset is incompatible: " + "; ".join(parts)


def effective_value(document, config, path):
    for row in document["rows"]:
        if row["path"] == path:
            return row.get("value")
    if isinstance(config, dict) and isinstance(config.get("selection"), dict):
        return config["selection"].get(path)
    return None


def apply_fake_rules(document, config):
    rules = document.pop("fakeRules", [])
    if not isinstance(rules, list):
        emit_error("config_error", "fakeRules fixture is not an array")
    for rule in rules:
        if not isinstance(rule, dict):
            emit_error("config_error", "fake rule is not an object")
        trigger = rule.get("if", {})
        if not isinstance(trigger, dict) or "path" not in trigger:
            emit_error("config_error", "fake rule has no trigger path")
        if effective_value(document, config, trigger["path"]) != trigger.get("equals"):
            continue
        requires = rule.get("requires")
        required_path = None
        if isinstance(requires, dict):
            required_path = requires.get("path") or requires.get("tool")
        if required_path is not None and effective_value(document, config, required_path) is not None:
            continue
        target = rule.get("target", required_path)
        problem = {}
        for key in ("kind", "rule", "message", "paths", "fix"):
            if key in rule:
                problem[key] = rule[key]
        problem.setdefault("kind", "rule-violated")
        for row in document["rows"]:
            if row["path"] == target:
                row.setdefault("problems", []).append(problem)
                break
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
        config_path = option_value(rest, "--config")
        config = None
        template = None
        if config_path:
            _text, config = read_config(config_path)
            kind, template = problem_for_config(config)
            if kind is not None:
                emit_error("unknown_schema_id", "preset is not a supported document")
        document = options_fixture(template)
        document["system"] = system
        if template is not None:
            document["template"] = template
        if config is not None:
            apply_selection(document, config)
        apply_fake_rules(document, config)
        if config is not None:
            rows = {row["path"]: row for row in document.get("rows", [])}
            for problem in validation_problems(config, template):
                row = rows.get(problem.get("path"))
                if row is None:
                    continue
                payload = row_problem_json(problem)
                existing = row.setdefault("problems", [])
                if any(item.get("kind") == payload["kind"] and
                       item.get("rule") == payload.get("rule") for item in existing):
                    continue
                existing.append(payload)
        detail = selection_detail(config)
        time.sleep(delay_seconds("options", config))
        wait_for_release("release-options")
        print(json.dumps(document))
        sys.stdout.flush()
        log_completion("options", system, detail)
        return 0

    if command == "presets":
        document = read_fixture("device-presets.json")
        document["system"] = system
        time.sleep(delay_seconds("presets"))
        presets_calls = invocation_count("presets", system)
        release_name = ("release-presets" if presets_calls <= 1 else
                        f"release-presets-{presets_calls}")
        wait_for_release(release_name)
        print(json.dumps(document))
        sys.stdout.flush()
        log_completion("presets", system)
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
        problems = validation_problems(config, template)
        status = "incompatible" if problems else "compatible"
        time.sleep(delay_seconds("validate", config))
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
        selection = dict(selection)
        while True:
            working = dict(config)
            working["selection"] = selection
            problems = validation_problems(working, template)
            changed = False
            for problem in problems:
                fix = problem.get("fix")
                if not isinstance(fix, dict):
                    continue
                path = problem.get("path")
                fix_kind = fix.get("kind")
                if fix_kind in ("drop", "reset"):
                    if path in selection:
                        del selection[path]
                        changed = True
                elif fix_kind == "repoint":
                    replacement = fix.get("to")
                    if replacement is not None and selection.get(path) != replacement:
                        selection[path] = replacement
                        changed = True
            if not changed:
                break
        config["selection"] = selection
        time.sleep(delay_seconds("repair", config))
        print(json.dumps(config))
        return 0

    if command == "run":
        if "--" not in rest:
            emit_error("usage", "missing -- separator")
        separator = rest.index("--")
        if separator + 1 >= len(rest):
            emit_error("usage", "missing ROM after --")
        if not isinstance(config, dict):
            emit_error("invalid_document", "preset document is not an object")
        if kind is not None:
            emit_error("config_error", f"preset is incompatible: $: {kind}", path="$")
        require_preset_document(config)
        problems = validation_problems(config, template)
        if problems:
            emit_error("config_error", incompatible_problem_summary(problems),
                       path=problems[0].get("path"))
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
