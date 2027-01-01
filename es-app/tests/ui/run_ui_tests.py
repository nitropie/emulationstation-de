#!/usr/bin/env python3
#  SPDX-License-Identifier: MIT
#
#  ES-DE Frontend
#  run_ui_tests.py
#
#  Runs the native UI scenarios against the real frontend binary and checks the persisted
#  results. See README.md in this directory.

import argparse
import hashlib
import json
import os
import re
import sqlite3
import sys

# The seed/settings CLI entry points need only the modules above. Loading the runner-only
# modules here would add startup cost to every C++ fixture drift-test invocation.
_SEED_OR_SETTINGS_CLI = ("--seed-profile-db" in sys.argv or "--seed-spec" in sys.argv or
                         "--emit-ui-settings" in sys.argv)
if not _SEED_OR_SETTINGS_CLI:
    import atexit
    import base64
    import binascii
    import fcntl
    import select
    import shutil
    import socket
    import stat
    import struct
    import subprocess
    import tempfile
    import threading
    import time
    import urllib.parse
    import xml.etree.ElementTree as ET
    import xml.sax.saxutils
    import zlib

SHUTDOWN_RE = re.compile(r"^\[ui-test\] shutdown-command (\S+)$")

# The exact stored passcode form the frontend and the supervisor share.
PASSCODE_ALGORITHM = "pbkdf2_sha256"
PASSCODE_ITERATIONS = "100000"
PASSCODE_SALT_LENGTH = 16
PASSCODE_KEY_LENGTH = 32


def check_passcode_hash(stored, where):
    """Accepts only pbkdf2_sha256$100000$<16-byte salt>$<32-byte key>."""
    if not isinstance(stored, str):
        fail(f"{where}: passcode.hash must be a string")
    parts = stored.split("$")
    if len(parts) != 4:
        fail(f"{where}: passcode.hash must have four $-separated fields")
    if parts[0] != PASSCODE_ALGORITHM or parts[1] != PASSCODE_ITERATIONS:
        fail(f"{where}: passcode.hash must use {PASSCODE_ALGORITHM} with "
             f"{PASSCODE_ITERATIONS} iterations")
    decoded = []
    for field in parts[2:]:
        try:
            decoded.append(base64.b64decode(field, validate=True))
        except (binascii.Error, ValueError):
            fail(f"{where}: passcode.hash carries a field that is not strict base64")
    if len(decoded[0]) != PASSCODE_SALT_LENGTH or len(decoded[1]) != PASSCODE_KEY_LENGTH:
        fail(f"{where}: passcode.hash must carry a {PASSCODE_SALT_LENGTH}-byte salt and a "
             f"{PASSCODE_KEY_LENGTH}-byte key")
CAPTURE_RE = re.compile(
    r"^\[ui-test\] capture (\S+) frame \d+ \d+x\d+ "
    r"full=([0-9a-f]+) top=([0-9a-f]+) bottom=([0-9a-f]+)$"
)
TEXT_RE = re.compile(r"^\[ui-test\] capture (\S+) text (.*)$")

# The boot-chooser fixture's fixed profile identities and paths. The ids are canonical
# lowercase UUIDv4 values so the strict catalog reader accepts them.
CHOOSER_PROFILES = (
    ("david", "11111111-1111-4111-8111-111111111111"),
    ("dolly", "22222222-2222-4222-8222-222222222222"),
    ("broken", "33333333-3333-4333-8333-333333333333"),
)
CHOOSER_IDS = dict(CHOOSER_PROFILES)
GUEST_PROFILE_ID = "00000000-0000-4000-8000-000000000000"
CHOOSER_NOTICE_KINDS = ("start-failed", "switch-aborted", "switch-interrupted",
                        "session-recovered", "last-profile-unknown")
REQUEST_ID_RE = re.compile(r'"requestId":"[0-9a-f]{32}"')


# ------------------------------------------------------------------ profile database
#
# The UI fixtures keep the Phase 1 JSON metadata and state as seed input, and the harness
# transcodes them into the profile's SQLite database at staging time. Profile mode must never
# see profile.json or profile-state/*.json, so neither is copied into the run directory.
#
# The seeder executes the numbered SQL batches from the shared plan in
# es-app/src/profiles/schema/plan.txt (resolved relative to this runner, or from an explicit
# --schema-root directory). It is also reachable from the command line, so the C++ drift test in
# ProfileSeededFixtureTests.cpp can generate a database through exactly this code:
#
#   run_ui_tests.py --seed-profile-db <out.db> --seed-spec <spec.json-or-fixture-dir>
#
# The payload builder below must match ProfileState::PayloadBuilder byte for byte: compact JSON,
# members sorted by key, no spaces, empty strings written as null, and strings escaped exactly
# like rapidjson's Writer (uppercase \u00XX for control characters).

PROFILE_DB_SEED_CREATED_AT = "2026-01-01T00:00:00Z"
PROFILE_DB_SEED_SUMMARY = "Seeded UI test fixture"
PROFILE_SCHEMA_MAX_USER_VERSION = 2147483647

# The profile schema source lives beside the C++ profile code. The runner resolves it relative to
# this file so command-line seeding works from any working directory; callers may pass an explicit
# schema root directory containing plan.txt and the numbered SQL batches.
PROFILE_SCHEMA_DEFAULT_ROOT = os.path.normpath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "profiles",
                 "schema"))
PROFILE_SCHEMA_PLAN_ENTRY_RE = re.compile(r"^([0-9]{3})_([A-Za-z0-9][A-Za-z0-9_.-]*)[.]sql$")


def load_profile_schema_plan(schema_root=None):
    """Loads and validates the ordered schema batches from plan.txt.

    Mirrors GenerateProfileSchema.cmake: blank lines and comments are allowed; entries must be
    contiguous NNN_name.sql files starting at 001, with no duplicates, missing or empty batches,
    or unlisted SQL files. Returns (latest_version, [(target_version, sql), ...]).
    """
    root = os.path.abspath(schema_root) if schema_root else PROFILE_SCHEMA_DEFAULT_ROOT
    manifest_path = os.path.join(root, "plan.txt")
    if not os.path.isfile(manifest_path):
        fail(f"profile schema plan is missing: {manifest_path}")
    try:
        with open(manifest_path, encoding="utf-8") as handle:
            manifest_text = handle.read()
    except (OSError, UnicodeDecodeError) as error:
        fail(f"cannot read profile schema plan {manifest_path}: {error}")

    entries = []
    for raw_line in manifest_text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        entries.append(line)
    if not entries:
        fail(f"profile schema plan has no batches: {manifest_path}")

    batches = []
    seen_numbers = set()
    seen_files = set()
    for index, entry in enumerate(entries, start=1):
        match = PROFILE_SCHEMA_PLAN_ENTRY_RE.match(entry)
        if match is None:
            fail(f"profile schema plan entry {entry!r} is not a numbered NNN_name.sql batch")
        number = int(match.group(1), 10)
        if number in seen_numbers or entry in seen_files:
            fail(f"profile schema plan has duplicate batch {entry!r}")
        if number != index:
            fail(f"profile schema plan is misordered or missing a batch at position {index}: "
                 f"expected {index}, found {match.group(1)} ({entry!r})")
        seen_numbers.add(number)
        seen_files.add(entry)
        batch_path = os.path.join(root, entry)
        if not os.path.isfile(batch_path):
            fail(f"profile schema batch {entry!r} is missing ({batch_path})")
        try:
            with open(batch_path, encoding="utf-8") as handle:
                batch_text = handle.read()
        except (OSError, UnicodeDecodeError) as error:
            fail(f"cannot read profile schema batch {entry!r}: {error}")
        if not batch_text.strip():
            fail(f"profile schema batch {entry!r} is empty")
        batches.append((number, batch_text))

    for name in sorted(os.listdir(root)):
        candidate = os.path.join(root, name)
        if (name.endswith(".sql") and os.path.isfile(candidate) and
                name not in seen_files):
            fail(f"profile schema directory contains unlisted batch {name!r}")
    return len(batches), batches


_RAPIDJSON_ESCAPES = {
    '"': '\\"',
    '\\': '\\\\',
    '\b': '\\b',
    '\f': '\\f',
    '\n': '\\n',
    '\r': '\\r',
    '\t': '\\t',
}


def rapidjson_quote(text):
    """The exact string encoding rapidjson::Writer<...>::String uses for this text."""
    pieces = ['"']
    for character in text:
        escape = _RAPIDJSON_ESCAPES.get(character)
        if escape is not None:
            pieces.append(escape)
        elif ord(character) < 0x20:
            # rapidjson writes uppercase hex digits here; json.dumps uses lowercase.
            pieces.append(f"\\u{ord(character):04X}")
        else:
            pieces.append(character)
    pieces.append('"')
    return "".join(pieces)


def payload_string(value):
    """PayloadBuilder::setString: an unset or empty value is written as null."""
    if value is None or value == "":
        return "null"
    return rapidjson_quote(value)


def canonical_payload(members):
    """PayloadBuilder::json: compact JSON with its members in byte order."""
    pieces = []
    for key in sorted(members, key=lambda item: item.encode("utf-8")):
        pieces.append(rapidjson_quote(key) + ":" + members[key])
    return "{" + ",".join(pieces) + "}"


def profile_spec_from_documents(metadata, states):
    """Transcodes the Phase 1 JSON metadata and state documents into a seeding spec."""
    spec = {
        "profile_meta": {
            "profile_id": metadata["id"],
            "display_name": metadata["displayName"],
            "avatar_id": metadata["avatar"],
        },
        "play_status": [],
        "system_prefs": [],
        "game_prefs": [],
    }

    for state in states:
        system = state["system"]
        preferences = state.get("systemPreferences", {})
        alternative = preferences.get("alternativeEmulator", "") or ""
        launch_on_other_screen = preferences.get("launchOnOtherScreen", True)
        if not isinstance(launch_on_other_screen, bool):
            fail(f"{system}: launchOnOtherScreen must be a boolean")
        # A row is materialized only when a value differs from the table default.
        if alternative or not launch_on_other_screen:
            spec["system_prefs"].append({
                "system": system,
                "alternative_emulator": alternative,
                "launch_on_other_screen": launch_on_other_screen,
            })

        for entry in state.get("entries", []):
            fields = entry.get("fields", {})
            record = {
                "system": system,
                "record_type": entry.get("type"),
                "record_path": entry.get("path"),
            }
            play_status = {
                "favorite": fields.get("favorite", False),
                "completed": fields.get("completed", False),
                "playcount": fields.get("playcount", 0),
                "playtime_sec": fields.get("playtime", 0),
                "lastplayed": fields.get("lastplayed", "") or "",
            }
            if (play_status["favorite"] or play_status["completed"] or
                    int(play_status["playcount"]) != 0 or
                    int(play_status["playtime_sec"]) != 0 or play_status["lastplayed"]):
                spec["play_status"].append(dict(record, **play_status))

            game_prefs = {
                "hidden": fields.get("hidden", False),
                "hidemetadata": fields.get("hidemetadata", False),
                "collectionsortname": fields.get("collectionsortname", "") or "",
                "screen": fields.get("screen", "") or "",
                "controller": fields.get("controller", "") or "",
                "altemulator": fields.get("altemulator", "") or "",
            }
            if (game_prefs["hidden"] or game_prefs["hidemetadata"] or
                    game_prefs["collectionsortname"] or game_prefs["screen"] or
                    game_prefs["controller"] or game_prefs["altemulator"]):
                spec["game_prefs"].append(dict(record, **game_prefs))

    return spec


def profile_spec_from_fixture(fixture_root, metadata_name):
    """Reads a fixture's profile metadata and its profile-state/*.json seed documents."""
    with open(os.path.join(fixture_root, metadata_name), encoding="utf-8") as handle:
        metadata = json.load(handle)
    states = []
    state_directory = os.path.join(fixture_root, "profile-state")
    if os.path.isdir(state_directory):
        for name in sorted(os.listdir(state_directory)):
            if not name.endswith(".json"):
                continue
            with open(os.path.join(state_directory, name), encoding="utf-8") as handle:
                states.append(json.load(handle))
    return profile_spec_from_documents(metadata, states)


def profile_seed_options(fixture_root):
    """Optional fixture controls for the seeder: schema_version and extra setup SQL.

    profileunresolved raises user_version to 3 on a complete current database, and profileflushfail
    installs the write-failure triggers. Both live in the fixture, not in the frontend.
    """
    path = os.path.join(fixture_root, "seed-options.json")
    if not os.path.isfile(path):
        return {}
    with open(path, encoding="utf-8") as handle:
        return json.load(handle)


def load_seed_spec(path):
    """Loads a seeding spec file, or a fixture directory's JSON metadata and state."""
    if not os.path.exists(path):
        fail(f"the seed spec {path} does not exist")
    if os.path.isdir(path):
        spec = profile_spec_from_fixture(path, "profile.json")
        spec.update(profile_seed_options(path))
        return spec
    try:
        with open(path, encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        fail(f"{path}: cannot load seed spec: {error}")


def _record_type(value, where):
    if value not in ("game", "folder"):
        fail(f"{where}: record_type must be \"game\" or \"folder\"")
    return value


def _nullable_text(connection, value):
    return None if not value else value


def _insert_seed_revision(connection, scope_type, scope_key, payload_json):
    digest = hashlib.sha256(payload_json.encode("utf-8")).hexdigest()
    cursor = connection.execute(
        "INSERT INTO revisions (scope_type, scope_key, parent_rev_id, restored_from, created_at, "
        "source, label, pinned, summary, payload_json, payload_sha256) "
        "VALUES (?, ?, NULL, NULL, ?, 'seed', NULL, 0, ?, ?, ?)",
        (scope_type, scope_key, PROFILE_DB_SEED_CREATED_AT, PROFILE_DB_SEED_SUMMARY,
         payload_json, digest))
    connection.execute(
        "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) VALUES (?, ?, ?)",
        (scope_type, scope_key, cursor.lastrowid))


HISTORY_SCOPES = ("profile_meta", "ui_settings", "system_prefs", "game_prefs", "collection",
                   "game_launch")
HISTORY_SOURCES = ("seed", "migration", "ui", "emulator_exit", "rollback")
HISTORY_CREATED_AT_RE = re.compile(r"^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$")


def _insert_history_revision(connection, heads, entry, where):
    """Appends one explicit revision and moves its scope head, chaining the previous head.

    `heads` maps (scope_type, scope_key) to the last rev_id written for that scope. A history
    entry therefore extends its own chain; entries of different scopes never interfere.
    """
    if not isinstance(entry, dict):
        fail(f"{where}: every history entry must be an object")
    unknown = set(entry) - {"scope", "key", "source", "summary", "created_at", "payload",
                            "label", "pinned"}
    if unknown:
        fail(f"{where}: unknown history keys: {sorted(unknown)}")
    for name in ("scope", "source", "summary", "created_at", "payload"):
        if name not in entry:
            fail(f"{where}: history entry needs {name}")
    scope_type = entry["scope"]
    if scope_type not in HISTORY_SCOPES:
        fail(f"{where}: history scope must be one of {list(HISTORY_SCOPES)}")
    source = entry["source"]
    if source not in HISTORY_SOURCES:
        fail(f"{where}: history source must be one of {list(HISTORY_SOURCES)}")
    key = entry.get("key", "")
    if not isinstance(key, str):
        fail(f"{where}: history key must be a string")
    summary = entry["summary"]
    if not isinstance(summary, str) or not summary:
        fail(f"{where}: history summary must be a non-empty string")
    created_at = entry["created_at"]
    if not isinstance(created_at, str) or not HISTORY_CREATED_AT_RE.match(created_at):
        fail(f"{where}: history created_at must be a UTC YYYY-MM-DDTHH:MM:SSZ timestamp")
    payload_json = entry["payload"]
    if not isinstance(payload_json, str):
        fail(f"{where}: history payload must be a JSON string")
    if payload_json == "@head":
        parent_key = (scope_type, key)
        head = heads.get(parent_key)
        if head is None:
            fail(f"{where}: a history entry for {scope_type}/{key!r} has no head to copy")
        row = connection.execute("SELECT payload_json FROM revisions WHERE rev_id = ?",
                                 (head,)).fetchone()
        payload_json = row[0]
    label = entry.get("label")
    if label is not None and not isinstance(label, str):
        fail(f"{where}: history label must be a string")
    pinned = entry.get("pinned", False)
    if not isinstance(pinned, bool):
        fail(f"{where}: history pinned must be a boolean")

    digest = hashlib.sha256(payload_json.encode("utf-8")).hexdigest()
    parent = heads.get((scope_type, key))
    cursor = connection.execute(
        "INSERT INTO revisions (scope_type, scope_key, parent_rev_id, restored_from, created_at, "
        "source, label, pinned, summary, payload_json, payload_sha256) "
        "VALUES (?, ?, ?, NULL, ?, ?, ?, ?, ?, ?, ?)",
        (scope_type, key, parent, created_at, source, label, int(pinned), summary, payload_json,
         digest))
    rev_id = cursor.lastrowid
    if parent is None:
        connection.execute(
            "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) VALUES (?, ?, ?)",
            (scope_type, key, rev_id))
    else:
        connection.execute(
            "UPDATE scope_heads SET active_rev_id = ? WHERE scope_type = ? AND scope_key = ?",
            (rev_id, scope_type, key))
    heads[(scope_type, key)] = rev_id


def seed_profile_database(path, spec, schema_root=None):
    """Creates a cleanly checkpointed profile.db from the shared schema plan.

    The default version is the latest batch in the plan. A schema_version within the plan seeds
    the matching batch prefix; a future schema_version stamps that version on the complete current
    schema (profileunresolved). Every seeded profile_meta, system_prefs and game_prefs row gets
    exactly one seed revision and one scope head, in a deterministic order: profile_meta first,
    then the system preferences by system, then the game preferences by (system, record_type,
    record_path). play_status is unversioned. The database is left in WAL mode with the WAL
    checked in and truncated, so a read-write open of the same bytes does not rewrite the header
    and no side file remains.
    """
    if not isinstance(spec, dict):
        fail(f"{path}: the seeding spec must be a JSON object")
    profile_meta = spec.get("profile_meta")
    if not isinstance(profile_meta, dict):
        fail(f"{path}: the seeding spec needs a profile_meta object")

    latest_schema_version, schema_batches = load_profile_schema_plan(schema_root)
    schema_version = spec.get("schema_version", latest_schema_version)
    if (isinstance(schema_version, bool) or not isinstance(schema_version, int) or
            schema_version < 1 or schema_version > PROFILE_SCHEMA_MAX_USER_VERSION):
        fail(f"{path}: schema_version must be a positive integer in the SQLite user_version "
             f"range 1..{PROFILE_SCHEMA_MAX_USER_VERSION}")
    schema_prefix = [(version, sql) for version, sql in schema_batches
                     if version <= schema_version]
    setup_sql = spec.get("setup_sql", [])
    if not isinstance(setup_sql, list) or not all(isinstance(item, str) for item in setup_sql):
        fail(f"{path}: setup_sql must be a list of SQL statements")
    post_setup_sql = spec.get("post_setup_sql", [])
    if (not isinstance(post_setup_sql, list) or
            not all(isinstance(item, str) for item in post_setup_sql)):
        fail(f"{path}: post_setup_sql must be a list of SQL statements")

    for suffix in ("", "-wal", "-shm", "-journal"):
        candidate = path + suffix
        if os.path.exists(candidate):
            os.remove(candidate)
    directory = os.path.dirname(path)
    if directory:
        os.makedirs(directory, exist_ok=True)

    connection = sqlite3.connect(path, isolation_level=None)
    seeded = False
    try:
        mode = connection.execute("PRAGMA journal_mode = WAL").fetchone()
        if mode is None or mode[0] != "wal":
            fail(f"{path}: could not switch the seeded database to WAL")
        connection.execute("PRAGMA foreign_keys = ON")
        try:
            for _, batch_sql in schema_prefix:
                connection.executescript(batch_sql)
        except sqlite3.Error as error:
            fail(f"{path}: cannot apply the profile schema batches: {error}")
        connection.execute(f"PRAGMA user_version = {schema_version}")
        stamp = connection.execute("PRAGMA user_version").fetchone()
        if stamp is None or stamp[0] != schema_version:
            fail(f"{path}: could not record schema_version {schema_version}; SQLite reported "
                 f"{None if stamp is None else stamp[0]}")

        connection.execute(
            "INSERT INTO profile_meta (profile_id, display_name, avatar_id) VALUES (?, ?, ?)",
            (profile_meta["profile_id"], profile_meta["display_name"],
             profile_meta["avatar_id"]))
        _insert_seed_revision(
            connection, "profile_meta", "",
            canonical_payload({
                "avatar_id": payload_string(profile_meta["avatar_id"]),
                "display_name": payload_string(profile_meta["display_name"]),
                "profile_id": payload_string(profile_meta["profile_id"]),
            }))

        for entry in sorted(spec.get("system_prefs", []),
                            key=lambda item: item["system"].encode("utf-8")):
            system = entry["system"]
            alternative = entry.get("alternative_emulator", "") or ""
            launch = entry.get("launch_on_other_screen", True)
            if not isinstance(launch, bool):
                fail(f"{path}: launch_on_other_screen for {system} must be a boolean")
            connection.execute(
                "INSERT INTO system_prefs (system, alternative_emulator, "
                "launch_on_other_screen) VALUES (?, ?, ?)",
                (system, _nullable_text(connection, alternative), int(launch)))
            _insert_seed_revision(
                connection, "system_prefs", system,
                canonical_payload({
                    "alternative_emulator": payload_string(alternative),
                    "launch_on_other_screen": "true" if launch else "false",
                }))

        for entry in sorted(spec.get("game_prefs", []),
                            key=lambda item: (item["system"].encode("utf-8"),
                                              item["record_type"].encode("utf-8"),
                                              item["record_path"].encode("utf-8"))):
            system = entry["system"]
            record_type = _record_type(entry.get("record_type"), path)
            record_path = entry["record_path"]
            hidden = entry.get("hidden", False)
            hidemetadata = entry.get("hidemetadata", False)
            collectionsortname = entry.get("collectionsortname", "") or ""
            screen = entry.get("screen", "") or ""
            controller = entry.get("controller", "") or ""
            altemulator = entry.get("altemulator", "") or ""
            connection.execute(
                "INSERT INTO game_prefs (system, record_type, record_path, hidden, hidemetadata, "
                "collectionsortname, screen, controller, altemulator) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                (system, record_type, record_path, int(bool(hidden)), int(bool(hidemetadata)),
                 _nullable_text(connection, collectionsortname),
                 _nullable_text(connection, screen),
                 _nullable_text(connection, controller),
                 _nullable_text(connection, altemulator)))
            _insert_seed_revision(
                connection, "game_prefs", f"{system}:{record_type}:{record_path}",
                canonical_payload({
                    "altemulator": payload_string(altemulator),
                    "collectionsortname": payload_string(collectionsortname),
                    "controller": payload_string(controller),
                    "hidden": "true" if hidden else "false",
                    "hidemetadata": "true" if hidemetadata else "false",
                    "screen": payload_string(screen),
                }))

        for entry in sorted(spec.get("play_status", []),
                            key=lambda item: (item["system"].encode("utf-8"),
                                              item["record_type"].encode("utf-8"),
                                              item["record_path"].encode("utf-8"))):
            system = entry["system"]
            record_type = _record_type(entry.get("record_type"), path)
            record_path = entry["record_path"]
            favorite = bool(entry.get("favorite", False))
            completed = bool(entry.get("completed", False))
            playcount = int(entry.get("playcount", 0))
            playtime_sec = int(entry.get("playtime_sec", 0))
            lastplayed = entry.get("lastplayed", "") or ""
            connection.execute(
                "INSERT INTO play_status (system, record_type, record_path, favorite, completed, "
                "playcount, playtime_sec, lastplayed) VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                (system, record_type, record_path, int(favorite), int(completed), playcount,
                 playtime_sec, _nullable_text(connection, lastplayed)))

        # The ui_settings scope is versioned. When a fixture pre-seeds it, the rows and the head
        # payload are supplied together so a profile start is a no-op: the payload is the exact
        # canonical non-default form the C++ store builds.
        ui_settings = spec.get("ui_settings", [])
        if not isinstance(ui_settings, list):
            fail(f"{path}: ui_settings must be a list")
        if ui_settings or "ui_settings_payload" in spec:
            payload_text = spec.get("ui_settings_payload", "{}")
            if not isinstance(payload_text, str):
                fail(f"{path}: a ui_settings seed needs ui_settings_payload")
            for entry in sorted(ui_settings, key=lambda item: item["key"].encode("utf-8")):
                if set(entry) != {"key", "type", "value"}:
                    fail(f"{path}: every ui_settings entry needs exactly key, type and value")
                if entry["type"] not in ("bool", "int", "float", "string"):
                    fail(f"{path}: ui_settings {entry['key']!r} has an invalid type")
                connection.execute(
                    "INSERT INTO ui_settings (key, value_type, value_text) VALUES (?, ?, ?)",
                    (entry["key"], entry["type"], entry["value"]))
            _insert_seed_revision(connection, "ui_settings", "", payload_text)

        # Explicit history entries. Absent means the seeder takes none of this path, so
        # a fixture without `history` seeds byte-identically to before the feature existed.
        history = spec.get("history", [])
        if not isinstance(history, list):
            fail(f"{path}: history must be a list")
        heads = {}
        for row in connection.execute(
                "SELECT scope_type, scope_key, active_rev_id FROM scope_heads"):
            heads[(row[0], row[1])] = row[2]
        for entry in history:
            _insert_history_revision(connection, heads, entry, path)

        # Fixture-only SQL, such as the write-failure trigger of profileflushfail, runs after the
        # seed rows and before the checkpoint.
        for statement in setup_sql:
            connection.execute(statement)

        # A trigger that must not fire while the seed rows are written is installed afterwards.
        for statement in post_setup_sql:
            connection.execute(statement)

        # The WAL must be checked in before the last connection closes, so the file on disk is
        # complete, already carries the WAL header and has no side files. Some SQLite builds keep
        # an empty -wal/-shm after the last close, so they are removed once the checkpoint proves
        # that no frame is left behind.
        checkpoint = connection.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchone()
        if checkpoint is None or checkpoint[0] != 0 or checkpoint[1] != 0:
            fail(f"{path}: the seeding WAL was not fully checked in: {checkpoint}")
        seeded = True
    finally:
        connection.close()
        if not seeded:
            for suffix in ("", "-wal", "-shm", "-journal"):
                candidate = path + suffix
                if os.path.exists(candidate):
                    os.remove(candidate)

    wal = path + "-wal"
    if os.path.exists(wal) and os.path.getsize(wal) != 0:
        fail(f"{path}: seeding left a non-empty write-ahead log")
    for suffix in ("-wal", "-shm", "-journal"):
        candidate = path + suffix
        if os.path.exists(candidate):
            os.remove(candidate)


def seed_cli(argv):
    parser = argparse.ArgumentParser(description="Seed a profile.db from a UI fixture")
    parser.add_argument("--seed-profile-db", required=True)
    parser.add_argument("--seed-spec", required=True)
    parser.add_argument("--schema-root",
                        help="directory containing plan.txt and the numbered SQL batches; defaults "
                             "to es-app/src/profiles/schema relative to this script")
    args = parser.parse_args(argv)
    seed_profile_database(args.seed_profile_db, load_seed_spec(args.seed_spec),
                          args.schema_root)


def settings_cli(argv):
    """Prints the canonical ui_settings payload a seed produces, for the C++ drift test."""
    parser = argparse.ArgumentParser(description="Emit the canonical ui_settings payload")
    parser.add_argument("--emit-ui-settings", required=True,
                        help="a JSON array of {name,type,value} seed entries")
    args = parser.parse_args(argv)
    print(canonical_ui_payload(seed_ui_settings(json.loads(args.emit_ui_settings))))


# The canonical dump of a profile database, for the `database` scenario expectation.
PROFILE_DB_DUMP_TABLES = (
    ("profile_meta", "profile_id, display_name, avatar_id", "profile_id"),
    ("play_status",
     "system, record_type, record_path, favorite, completed, playcount, playtime_sec, lastplayed",
     "system, record_type, record_path"),
    ("system_prefs", "system, alternative_emulator, launch_on_other_screen", "system"),
    ("game_prefs",
     "system, record_type, record_path, hidden, hidemetadata, collectionsortname, screen, "
     "controller, altemulator",
     "system, record_type, record_path"),
    ("ui_settings", "key, value_type, value_text", "key"),
    ("scope_heads", "scope_type, scope_key, active_rev_id", "scope_type, scope_key"),
    ("revisions",
     "rev_id, scope_type, scope_key, parent_rev_id, restored_from, created_at, source, label, "
     "pinned, summary, payload_json, payload_sha256",
     "rev_id"),
    ("user_presets", "uuid, name, system, launcher_label, option_set_json", "uuid"),
    ("user_game_defaults", "system, game_key, preset_uuid, ad_hoc", "system, game_key"),
    ("user_system_defaults", "system, preset_uuid", "system"),
    ("ad_hoc_configs", "system, game_key, option_set_json, source_preset_uuid",
     "system, game_key"),
)


def open_database_snapshot(path):
    """Opens a profile database read-only without letting SQLite create a side file.

    A cleanly checkpointed WAL database has no -wal (or an empty one) and is read as an immutable
    snapshot, exactly like ProfileDatabase's read-only mode.
    """
    if not os.path.isfile(path):
        fail(f"the profile database {path} was not written")
    wal = path + "-wal"
    immutable = not os.path.exists(wal) or os.path.getsize(wal) == 0
    uri = "file:" + urllib.parse.quote(path) + ("?immutable=1" if immutable else "?mode=ro")
    try:
        connection = sqlite3.connect(uri, uri=True)
    except sqlite3.Error as error:
        fail(f"cannot open {path} read-only: {error}")
    connection.row_factory = sqlite3.Row
    return connection


def database_dump_text(path):
    """The canonical dump document: sorted keys, indent 2, a trailing newline."""
    latest_schema_version, _ = load_profile_schema_plan()
    connection = open_database_snapshot(path)
    try:
        quick_check = connection.execute("PRAGMA quick_check").fetchall()
        if [tuple(row) for row in quick_check] != [("ok",)]:
            fail(f"{path}: PRAGMA quick_check reported {[tuple(row) for row in quick_check]}")
        version = connection.execute("PRAGMA user_version").fetchone()[0]
        if version != latest_schema_version:
            fail(f"{path}: user_version is {version}, expected {latest_schema_version}")
        foreign_keys = connection.execute("PRAGMA foreign_key_check").fetchall()
        if foreign_keys:
            fail(f"{path}: PRAGMA foreign_key_check reported "
                 f"{[tuple(row) for row in foreign_keys]}")

        document = {"user_version": version}
        for table, columns, order in PROFILE_DB_DUMP_TABLES:
            rows = connection.execute(
                f"SELECT {columns} FROM {table} ORDER BY {order}").fetchall()
            document[table] = [dict(row) for row in rows]
    finally:
        connection.close()

    # The clock is the only non-deterministic input, so every revision timestamp is masked.
    for revision in document["revisions"]:
        revision["created_at"] = "<TS>"
    return json.dumps(document, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def canonicalize_masked_database_dump(text):
    """Sorts masked user_presets rows by stable fields so random UUIDv4 order cannot flake.

    Only database expectations that opt in via canonicalizeUserPresets call this, and only when
    masks are present. Their masked text must be valid JSON; every field and all other table
    ordering is preserved. Legacy masked dumps are never passed here.
    """
    document = json.loads(text)
    rows = document.get("user_presets")
    if isinstance(rows, list):
        rows.sort(key=lambda row: (
            row.get("uuid", ""),
            row.get("system", ""),
            row.get("name", ""),
            row.get("option_set_json", ""),
        ))
    return json.dumps(document, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def database_file_state(path):
    """The bytes and side files of a profile database, for an `unchanged` assertion."""
    if not os.path.isfile(path):
        fail(f"the profile database {path} was not written")
    with open(path, "rb") as handle:
        digest = hashlib.sha256(handle.read()).hexdigest()
    return {
        "sha256": digest,
        "sideFiles": sorted(name for name in ("-wal", "-shm", "-journal")
                            if os.path.exists(path + name)),
    }


def check_databases(run_dir, fixture_root, entries, baselines, label):
    """Checks the `database` expectations of one run and returns the observed state."""
    observed = {}
    if not isinstance(entries, list):
        fail(f"{label}: database must be a list of expectations")
    for entry in entries:
        if not isinstance(entry, dict) or "path" not in entry:
            fail(f"{label}: every database expectation needs a path")
        if "golden" not in entry and not entry.get("unchanged"):
            fail(f"{label}: a database expectation needs a golden or unchanged: true")
        canonicalize_user_presets = entry.get("canonicalizeUserPresets", False)
        if not isinstance(canonicalize_user_presets, bool):
            fail(f"{entry['path']}: canonicalizeUserPresets must be a boolean")
        if canonicalize_user_presets and "mask" not in entry:
            fail(f"{entry['path']}: canonicalizeUserPresets requires a mask")
        if canonicalize_user_presets and "golden" not in entry:
            fail(f"{entry['path']}: canonicalizeUserPresets requires a golden database expectation")
        path = os.path.join(run_dir, entry["path"])
        state = {}
        if "userVersion" in entry:
            expected_version = entry["userVersion"]
            if (isinstance(expected_version, bool) or
                    not isinstance(expected_version, int) or expected_version < 0):
                fail(f"{label}: database userVersion must be a non-negative integer")
            connection = open_database_snapshot(path)
            try:
                actual_version = connection.execute("PRAGMA user_version").fetchone()[0]
            finally:
                connection.close()
            if actual_version != expected_version:
                fail(f"{entry['path']} has user_version {actual_version}, expected "
                     f"{expected_version}")
            state["userVersion"] = actual_version
        if "golden" in entry:
            text = database_dump_text(path)
            with open(os.path.join(fixture_root, entry["golden"]), encoding="utf-8") as handle:
                expected = handle.read()
            masks = parse_masks(entry)
            if masks:
                text = apply_masks(text, masks, f"{entry['path']} (actual)")
                expected = apply_masks(expected, masks, f"{entry['golden']} (golden)")
                if canonicalize_user_presets:
                    text = canonicalize_masked_database_dump(text)
                    expected = canonicalize_masked_database_dump(expected)
            if text != expected:
                print(text)
                fail(f"{entry['path']} does not match {entry['golden']}")
            state["dump"] = text
        if entry.get("unchanged"):
            if entry["path"] not in baselines:
                fail(f"{label}: no staging snapshot for {entry['path']}")
            actual = database_file_state(path)
            if actual != baselines[entry["path"]]:
                fail(f"{entry['path']} changed although the scenario expects it untouched: "
                     f"{baselines[entry['path']]} -> {actual}")
            state["unchanged"] = actual
        observed[entry["path"]] = state
    return observed


def snapshot_file_identity(path):
    st = os.lstat(path)
    if not stat.S_ISREG(st.st_mode):
        fail(f"the pre-upgrade snapshot {path} is not a regular file")
    with open(path, "rb") as handle:
        digest = hashlib.sha256(handle.read()).hexdigest()
    return {
        "dev": st.st_dev,
        "ino": st.st_ino,
        "mode": stat.S_IMODE(st.st_mode),
        "size": st.st_size,
        "sha256": digest,
    }


def check_pre_upgrade_snapshot(run_dir, expectation, label):
    """Independently opens the retained pre-upgrade snapshot and checks its content."""
    if not isinstance(expectation, dict) or "path" not in expectation:
        fail(f"{label}: preUpgradeSnapshot needs a path")
    path = os.path.join(run_dir, expectation["path"])
    if expectation.get("absent"):
        if os.path.exists(path):
            fail(f"{label}: {expectation['path']} exists although the scenario expects it absent")
        return {"absent": True}, None
    if not os.path.isfile(path):
        fail(f"{label}: the pre-upgrade snapshot {expectation['path']} is missing")
    identity = snapshot_file_identity(path)
    if "mode" in expectation:
        mode = expectation["mode"]
        if isinstance(mode, str):
            try:
                expected_mode = int(mode, 8)
            except ValueError:
                fail(f"{label}: preUpgradeSnapshot mode {mode!r} is not octal")
        elif isinstance(mode, int) and not isinstance(mode, bool):
            expected_mode = mode
        else:
            fail(f"{label}: preUpgradeSnapshot mode must be an octal string or integer")
        if identity["mode"] != expected_mode:
            fail(f"{label}: the pre-upgrade snapshot mode is {oct(identity['mode'])}, expected "
                 f"{oct(expected_mode)}")

    connection = open_database_snapshot(path)
    try:
        integrity = connection.execute("PRAGMA integrity_check").fetchall()
        if [tuple(row) for row in integrity] != [("ok",)]:
            fail(f"{label}: snapshot integrity_check reported {[tuple(row) for row in integrity]}")
        version = connection.execute("PRAGMA user_version").fetchone()[0]
        if "userVersion" in expectation and version != expectation["userVersion"]:
            fail(f"{label}: snapshot user_version is {version}, expected "
                 f"{expectation['userVersion']}")
        tables = {row[0] for row in connection.execute(
            "SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'")}
        for table in expectation.get("requiredTables", []):
            if not isinstance(table, str) or not table:
                fail(f"{label}: preUpgradeSnapshot requiredTables entries must be strings")
            if table not in tables:
                fail(f"{label}: snapshot is missing required table {table}")
        for table in expectation.get("absentTables", []):
            if not isinstance(table, str) or not table:
                fail(f"{label}: preUpgradeSnapshot absentTables entries must be strings")
            if table in tables:
                fail(f"{label}: snapshot unexpectedly contains table {table}")
        queries = expectation.get("queries", [])
        if not isinstance(queries, list):
            fail(f"{label}: preUpgradeSnapshot queries must be a list")
        observed_queries = []
        for query in queries:
            if (not isinstance(query, dict) or set(query) != {"sql", "value"} or
                    not isinstance(query["sql"], str) or not query["sql"]):
                fail(f"{label}: every preUpgradeSnapshot query needs sql and value")
            row = connection.execute(query["sql"]).fetchone()
            if row is None:
                fail(f"{label}: snapshot query returned no row: {query['sql']}")
            if row[0] != query["value"]:
                fail(f"{label}: snapshot query {query['sql']!r} returned {row[0]!r}, "
                     f"expected {query['value']!r}")
            observed_queries.append({"sql": query["sql"], "value": row[0]})
    finally:
        connection.close()
    summary = {
        "userVersion": version,
        "mode": f"{identity['mode']:04o}",
        "size": identity["size"],
        "sha256": identity["sha256"],
        "queries": observed_queries,
    }
    return summary, identity


def launch_action_path(run_dir, relative, label):
    if not isinstance(relative, str) or not relative or "\0" in relative or os.path.isabs(relative):
        fail(f"{label}: launchActions path must be a non-empty relative string")
    root = os.path.abspath(run_dir)
    path = os.path.abspath(os.path.join(root, relative))
    if os.path.commonpath([root, path]) != root or path == root:
        fail(f"{label}: launchActions path escapes the run directory: {relative!r}")
    return path


def apply_launch_actions(run_dir, actions, when, launch_index, label):
    if actions is None:
        return
    if not isinstance(actions, list):
        fail(f"{label}: launchActions must be a list")
    for action in actions:
        if (not isinstance(action, dict) or set(action) - {"launch", "when", "writeFiles",
                                                          "remove"}):
            fail(f"{label}: launchActions entries need launch, when and writeFiles or remove")
        number = action.get("launch")
        action_when = action.get("when")
        if isinstance(number, bool) or not isinstance(number, int) or number < 1:
            fail(f"{label}: launchActions launch must be a positive integer")
        if action_when not in ("before", "after"):
            fail(f"{label}: launchActions when must be before or after")
        operations = [name for name in ("writeFiles", "remove") if name in action]
        if len(operations) != 1:
            fail(f"{label}: a launchActions entry needs exactly one of writeFiles or remove")
        if operations[0] == "writeFiles":
            files = action["writeFiles"]
            if not isinstance(files, dict) or not files:
                fail(f"{label}: launchActions writeFiles must be a non-empty object")
            for relative, content in files.items():
                launch_action_path(run_dir, relative, label)
                if not isinstance(content, str):
                    fail(f"{label}: launchActions writeFiles content must be a string")
        else:
            removals = action["remove"]
            if not isinstance(removals, list) or not removals:
                fail(f"{label}: launchActions remove must be a non-empty list")
            for relative in removals:
                launch_action_path(run_dir, relative, label)
        if number != launch_index or action_when != when:
            continue
        if operations[0] == "writeFiles":
            for relative, content in action["writeFiles"].items():
                path = launch_action_path(run_dir, relative, label)
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "w", encoding="utf-8") as handle:
                    handle.write(content)
        else:
            for relative in action["remove"]:
                path = launch_action_path(run_dir, relative, label)
                if not os.path.exists(path) or os.path.isdir(path):
                    fail(f"{label}: launchActions remove target is missing or not a file: "
                         f"{relative}")
                os.remove(path)


# The run directory of the run currently being checked, so fail() can print the frontend log.
CURRENT_RUN_DIR = None


def validate_runs(value, name):
    """Returns the scenario run count. The default is one; only positive integers pass."""
    if isinstance(value, bool) or not isinstance(value, int) or value < 1:
        fail(f"{name}: runs must be a positive integer, got {value!r}")
    return value


def scenario_runs(expectations, name):
    """Returns the validated run count for a scenario document, defaulting to one."""
    return validate_runs(expectations.get("runs", 1), name)


def compare_runs(name, observed, chooser):
    """Compares every observed run with run 1 when a scenario runs more than once."""
    first = observed[0]
    for index, run in enumerate(observed[1:], start=2):
        if len(run["captures"]) != len(first["captures"]):
            fail(f"{name}: run {index} launched a different number of times")
        for launch, (left, right) in enumerate(zip(first["captures"], run["captures"])):
            left_text = {scene: data["text"] for scene, data in left.items()}
            right_text = {scene: data["text"] for scene, data in right.items()}
            if left_text != right_text:
                fail(f"{name}: run {index} launch {launch + 1} produced different scene text")
            if chooser:
                left_hashes = {scene: data["hashes"] for scene, data in left.items()}
                right_hashes = {scene: data["hashes"] for scene, data in right.items()}
                if left_hashes != right_hashes:
                    fail(f"{name}: run {index} launch {launch + 1} produced different frames")
        if run["files"] != first["files"]:
            fail(f"{name}: run {index} persisted different files than run 1")
        if run["database"] != first["database"]:
            fail(f"{name}: run {index} produced a different profile database than run 1")
        if run["launchDatabase"] != first["launchDatabase"]:
            fail(f"{name}: run {index} produced different per-launch database state than run 1")
        if run["snapshot"] != first["snapshot"]:
            fail(f"{name}: run {index} produced different snapshot state than run 1")
        if run["persisted"] != first["persisted"]:
            fail(f"{name}: run {index} persisted different values than run 1")
        if run["wifi"] != first["wifi"]:
            fail(f"{name}: run {index} persisted a different Wi-Fi configuration than run 1")
        if run["settings"] != first["settings"]:
            fail(f"{name}: run {index} persisted different settings than run 1")
        if run["request"] != first["request"]:
            fail(f"{name}: run {index} wrote a different switch request than run 1")
        if run["unchanged"] != first["unchanged"]:
            fail(f"{name}: run {index} changed the staged chooser tree differently than run 1")
        if run["log"] != first["log"]:
            fail(f"{name}: run {index} checked different log patterns than run 1")
        if run["supervised"] != first["supervised"]:
            fail(f"{name}: run {index} produced a different supervised session than run 1")


def fail(message):
    print(f"[ui-runner] FAIL {message}")
    if CURRENT_RUN_DIR:
        dump_frontend_log(CURRENT_RUN_DIR)
    sys.exit(1)


def first_dir(candidates, what):
    for candidate in candidates:
        if candidate and os.path.isdir(candidate) and os.listdir(candidate):
            return candidate
    fail(f"no {what} found; looked at {candidates}")


def egl_vendor_dir():
    candidates = [
        os.environ.get("ES_DE_UI_EGL_VENDOR_DIR"),
        "/run/opengl-driver/share/glvnd/egl_vendor.d",
        "/usr/share/glvnd/egl_vendor.d",
    ]
    for candidate in candidates:
        if candidate and os.path.isdir(candidate):
            if any(name.endswith(".json") for name in os.listdir(candidate)):
                return candidate
    fail("no EGL vendor json file found; the UI test cannot create an OpenGL ES context")


def mesa_driver_dir():
    candidates = [
        os.environ.get("ES_DE_UI_MESA_DRIVERS"),
        "/run/opengl-driver/lib/dri",
        "/usr/lib/dri",
        "/usr/lib/x86_64-linux-gnu/dri",
    ]
    for candidate in candidates:
        if candidate and os.path.isdir(candidate):
            if any(name.startswith("swrast") or name.startswith("kms_swrast")
                   for name in os.listdir(candidate)):
                return candidate
    fail("no software Mesa driver (swrast) found; the UI test needs llvmpipe")


def libglvnd_dir():
    candidates = [os.environ.get("ES_DE_UI_LIBGLVND_DIR")]
    for root in ("/run/opengl-driver/lib", "/usr/lib", "/usr/lib/x86_64-linux-gnu"):
        candidates.append(root)
    for candidate in candidates:
        if candidate and os.path.isfile(os.path.join(candidate, "libEGL.so.1")):
            return candidate
    fail("libEGL.so.1 not found; the UI test needs libglvnd")


def default_jobs():
    return max(1, (os.cpu_count() or 1) // 2)


def base_environment(home, appdata, run_dir):
    env = dict(os.environ)
    env.update({
        "HOME": home,
        "ESDE_APPDATA_DIR": appdata,
        # The history screens render local time; pin the zone so no golden depends on the host.
        "TZ": "UTC",
        "SDL_VIDEODRIVER": "offscreen",
        "SDL_VIDEO_DRIVER": "offscreen",
        "SDL_VIDEO_EGL_DRIVER": os.path.join(libglvnd_dir(), "libEGL.so.1"),
        "LIBGL_ALWAYS_SOFTWARE": "1",
        "GALLIUM_DRIVER": "llvmpipe",
        "LIBGL_DRIVERS_PATH": mesa_driver_dir(),
        "__EGL_VENDOR_LIBRARY_DIRS": egl_vendor_dir(),
        "LD_LIBRARY_PATH": libglvnd_dir(),
        "LP_NUM_THREADS": os.environ.get("LP_NUM_THREADS", "2"),
    })
    if os.path.isdir(os.path.join(run_dir, "fake-configurator")):
        env["FAKE_CONFIGURATOR_LOG"] = os.path.join(run_dir, "fake-configurator",
                                                    "invocations.log")
    return env


def remove_tree(path):
    """Removes a run directory after making every entry writable.

    The fixture files can be read-only, and scenarios such as profileflushfail make parts
    of the staged tree read-only on purpose. A plain rmtree cannot descend into those directories,
    and ignoring the error would leave the next run of the scenario with a half-removed directory.
    """
    if not os.path.exists(path):
        return

    for root, directories, files in os.walk(path):
        try:
            os.chmod(root, 0o755)
        except OSError:
            pass
        for name in directories + files:
            try:
                os.chmod(os.path.join(root, name), 0o755)
            except OSError:
                pass

    shutil.rmtree(path)


def preserve_failure_tree(work_dir, name, temp_root=None):
    """Moves a failed worker's run tree and short temp root aside before anything deletes them.

    A monitor log that lost the post-exit race is the primary evidence of the failure; keeping the
    whole tree also preserves supervisor stderr, ledgers and scene captures. Since the run
    directories live under a short per-process temp root, that root is the only place the scene
    captures and staged fixture trees survive, so a failure moves it under `run/` in the same
    preserved tree. Nothing is retried or resubmitted here.
    """
    source = os.path.join(work_dir, "parallel", name)
    has_temp_root = temp_root is not None and os.path.exists(temp_root)
    if not os.path.exists(source) and not has_temp_root:
        return
    root = os.path.join(work_dir, "failures")
    os.makedirs(root, exist_ok=True)
    stamp = time.strftime("%Y%m%dT%H%M%SZ", time.gmtime())
    target = os.path.join(root, f"{stamp}-{name}")
    suffix = 1
    while os.path.exists(target):
        target = os.path.join(root, f"{stamp}-{name}-{suffix}")
        suffix += 1
    os.makedirs(target)
    if has_temp_root:
        shutil.move(temp_root, os.path.join(target, "run"))
    if os.path.exists(source):
        shutil.move(source, os.path.join(target, "worker"))
    print(f"[ui-runner] kept failed scenario tree {target}")


def finish_temp_root(short_work, ok, owned, work_dir, name):
    """Ends one process's short temp root.

    Success deletes it. A failure preserves it in the work directory's failure tree, but only
    when this process owns the root: a parallel worker's root belongs to its parent, which moves
    the run directories itself.
    """
    if ok:
        remove_tree(short_work)
    elif owned:
        preserve_failure_tree(work_dir, name, short_work)


POLICY_SETTING_NAMES = (
    "ROMDirectory",
    "MediaDirectory",
    "UserThemeDirectory",
    "LegacyGamelistFileLocation",
    "ShowHiddenFiles",
    "ShowQuitMenu",
    "SplashScreenProgressBarColor",
    "BluetoothAudioMode",
)

# The compiled defaults of the settings that profile-mode fixtures and switch scenarios stage.
# This table exists only to decide whether a seeded value belongs in the canonical payload. The
# C++ Python-CLI drift test rebuilds the payload from these rows and fails if any default here is
# wrong, so a changed upstream default cannot silently desynchronize the seeder.
SETTING_DEFAULTS = {
    "SaveGamelistsMode": ("string", "always"),
    "Theme": ("string", "linear-es-de"),
    "DisplayClock": ("bool", "false"),
    "SystemStatusBluetooth": ("bool", "true"),
    "ShowHiddenGames": ("bool", "true"),
    "CollectionSystemsAuto": ("string", ""),
    "CollectionSystemsCustom": ("string", ""),
    "MaxPlayTimeTracking": ("int", "8"),
    "InputDeviceNotifications": ("bool", "true"),
    "LaunchScreenDuration": ("string", "normal"),
    "EnableMenuKidMode": ("bool", "false"),
    "ThemeColorScheme": ("string", ""),
    "ThemeFontSize": ("string", ""),
    "ThemeVariant": ("string", ""),
    "SeedProbe": ("string", ""),
}

# The command line keys the UI harness sets. They are ephemeral in profile mode, so they never
# belong in a seed or a payload.
HARNESS_EPHEMERAL_SETTINGS = {
    "SplashScreen",
    "ParseGamelistOnly",
    "Debug",
    "DebugFlag",
    "ScreenWidth",
    "ScreenHeight",
}


def read_settings_xml(path):
    """The fixture's es_settings.xml as {name,type,value} entries, in document order."""
    entries = []
    try:
        root = ET.parse(path).getroot()
    except (OSError, ET.ParseError) as error:
        fail(f"cannot read the staged settings fixture {path}: {error}")
    for element in root:
        if element.tag not in ("bool", "int", "float", "string"):
            continue
        name = element.get("name")
        value = element.get("value")
        if not name or value is None:
            fail(f"{path} has a {element.tag} without a name or value")
        entries.append({"name": name, "type": element.tag, "value": value})
    return entries


def policy_settings_entries(home, appdata, extra=()):
    """The harness policy: the two run roots, plus any scenario-declared policy names."""
    entries = [
        {"name": "ROMDirectory", "type": "string", "value": os.path.join(home, "ROMs")},
        {"name": "MediaDirectory", "type": "string",
         "value": os.path.join(appdata, "downloaded_media")},
    ]
    entries.extend(extra)
    return sorted(entries, key=lambda entry: entry["name"].encode("utf-8"))


def split_settings_entries(entries, extra_seed=(), extra_policy=()):
    """Splits staged settings into the bundle's policy and settingsSeed."""
    policy = []
    seed = {}
    policy_names = set(POLICY_SETTING_NAMES) | {entry["name"] for entry in extra_policy}
    for entry in list(entries) + list(extra_policy) + list(extra_seed):
        if entry["name"] in HARNESS_EPHEMERAL_SETTINGS:
            continue
        if entry["name"] in policy_names:
            policy.append(entry)
        else:
            seed[entry["name"]] = entry
    return (sorted(policy, key=lambda item: item["name"].encode("utf-8")),
            sorted(seed.values(), key=lambda item: item["name"].encode("utf-8")))


def canonical_ui_payload(rows):
    """The design section 4 payload for ui_settings rows: compact, sorted, type/value members."""
    document = {}
    for row in rows:
        document[row["key"]] = {"type": row["type"], "value": row["value"]}
    return json.dumps(document, ensure_ascii=False, separators=(",", ":"), sort_keys=True)


def seed_ui_settings(seed):
    """The ui_settings rows a seed produces: its non-default values only."""
    rows = []
    for entry in seed:
        expected = SETTING_DEFAULTS.get(entry["name"])
        if expected is None:
            fail(f"the harness needs the compiled default of {entry['name']} in "
                 "SETTING_DEFAULTS")
        if expected[0] != entry["type"]:
            fail(f"SETTING_DEFAULTS[{entry['name']!r}] has type {expected[0]}, the fixture "
                 f"stages {entry['type']}")
        if expected[1] == entry["value"]:
            continue
        rows.append({"key": entry["name"], "type": entry["type"], "value": entry["value"]})
    return rows


def write_profile_settings_bundle(path, policy, profiles):
    """Writes the runtime profile settings bundle. `profiles` is a list of (id, seed, metadata)."""
    document = {
        "schema": "nitropie.profile-settings",
        "version": 1,
        "policy": policy,
        "profiles": [],
    }
    for profile_id, seed, metadata in profiles:
        document["profiles"].append({
            "id": profile_id,
            "settingsSeed": seed,
            "metadataSeed": {
                "displayName": metadata.get("displayName", ""),
                "avatar": metadata.get("avatar", ""),
            },
        })
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(document, handle, indent=2, sort_keys=True)
        handle.write("\n")
    return path


def metadata_fixture(fixture_root, name):
    with open(os.path.join(fixture_root, name), encoding="utf-8") as handle:
        return json.load(handle)


def switch_settings_entries(settings):
    """Turns a scenario's switch.settings object into typed bundle entries."""
    if not isinstance(settings, dict):
        fail("switch.settings must be an object")
    entries = []
    for name, value in sorted(settings.items()):
        if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9]+", name):
            fail(f"switch.settings has an invalid name {name!r}")
        if isinstance(value, bool):
            entries.append({"name": name, "type": "bool",
                            "value": "true" if value else "false"})
        elif isinstance(value, int):
            entries.append({"name": name, "type": "int", "value": str(value)})
        elif isinstance(value, str):
            entries.append({"name": name, "type": "string", "value": value})
        else:
            fail(f"switch.settings[{name!r}] must be a string, integer or boolean")
    return entries


def add_ui_settings_to_seed(spec, seed, failure_spec=None):
    """Pre-seeds ui_settings so a profile start is a no-op unless the scenario changes something.

    The seeded head payload is the same canonical non-default payload the C++ store builds, so
    `unchanged: true` stays meaningful and the startup saveFile() is a built-in mismatch detector.
    """
    rows = seed_ui_settings(seed)
    if failure_spec is not None:
        rows = rows + failure_spec["ui_settings"]
        spec.setdefault("post_setup_sql", []).extend(failure_spec["post_setup_sql"])
    spec["ui_settings"] = rows
    spec["ui_settings_payload"] = canonical_ui_payload(rows)
    return spec


def settings_flush_failure_spec(fixtures_root):
    """The settings-flush failure shape shared by the switch and supervised refusal scenarios.

    Residual case: a stored known-key override whose type no longer matches is dropped on load, so
    the canonical payload differs from the stored head and the next saveFile() commits. Every
    profile start reaches saveFile() through the ApplicationRelease block, so that first commit is
    where the fixture-only trigger aborts; the switch flush then fails again with the existing
    report text. The rows, head and revisions stay unchanged because the commit is rolled back.
    """
    path = os.path.join(fixtures_root, "settings-flush-fail.json")
    with open(path, encoding="utf-8") as handle:
        document = json.load(handle)
    if not isinstance(document.get("ui_settings"), list):
        fail(f"{path}: ui_settings must be a list")
    if not isinstance(document.get("post_setup_sql"), list):
        fail(f"{path}: post_setup_sql must be a list")
    return document


def stage_profile_state(fixture_root, appdata):
    """Copies the fixture's personal state into the staged appdata, when it has one.

    The profile's state directory is created by the launcher in production; the UI fixture
    provides it, so the frontend never has to create it.
    """
    source = os.path.join(fixture_root, "profile-state")
    if not os.path.isdir(source):
        return
    target = os.path.join(appdata, "profile-state")
    shutil.copytree(source, target, dirs_exist_ok=True)
    # The staging directory inherits the read-only modes of the store, and the frontend has to be
    # able to write the state file there.
    os.chmod(target, 0o755)
    for name in os.listdir(target):
        os.chmod(os.path.join(target, name), 0o644)


def stage_gamelist_data(fixture_root, home, appdata, copy_profile_state=True):
    """Stages the library tree. Profile mode seeds profile.db instead of copying the JSON state,
    because the frontend must never read profile-state/*.json in profile mode."""
    roms_root = os.path.join(home, "ROMs")
    for directory in (roms_root, os.path.join(appdata, "custom_systems"),
                      os.path.join(appdata, "gamelists"),
                      os.path.join(appdata, "settings")):
        os.makedirs(directory, exist_ok=True)

    run_dir = os.path.dirname(appdata)
    with open(os.path.join(fixture_root, "custom_systems", "es_systems.xml"),
              encoding="utf-8") as handle:
        es_systems = handle.read().replace(
            "@RUN@", xml.sax.saxutils.escape(run_dir, {'"': "&quot;", "'": "&apos;"}))
    with open(os.path.join(appdata, "custom_systems", "es_systems.xml"), "w",
              encoding="utf-8") as handle:
        handle.write(es_systems)
    for name in ("launch_defaults.json",):
        optional = os.path.join(fixture_root, "custom_systems", name)
        if os.path.isfile(optional):
            shutil.copyfile(optional, os.path.join(appdata, "custom_systems", name))
    fake_configurator_source = os.path.join(fixture_root, "fake-configurator")
    if os.path.isdir(fake_configurator_source):
        shutil.copytree(fake_configurator_source,
                        os.path.join(run_dir, "fake-configurator"), dirs_exist_ok=True)
    shutil.copyfile(os.path.join(fixture_root, "settings", "es_settings.xml"),
                    os.path.join(appdata, "settings", "es_settings.xml"))
    # A fixture may ship more than one system. Every ROM tree keeps its structure and every
    # gamelist is copied and made writable, because the frontend has to be able to rewrite them
    # in legacy mode.
    for system in sorted(os.listdir(os.path.join(fixture_root, "roms"))):
        shutil.copytree(os.path.join(fixture_root, "roms", system),
                        os.path.join(roms_root, system), dirs_exist_ok=True)
    for system in sorted(os.listdir(os.path.join(fixture_root, "gamelists"))):
        source = os.path.join(fixture_root, "gamelists", system)
        target = os.path.join(appdata, "gamelists", system)
        shutil.copytree(source, target, dirs_exist_ok=True)
        for name in os.listdir(target):
            os.chmod(os.path.join(target, name), 0o644)

    media_source = os.path.join(fixture_root, "downloaded_media")
    if os.path.isdir(media_source):
        shutil.copytree(media_source, os.path.join(appdata, "downloaded_media"), dirs_exist_ok=True)

    if copy_profile_state:
        stage_profile_state(fixture_root, appdata)

    # Custom collection configurations live in appdata/collections; a fixture that needs one
    # ships the folder and it is staged writable.
    collections_source = os.path.join(fixture_root, "collections")
    if os.path.isdir(collections_source):
        collections_target = os.path.join(appdata, "collections")
        shutil.copytree(collections_source, collections_target, dirs_exist_ok=True)
        for name in os.listdir(collections_target):
            os.chmod(os.path.join(collections_target, name), 0o644)


def stage_gamelist(fixture_root, run_dir):
    home = os.path.join(run_dir, "home")
    appdata = os.path.join(run_dir, "appdata")
    stage_gamelist_data(fixture_root, home, appdata)
    runtime_dir = os.path.join(run_dir, "runtime")
    os.makedirs(runtime_dir, exist_ok=True)
    os.chmod(runtime_dir, 0o700)
    return home, appdata, {"XDG_RUNTIME_DIR": runtime_dir}


def profile_bundle_inputs(fixture_root, profile, extra_seed=(), extra_policy=()):
    """The fixture's staged settings split into bundle policy names and the profile's seed."""
    staged = read_settings_xml(os.path.join(fixture_root, "settings", "es_settings.xml"))
    policy_names, seed = split_settings_entries(staged, extra_seed, extra_policy)
    metadata = metadata_fixture(fixture_root, profile.get("metadata", "profile.json"))
    return policy_names, seed, metadata


def scenario_seed_entries(profile):
    """A scenario may pin extra non-policy settings in its profile block."""
    declared = profile.get("settingsSeed", {})
    if not isinstance(declared, dict):
        fail("profile.settingsSeed must be an object")
    entries = []
    for name, spec in sorted(declared.items()):
        if not isinstance(spec, dict) or set(spec) != {"type", "value"}:
            fail(f"profile.settingsSeed[{name!r}] needs exactly type and value")
        if spec["type"] not in ("bool", "int", "float", "string"):
            fail(f"profile.settingsSeed[{name!r}] has an invalid type")
        entries.append({"name": name, "type": spec["type"], "value": str(spec["value"])})
    return entries


def stage_profile(fixture_root,
                  run_dir,
                  profile,
                  extra_seed=(),
                  extra_policy=(),
                  settings_fail=False,
                  pre_seed_ui=False,
                  write_bundle=True):
    home = os.path.join(run_dir, "home")
    appdata = os.path.join(run_dir, "appdata")
    profile_dir = os.path.join(run_dir, "profile")
    avatars_dir = os.path.join(run_dir, "avatars")
    for directory in (home, appdata, profile_dir, avatars_dir,
                      os.path.join(appdata, "settings")):
        os.makedirs(directory)

    stage_gamelist_data(fixture_root, home, appdata, copy_profile_state=False)

    # Profile mode reads the shared library gamelists from the catalog's libraryRoot.
    library_gamelists = os.path.join(run_dir, "library", "gamelists")
    os.makedirs(library_gamelists, exist_ok=True)
    for system in sorted(os.listdir(os.path.join(fixture_root, "gamelists"))):
        shutil.copytree(os.path.join(fixture_root, "gamelists", system),
                        os.path.join(library_gamelists, system), dirs_exist_ok=True)

    for name in os.listdir(os.path.join(fixture_root, "avatars")):
        src = os.path.join(fixture_root, "avatars", name)
        if os.path.isfile(src):
            shutil.copyfile(src, os.path.join(avatars_dir, name))
    shutil.copyfile(os.path.join(fixture_root, "avatars.json"),
                    os.path.join(avatars_dir, "avatars.json"))

    # The staging settings are split by the nine policy names: policy names go to the bundle's
    # policy, every other name to this profile's settingsSeed. The XML itself stays staged so the
    # run can prove profile mode never modifies it.
    extra_seed = list(extra_seed) + scenario_seed_entries(profile)
    pre_seed_ui = pre_seed_ui or bool(profile.get("preSeedUiSettings", False))
    policy_names, seed, metadata = profile_bundle_inputs(fixture_root, profile, extra_seed,
                                                         extra_policy)
    policy = policy_settings_entries(home, appdata, policy_names)
    bundle_path = os.path.join(run_dir, "profile-settings.json")
    if write_bundle:
        write_profile_settings_bundle(bundle_path, policy,
                                      [(profile["id"], seed, metadata)])
        bundle_mode = profile.get("settingsBundle")
        if bundle_mode == "invalid":
            with open(bundle_path, "w", encoding="utf-8") as handle:
                handle.write("{not a valid bundle\\n")
        elif bundle_mode not in (None, "valid"):
            fail(f"profile.settingsBundle must be 'invalid' when set, got {bundle_mode!r}")

    # The JSON metadata and state stay the input. The catalog keeps naming profile.json, which
    # ES-DE maps to the profile.db next to it; the JSON files are never staged.
    seed_spec = profile_spec_from_fixture(fixture_root, profile.get("metadata", "profile.json"))
    seed_spec.update(profile_seed_options(fixture_root))
    # Python pre-seeding is limited to scenarios that assert an untouched database (and the
    # flush-fail head). Every other profile-mode scenario starts without a ui_settings head so
    # ES-DE itself seeds the scope from the real bundle.
    if pre_seed_ui or settings_fail:
        failure = (settings_flush_failure_spec(os.path.dirname(fixture_root))
                   if settings_fail else None)
        add_ui_settings_to_seed(seed_spec, seed, failure)
    # A scenario may append fixed-time revisions on top of the fixture seed. The payload "@head"
    # copies the current head payload of the same scope, so a history row can change only its
    # label, summary or source without making the profile start commit a diff.
    history = profile.get("history", [])
    if history:
        if not isinstance(history, list):
            fail("profile.history must be a list")
        seed_spec["history"] = history
    seed_profile_database(os.path.join(profile_dir, "profile.db"), seed_spec)

    with open(os.path.join(fixture_root, profile.get("catalog", "catalog.json.in")),
              encoding="utf-8") as handle:
        catalog = handle.read().replace("@RUN@", run_dir)
    catalog_path = os.path.join(profile_dir, "catalog.json")
    with open(catalog_path, "w", encoding="utf-8") as handle:
        handle.write(catalog)

    role = profile.get("role", "user")
    if role not in ("guest", "user", "admin"):
        fail(f"profile.role must be guest, user or admin, got {role!r}")
    # The appliance service gives every profile child its own XDG_RUNTIME_DIR; the integrated
    # launch path writes its per-launch option set there.
    runtime_dir = os.path.join(run_dir, "runtime")
    os.makedirs(runtime_dir, exist_ok=True)
    os.chmod(runtime_dir, 0o700)
    env = {
        "NITROPIE_PROFILE_CATALOG": catalog_path,
        "NITROPIE_PROFILE_ID": profile["id"],
        "NITROPIE_PROFILE_SETTINGS": bundle_path,
        "NITROPIE_PROFILE_ROLE": role,
        "XDG_RUNTIME_DIR": runtime_dir,
    }
    return home, appdata, env


def write_json(path, document):
    """Writes the canonical JSON shape the session files use: sorted keys, a trailing newline."""
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(document, handle, sort_keys=True, separators=(",", ":"))
        handle.write("\n")


def tiny_png():
    """A valid 1x1 RGBA PNG, generated so the fixture ships no binary assets."""
    def chunk(kind, data):
        body = kind + data
        return (struct.pack(">I", len(data)) + body +
                struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF))

    header = struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)
    pixel = b"\x00" + bytes((0xF2, 0xC1, 0x4E, 0xFF))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(pixel)) + chunk(b"IEND", b""))


def stage_avatar_manifest(fixture_root, profiles_root):
    """Copies the fixture avatar manifest and its image files under P/avatars."""
    os.makedirs(profiles_root, exist_ok=True)
    avatars_dir = os.path.join(profiles_root, "avatars")
    os.makedirs(avatars_dir, exist_ok=True)
    manifest_path = os.path.join(fixture_root, "avatars.json")
    with open(manifest_path, encoding="utf-8") as handle:
        manifest = json.load(handle)
    shutil.copyfile(manifest_path, os.path.join(avatars_dir, "avatars.json"))
    png = tiny_png()
    for avatar in manifest.get("avatars", []):
        name = avatar.get("file")
        if not isinstance(name, str) or not name or os.path.basename(name) != name:
            fail(f"{manifest_path}: an avatar file must be a bare file name")
        with open(os.path.join(avatars_dir, name), "wb") as handle:
            handle.write(png)
    return os.path.join(avatars_dir, "avatars.json")


def chooser_login_facts(chooser, ids):
    """The per-profile login facts an O1-lite catalog carries, keyed by profile id."""
    facts = chooser.get("loginFacts", {})
    if not isinstance(facts, dict):
        fail("chooser.loginFacts must be an object of slug -> facts")
    resolved = {}
    for slug, entry in facts.items():
        if slug not in ids:
            fail(f"chooser.loginFacts names an unknown profile {slug!r}")
        if not isinstance(entry, dict):
            fail(f"chooser.loginFacts[{slug!r}] must be an object")
        unknown = set(entry) - {"role", "passcodeRequired", "mustSetPassword"}
        if unknown:
            fail(f"chooser.loginFacts[{slug!r}] has unknown keys {sorted(unknown)}")
        role = entry.get("role", "user")
        if role not in ("admin", "user"):
            fail(f"chooser.loginFacts[{slug!r}].role must be admin or user")
        for name in ("passcodeRequired", "mustSetPassword"):
            if name in entry and not isinstance(entry[name], bool):
                fail(f"chooser.loginFacts[{slug!r}].{name} must be a boolean")
        resolved[ids[slug]] = {
            "role": role,
            "passcodeRequired": bool(entry.get("passcodeRequired", False)),
            "mustSetPassword": bool(entry.get("mustSetPassword", False)),
        }
    return resolved


def stage_chooser(fixture_root, run_dir, chooser, nonce):
    """Stages the chooser or onboarding contract instead of a normal fixture.

    HOME is R/chooser-home and the catalog lives under P. The catalog entries point into the P
    tree; only their metadata files and the avatar manifest are read by the chooser. R holds the
    committed last profile and, when declared, a session notice. The runner owns the readiness
    pipe; its write end is handed to each launch as NITROPIE_READY_FD. With `onboarding` true the
    launch is the first-boot wizard: no catalog, no last profile, only the avatar manifest.
    """
    session_root = os.path.join(run_dir, "R")
    profiles_root = os.path.join(run_dir, "P")
    home = os.path.join(session_root, "chooser-home")
    os.makedirs(home)

    onboarding = chooser.get("onboarding", False)
    if not isinstance(onboarding, bool):
        fail("chooser.onboarding must be a boolean")
    baked_in_avatars = chooser.get("bakedInAvatars", False)
    if not isinstance(baked_in_avatars, bool):
        fail("chooser.bakedInAvatars must be a boolean")

    # A scenario may stage a minimal es_settings.xml under the chooser HOME. The controller
    # scenarios disable the input-device notification popup so the scene stays deterministic;
    # the onboarding scenarios select the physical keyboard or the virtual one the same way.
    settings = chooser.get("settings", {})
    if settings:
        if not isinstance(settings, dict):
            fail("chooser.settings must be an object of boolean or integer settings")
        settings_dir = os.path.join(home, "ES-DE", "settings")
        os.makedirs(settings_dir, exist_ok=True)
        with open(os.path.join(settings_dir, "es_settings.xml"), "w", encoding="utf-8") as handle:
            handle.write('<?xml version="1.0" encoding="UTF-8"?>\n<settings>\n')
            for name, value in sorted(settings.items()):
                if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9]+", name):
                    fail(f"chooser.settings has an invalid name {name!r}")
                if isinstance(value, bool):
                    handle.write(f'    <bool name="{name}" value="{str(value).lower()}" />\n')
                elif isinstance(value, int):
                    handle.write(f'    <int name="{name}" value="{value}" />\n')
                else:
                    fail(f"chooser.settings[{name!r}] must be a boolean or an integer")
            handle.write("</settings>\n")

    manifest_path = stage_avatar_manifest(fixture_root, profiles_root)
    appdata = os.path.join(home, "ES-DE")
    chooser_schema_version = chooser.get("profileSchemaVersion")
    if chooser_schema_version is not None:
        if (isinstance(chooser_schema_version, bool) or
                not isinstance(chooser_schema_version, int) or
                chooser_schema_version < 1 or
                chooser_schema_version > PROFILE_SCHEMA_MAX_USER_VERSION):
            fail("chooser.profileSchemaVersion must be a positive integer in the SQLite "
                 "user_version range")

    if onboarding:
        # The supervisor starts the wizard without a catalog: the device has no profile. The
        # avatar manifest comes from NITROPIE_AVATAR_MANIFEST instead.
        env = {
            "NITROPIE_SESSION_MODE": "chooser",
            "NITROPIE_SESSION_NONCE": nonce,
            "NITROPIE_SESSION_ROOT": session_root,
            "NITROPIE_SWITCH_REQUEST": os.path.join(session_root, "switch-request.json"),
            "NITROPIE_ONBOARDING": "1",
        }
        if not baked_in_avatars:
            env["NITROPIE_AVATAR_MANIFEST"] = manifest_path
        return home, appdata, env

    # A scenario may add profiles by display name, so the six-entry row variant reuses this
    # fixture instead of copying it. The generated ids are canonical lowercase UUIDv4 values.
    extra = chooser.get("extraProfiles", [])
    if not isinstance(extra, list):
        fail("chooser.extraProfiles must be a list of display names")
    ids = dict(CHOOSER_IDS)
    profile_slugs = [slug for slug, _ in CHOOSER_PROFILES]
    for index, name in enumerate(extra, start=1):
        if not isinstance(name, str) or not name.strip():
            fail("chooser.extraProfiles entries must be non-empty names")
        slug = f"extra{index}"
        ids[slug] = f"44444444-4444-4444-8444-{index:012d}"
        profile_slugs.append(slug)

    for slug in profile_slugs:
        profile_dir = os.path.join(profiles_root, slug)
        for directory in (os.path.join(profile_dir, "home", "ES-DE"),
                          os.path.join(profile_dir, "home", "saves"),
                          os.path.join(profile_dir, "home", ".config"),
                          os.path.join(profile_dir, "home", ".local", "share"),
                          os.path.join(profile_dir, "home", ".local", "state"),
                          os.path.join(profile_dir, "home", ".cache")):
            os.makedirs(directory, exist_ok=True)
        # The chooser reads the profile's database next to the catalog's profile.json path.
        # The JSON fixture stays the seed input and is never staged.
        database_path = os.path.join(profile_dir, "profile.db")
        if slug == "broken":
            # The third catalog entry is deliberately unreadable. The chooser must show the
            # placeholder name and leave the file untouched.
            with open(database_path, "wb") as handle:
                handle.write(b"{not sqlite\n")
            continue
        if slug.startswith("extra"):
            index = int(slug[5:])
            metadata = {
                "schema": "nitropie.profile",
                "version": 1,
                "id": ids[slug],
                "displayName": extra[index - 1],
                "avatar": "dog" if index % 2 else "cat",
            }
        else:
            source = os.path.join(fixture_root, "profiles", f"{slug}.json")
            if not os.path.isfile(source):
                fail(f"missing chooser metadata fixture {source}")
            with open(source, encoding="utf-8") as handle:
                metadata = json.load(handle)
        seed_spec = profile_spec_from_documents(metadata, [])
        if chooser_schema_version is not None:
            seed_spec["schema_version"] = chooser_schema_version
        seed_profile_database(database_path, seed_spec)

    os.makedirs(os.path.join(profiles_root, "library"), exist_ok=True)

    with open(os.path.join(fixture_root, "catalog.json.in"), encoding="utf-8") as handle:
        catalog_text = handle.read().replace("@RUN@", run_dir)
    catalog = json.loads(catalog_text)
    for index, name in enumerate(extra, start=1):
        slug = f"extra{index}"
        profile_home = os.path.join(profiles_root, slug, "home")
        catalog["profiles"].append({
            "id": ids[slug],
            "metadata": os.path.join(profiles_root, slug, "profile.json"),
            "home": profile_home,
            "appdata": os.path.join(profile_home, "ES-DE"),
            "saves": os.path.join(profile_home, "saves"),
            "xdgConfigHome": os.path.join(profile_home, ".config"),
            "xdgDataHome": os.path.join(profile_home, ".local", "share"),
            "xdgStateHome": os.path.join(profile_home, ".local", "state"),
            "xdgCacheHome": os.path.join(profile_home, ".cache"),
        })

    # O1-lite: the feature toggles are top-level and the login facts are per profile. A fixture
    # that declares neither keeps the older shape, so the existing scenarios are unchanged.
    toggles = chooser.get("toggles", {})
    if not isinstance(toggles, dict) or set(toggles) - {"allowGuestProfile", "allowSelfSignup"}:
        fail("chooser.toggles may only carry allowGuestProfile and allowSelfSignup")
    for name, value in toggles.items():
        if not isinstance(value, bool):
            fail(f"chooser.toggles[{name!r}] must be a boolean")
        catalog[name] = value
    facts = chooser_login_facts(chooser, ids)
    for entry in catalog["profiles"]:
        entry.update(facts.get(entry["id"], {}))
    if baked_in_avatars:
        # The field is an optional fixture override now: leaving it out proves the
        # chooser resolves the baked-in resources.
        catalog.pop("avatarManifest", None)
    catalog_text = json.dumps(catalog, indent=2, sort_keys=True) + "\n"
    catalog_path = os.path.join(profiles_root, "catalog.json")
    with open(catalog_path, "w", encoding="utf-8") as handle:
        handle.write(catalog_text)

    last_slug = chooser.get("lastProfile", "david")
    if last_slug not in ids:
        fail(f"chooser.lastProfile {last_slug!r} is not one of {sorted(ids)}")
    write_json(os.path.join(session_root, "last-profile.json"), {
        "schema": "nitropie.profile-last",
        "version": 1,
        "profileId": ids[last_slug],
        "committedAt": "2026-01-01T00:00:00Z",
    })

    env = {
        "NITROPIE_SESSION_MODE": "chooser",
        "NITROPIE_SESSION_NONCE": nonce,
        "NITROPIE_SESSION_ROOT": session_root,
        "NITROPIE_SWITCH_REQUEST": os.path.join(session_root, "switch-request.json"),
        "NITROPIE_PROFILE_CATALOG": catalog_path,
    }
    if not baked_in_avatars:
        env["NITROPIE_AVATAR_MANIFEST"] = manifest_path
    notice = chooser.get("notice")
    invalid_notice = chooser.get("invalidNotice")
    notice_path = os.path.join(session_root, "session-notice.json")
    if notice is not None and invalid_notice is not None:
        fail("chooser.notice and chooser.invalidNotice are mutually exclusive")
    if invalid_notice is not None:
        if not isinstance(invalid_notice, str):
            fail("chooser.invalidNotice must be a string")
        with open(notice_path, "w", encoding="utf-8") as handle:
            handle.write(invalid_notice)
        env["NITROPIE_SESSION_NOTICE"] = notice_path
    elif notice is not None:
        if isinstance(notice, str):
            notice = {"kind": notice}
        if not isinstance(notice, dict) or notice.get("kind") not in CHOOSER_NOTICE_KINDS:
            fail(f"chooser.notice must name one of {CHOOSER_NOTICE_KINDS}")
        profile_value = (notice["profileId"] if "profileId" in notice
                         else notice.get("profile"))
        if profile_value is None:
            profile_id = None
        elif profile_value in ids:
            profile_id = ids[profile_value]
        elif (isinstance(profile_value, str) and
              re.fullmatch(r"[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-"
                           r"[0-9a-f]{12}", profile_value)):
            profile_id = profile_value
        else:
            fail(f"chooser.notice profileId {profile_value!r} is not a known profile or a "
                 "canonical UUIDv4")
        message = notice.get("message", "the profile could not be started")
        if not isinstance(message, str):
            fail("chooser.notice message must be a string")
        write_json(notice_path, {
            "schema": "nitropie.profile-session-notice",
            "version": 1,
            "kind": notice["kind"],
            "profileId": profile_id,
            "message": message,
            "at": "2026-01-01T00:00:00Z",
        })
        env["NITROPIE_SESSION_NOTICE"] = notice_path

    return home, appdata, env


def check_chooser_home(home):
    """The chooser must not load or create any library content under its HOME."""
    appdata = os.path.join(home, "ES-DE")
    # The common startup creates the empty appdata skeleton before the chooser branch, so this
    # asserts that no gamelist, collection or input file was added to it.
    gamelists = os.path.join(appdata, "gamelists")
    if os.path.isdir(gamelists) and os.listdir(gamelists):
        fail(f"the chooser created gamelist content under {gamelists}")
    collections = os.path.join(appdata, "collections")
    if os.path.exists(collections):
        fail(f"the chooser created {collections}")
    if os.path.exists(os.path.join(appdata, "settings", "es_input.xml")):
        fail("the chooser created an input configuration that was not staged")


def chooser_manifest_paths(run_dir):
    """The staged state a chooser must leave byte-identical: P plus the committed session files."""
    paths = ["P", "R/last-profile.json"]
    if os.path.exists(os.path.join(run_dir, "R", "session-notice.json")):
        paths.append("R/session-notice.json")
    return paths


def manifest_of_paths(run_dir, relatives):
    """A path/type/mode/size/sha256 manifest for the `unchanged` expectation."""
    entries = []
    for relative in relatives:
        path = os.path.join(run_dir, relative)
        if not os.path.exists(path):
            entries.append((relative, "missing", 0, 0, ""))
            continue
        if os.path.isfile(path):
            st = os.lstat(path)
            with open(path, "rb") as handle:
                digest = hashlib.sha256(handle.read()).hexdigest()
            entries.append((relative, "file", stat.S_IMODE(st.st_mode), st.st_size, digest))
            continue
        for dirpath, dirnames, filenames in os.walk(path):
            dirnames.sort()
            filenames.sort()
            for name in dirnames:
                child = os.path.join(dirpath, name)
                st = os.lstat(child)
                entries.append((os.path.relpath(child, run_dir), "dir",
                                stat.S_IMODE(st.st_mode), 0, ""))
            for name in filenames:
                child = os.path.join(dirpath, name)
                st = os.lstat(child)
                with open(child, "rb") as handle:
                    digest = hashlib.sha256(handle.read()).hexdigest()
                entries.append((os.path.relpath(child, run_dir), "file",
                                stat.S_IMODE(st.st_mode), st.st_size, digest))
    return entries


def check_unchanged(run_dir, relatives, before, label):
    """Fails when the chooser wrote anything into P or the committed session files."""
    after = manifest_of_paths(run_dir, relatives)
    if after == before:
        return True
    for old, new in zip(before, after):
        if old != new:
            fail(f"{label}: the chooser changed staged state {new[0]}: {old} -> {new}")
    if len(before) != len(after):
        fail(f"{label}: the chooser added or removed staged state ({len(before)} -> {len(after)})")
    fail(f"{label}: the chooser changed the staged tree")
    return False


def check_log(appdata, expectations, label):
    """Checks `logAbsent`, `logPresent` and `logCounts` against the frontend's own log."""
    absent = expectations.get("logAbsent", [])
    present = expectations.get("logPresent", [])
    counts = expectations.get("logCounts", {})
    for patterns in (absent, present):
        if not isinstance(patterns, list) or not all(isinstance(p, str) and p for p in patterns):
            fail(f"{label}: log patterns must be non-empty strings")
    if not isinstance(counts, dict) or not all(
            isinstance(pattern, str) and pattern and
            isinstance(count, int) and not isinstance(count, bool) and count >= 0
            for pattern, count in counts.items()):
        fail(f"{label}: logCounts must map non-empty strings to non-negative integers")
    if not absent and not present and not counts:
        return {}
    path = os.path.join(appdata, "logs", "es_log.txt")
    if not os.path.isfile(path):
        fail(f"{label}: the frontend did not write logs/es_log.txt")
    with open(path, encoding="utf-8", errors="replace") as handle:
        text = handle.read()
    for pattern in absent:
        if pattern in text:
            fail(f"{label}: es_log.txt contains {pattern!r}, which chooser mode must not log")
    for pattern in present:
        if pattern not in text:
            fail(f"{label}: es_log.txt does not contain {pattern!r}")
    for pattern, count in counts.items():
        actual = text.count(pattern)
        if actual != count:
            fail(f"{label}: expected {count} occurrences of {pattern!r}, got {actual}")
    return {"absent": list(absent), "present": list(present), "counts": dict(counts)}


def check_same_frames(captures, pairs, label):
    """Checks that two named captures in one launch have identical frame hashes."""
    for pair in pairs:
        if not isinstance(pair, list) or len(pair) != 2:
            fail(f"{label}: sameFrames entries must be [before, after]")
        left, right = pair
        if left not in captures or right not in captures:
            fail(f"{label}: sameFrames names a capture that was not taken")
        if captures[left]["hashes"] != captures[right]["hashes"]:
            fail(f"{label}: the screen changed between {left} and {right}")


def check_different_frames(captures, pairs, label):
    """Checks that two named captures in one launch have different frame hashes."""
    for pair in pairs:
        if not isinstance(pair, list) or len(pair) != 2:
            fail(f"{label}: differentFrames entries must be [before, after]")
        left, right = pair
        if left not in captures or right not in captures:
            fail(f"{label}: differentFrames names a capture that was not taken")
        if captures[left]["hashes"] == captures[right]["hashes"]:
            fail(f"{label}: the screen did not change between {left} and {right}")


def check_control_free(captures, names, label):
    """Fails when a captured scene line contains a control character."""
    for name in names:
        if name not in captures:
            fail(f"{label}: sceneControlFree names a capture that was not taken")
        for line in captures[name]["text"]:
            if any(ord(character) < 0x20 or ord(character) == 0x7f for character in line):
                fail(f"{label}: capture {name} contains a control character")


def check_scene_baseline(own_captures, baseline_captures, spec, label):
    """Compares a capture against a capture of an earlier scenario.

    Every baseline line must still be present, the only extra lines are the declared banner
    lines, and the frame hash either stays identical or changes as declared.
    """
    base = baseline_captures.get(spec.get("capture"))
    own = own_captures.get(spec.get("own"))
    if base is None:
        fail(f"{label}: the baseline capture {spec.get('capture')!r} was not taken")
    if own is None:
        fail(f"{label}: the own capture {spec.get('own')!r} was not taken")
    base_lines = base["text"]
    own_lines = own["text"]
    for line in base_lines:
        if line not in own_lines:
            fail(f"{label}: the baseline scene line {line!r} is missing")
    extra = [line for line in own_lines if line not in base_lines]
    expected = spec.get("addedLines", 0)
    if len(extra) != expected:
        fail(f"{label}: expected {expected} added scene lines, found {len(extra)}: {extra}")
    frame = spec.get("frame", "differs")
    if frame not in ("same", "differs"):
        fail(f"{label}: sceneBaseline.frame must be \"same\" or \"differs\"")
    same = list(own["hashes"]) == list(base["hashes"])
    if frame == "same" and not same:
        fail(f"{label}: the frame hash differs from the baseline")
    if frame == "differs" and same:
        fail(f"{label}: the frame hash equals the baseline")


BASELINE_SCHEMA = "esde.ui.scene-baseline"
BASELINE_VERSION = 1


def validate_scene_captures(captures, what):
    if not isinstance(captures, dict) or not captures:
        fail(f"{what}: captures must be a non-empty object")
    normalized = {}
    for scene, data in sorted(captures.items()):
        if not isinstance(scene, str) or not scene:
            fail(f"{what}: capture names must be non-empty strings")
        if not isinstance(data, dict) or set(data) != {"hashes", "text"}:
            fail(f"{what}: capture {scene!r} must contain only hashes and text")
        hashes = data["hashes"]
        text = data["text"]
        if not isinstance(hashes, (list, tuple)) or not all(
                isinstance(item, str) for item in hashes):
            fail(f"{what}: capture {scene!r} hashes must be a list of strings")
        if not isinstance(text, list) or not all(isinstance(line, str) for line in text):
            fail(f"{what}: capture {scene!r} text must be a list of strings")
        normalized[scene] = {"hashes": list(hashes), "text": list(text)}
    return normalized


def clear_baseline_output(path):
    try:
        os.unlink(path)
    except FileNotFoundError:
        return
    except OSError as error:
        fail(f"cannot remove stale scene baseline {path}: {error}")


def write_scene_baseline(path, scenario, captures):
    if not isinstance(scenario, str) or not scenario:
        fail("a scene baseline needs a non-empty scenario name")
    normalized = validate_scene_captures(captures, f"scene baseline {scenario}")
    document = {
        "schema": BASELINE_SCHEMA,
        "version": BASELINE_VERSION,
        "scenario": scenario,
        "captures": normalized,
    }
    directory = os.path.dirname(os.path.abspath(path))
    try:
        os.makedirs(directory, exist_ok=True)
        descriptor, temporary = tempfile.mkstemp(prefix=".scene-baseline-", suffix=".tmp",
                                                 dir=directory)
    except OSError as error:
        fail(f"cannot prepare scene baseline {path}: {error}")
    try:
        with os.fdopen(descriptor, "w", encoding="utf-8") as handle:
            json.dump(document, handle, indent=2, sort_keys=True)
            handle.write("\n")
        os.replace(temporary, path)
    except OSError as error:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        fail(f"cannot write scene baseline {path}: {error}")


def read_scene_baseline(path, scenario):
    try:
        with open(path, encoding="utf-8") as handle:
            document = json.load(handle)
    except FileNotFoundError:
        fail(f"scene baseline {path} is missing")
    except OSError as error:
        fail(f"cannot read scene baseline {path}: {error}")
    except UnicodeDecodeError as error:
        fail(f"scene baseline {path} is not valid UTF-8: {error}")
    except json.JSONDecodeError as error:
        fail(f"scene baseline {path} is not valid JSON: {error}")
    if not isinstance(document, dict) or set(document) != {"schema", "version", "scenario",
                                                           "captures"}:
        fail(f"scene baseline {path} must contain schema, version, scenario and captures")
    if document["schema"] != BASELINE_SCHEMA or document["version"] != BASELINE_VERSION:
        fail(f"scene baseline {path} has unsupported schema or version")
    if document["scenario"] != scenario:
        fail(f"scene baseline {path} is for {document['scenario']!r}, expected {scenario!r}")
    return validate_scene_captures(document["captures"], f"scene baseline {path}")


def check_request(run_dir, fixture_root, request, nonce):
    """Checks the switch request, comparing the whole file with only its two random fields masked."""
    if request is None:
        return {}

    relative = request.get("path", "R/switch-request.json")
    path = os.path.join(run_dir, relative)
    expect = request.get("expect")
    if expect == "absent":
        if os.path.exists(path):
            fail(f"{relative} exists, but the scenario expects no switch request")
        return {"expect": "absent"}
    if expect != "bytes":
        fail(f"{relative}: request.expect must be \"absent\" or \"bytes\"")
    if "golden" not in request:
        fail(f"{relative}: request.expect \"bytes\" needs a golden file")

    with open(path, "rb") as handle:
        actual = handle.read()
    with open(os.path.join(fixture_root, request["golden"]), "rb") as handle:
        expected = handle.read()

    text = actual.decode("utf-8", "replace")
    nonce_field = f'"sessionNonce":"{nonce}"'
    if text.count(nonce_field) != 1:
        fail(f"{relative} does not carry the run's session nonce exactly once")
    if len(REQUEST_ID_RE.findall(text)) != 1:
        fail(f"{relative} does not carry exactly one 32-hex requestId")
    normalized = text.replace(nonce_field, '"sessionNonce":"<nonce>"')
    normalized = REQUEST_ID_RE.sub('"requestId":"<requestId>"', normalized)
    expected_text = expected.decode("utf-8", "replace")
    if normalized != expected_text:
        print(normalized)
        fail(f"{relative} does not match {request['golden']} with only the requestId and nonce "
             "substituted")
    return {"expect": "bytes", "bytes": normalized}


def display_snapshot():
    mode = {
        "id": "1920x1080@60",
        "width": 1920,
        "height": 1080,
        "refreshHz": 60,
        "refreshMilliHz": 60000,
        "interlaced": False,
    }
    smaller = {
        "id": "1280x720@60",
        "width": 1280,
        "height": 720,
        "refreshHz": 60,
        "refreshMilliHz": 60000,
        "interlaced": False,
    }
    output_ref = {"name": "HDMI-A-1", "card": "/dev/dri/card1", "index": 0}
    return {
        "outputs": [{
            "name": "HDMI-A-1",
            "card": "/dev/dri/card1",
            "connected": True,
            "index": 0,
            "preferred": dict(mode),
            "modes": [dict(mode), dict(smaller)],
        }],
        "cap": {"width": 1920, "height": 1080},
        "capIgnored": False,
        "defaultMode": "1920x1080@60",
        "stored": None,
        "pending": None,
        "device": {
            "output": dict(output_ref),
            "mode": dict(mode),
            "validModes": [dict(mode), dict(smaller)],
        },
        "problem": None,
    }


def start_daemon_server(path, refusal=None, defaults=None, revisions=None, head=None):
    """A nitropied stand-in for a non-supervised launch that performs a live action.

    The frontend opens persistent subscriptions at startup (Bluetooth, and the display status
    stream when the build includes it), so the stand-in speaks the real protocol: it answers each
    subscribe with the requested canonical snapshots and keeps the connection open, answers
    device-settings and display-status reads, then records the one live-action request for the
    golden and returns the fixture's reply. The UI test driver never talks to it; only the
    frontend client does.
    """
    captured = {}
    ready = threading.Event()
    finished = threading.Event()
    subscribers = []
    subscriber_lock = threading.Lock()

    unavailable_bluetooth_snapshot = {
        "available": False,
        "powered": False,
        "adapterPath": "",
        "adapterName": "",
        "adapterAddress": "",
        "discovering": False,
        "lastError": "",
        "sequence": 0,
        "devices": [],
    }

    def recv_exact(connection, count):
        data = b""
        while len(data) < count:
            chunk = connection.recv(count - len(data))
            if not chunk:
                raise RuntimeError("the client closed before the frame was complete")
            data += chunk
        return data

    def send_response(connection, response):
        data = json.dumps(response, separators=(",", ":")).encode()
        connection.sendall(len(data).to_bytes(4, "big") + data)

    def serve_connection(connection):
        header = recv_exact(connection, 4)
        body = recv_exact(connection, int.from_bytes(header, "big"))
        request = json.loads(body)
        action = request.get("action")
        if action == "subscribe":
            topics = (request.get("payload") or {}).get("topics") or ["bluetooth"]
            subscribed = []
            snapshots = {}
            for topic in dict.fromkeys(topics):
                if topic == "bluetooth":
                    subscribed.append("bluetooth")
                    snapshots["bluetooth"] = unavailable_bluetooth_snapshot
                elif topic == "display":
                    subscribed.append("display")
                    snapshots["display"] = display_snapshot()
            if not subscribed:
                send_response(connection, {
                    "schema": "nitropie.rpc-response",
                    "version": 1,
                    "requestId": request["requestId"],
                    "status": "refused",
                    "error": "the mock daemon serves the bluetooth and display topics",
                })
                return
            send_response(connection, {
                "schema": "nitropie.rpc-response",
                "version": 1,
                "requestId": request["requestId"],
                "status": "ok",
                "result": {"subscribed": subscribed, "snapshots": snapshots},
            })
            with subscriber_lock:
                subscribers.append(connection)
            return
        if action == "display-status":
            send_response(connection, {
                "schema": "nitropie.rpc-response",
                "version": 1,
                "requestId": request["requestId"],
                "status": "ok",
                "result": display_snapshot(),
            })
            connection.close()
            return
        if action is not None and action.startswith("device-settings-"):
            scope = (request.get("payload") or {}).get("scope", "defaults")
            if action == "device-settings-scope":
                result = {"scope": scope, "settings": defaults or []}
            elif action == "device-settings-revisions":
                result = {"scope": scope, "revisions": revisions or []}
            elif head is None:
                send_response(connection, {
                    "schema": "nitropie.rpc-response",
                    "version": 1,
                    "requestId": request["requestId"],
                    "status": "refused",
                    "error": f"the {scope} scope has no head",
                })
                connection.close()
                return
            else:
                result = {"scope": scope, "revision": head}
            send_response(connection, {
                "schema": "nitropie.rpc-response",
                "version": 1,
                "requestId": request["requestId"],
                "status": "ok",
                "result": result,
            })
            connection.close()
            return
        captured["body"] = body
        response = {
            "schema": "nitropie.rpc-response",
            "version": 1,
            "requestId": request["requestId"],
            "status": "ok",
            "result": {},
        }
        if refusal is not None:
            response["status"] = "refused"
            response["error"] = refusal
            del response["result"]
        send_response(connection, response)
        connection.close()
        finished.set()

    def serve():
        server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        server.bind(path)
        server.listen(8)
        server.settimeout(0.1)
        ready.set()
        try:
            while not finished.is_set():
                try:
                    connection, _ = server.accept()
                except socket.timeout:
                    continue
                try:
                    serve_connection(connection)
                except (RuntimeError, ValueError):
                    connection.close()
        finally:
            with subscriber_lock:
                for connection in subscribers:
                    try:
                        connection.close()
                    except OSError:
                        pass
            server.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    if not ready.wait(5):
        fail("the fake daemon did not start")

    def stop():
        finished.set()
        thread.join(10)

    return {"path": path, "thread": thread, "captured": captured, "stop": stop}


def check_daemon_request(server, golden_path, nonce):
    server["thread"].join(10)
    body = server["captured"].get("body")
    if body is None:
        fail("the frontend did not send a request to the session daemon")
    text = body.decode("utf-8", "replace")
    nonce_field = f'"sessionNonce":"{nonce}"'
    if text.count(nonce_field) != 1:
        fail("the daemon request does not carry the run's session nonce exactly once")
    if len(REQUEST_ID_RE.findall(text)) != 1:
        fail("the daemon request does not carry exactly one 32-hex requestId")
    normalized = text.replace(nonce_field, '"sessionNonce":"<nonce>"')
    normalized = REQUEST_ID_RE.sub('"requestId":"<requestId>"', normalized)
    with open(golden_path, "rb") as handle:
        expected = handle.read().decode("utf-8", "replace")
    if normalized != expected:
        print(normalized)
        fail(f"the daemon request does not match {golden_path} with only the requestId and "
             "nonce substituted")
    return normalized


class WifiMockDaemon:
    """A nitropied stand-in for the native Wi-Fi UI scenarios.

    The frontend talks to it exactly as it talks to the real daemon: one persistent
    subscribe(["wifi"]) connection carrying snapshot events, and one short connection per
    wifi-* command. The fixture files stay the same as the old wpa_supplicant fake; the
    interfaces/bsss/networks/connected/passphrases fields are reduced into the published
    snapshot here.
    """

    def __init__(self, path, config):
        self.path = path
        self.config = config
        self.lock = threading.RLock()
        self.subscribers = []
        self.passive_subscribers = []
        self.requests = []
        self.timers = []
        self.stopping = False

        interfaces = config.get("interfaces") or []
        self.interface = interfaces[0] if interfaces else {"path": "", "ifname": ""}
        self.ipv4 = config.get("ipv4") or ""
        self.passphrases = dict(config.get("passphrases") or {})
        self.association_delay = int(config.get("associationDelayMs", 200))
        self.auth_failure_delay = int(config.get("authFailureDelayMs", 1500))
        self.scan_failure = config.get("scanFailure") or ""
        self.rfkill_transition_delay = int(config.get("rfkillTransitionDelayMs", 250))
        self.rfkill_poll = bool(config.get("rfkillPoll"))

        self.visible = {}
        for bss in config.get("bsss") or []:
            ssid = bss.get("ssid", "")
            if not ssid:
                continue
            signal = int(bss.get("signal", -100))
            existing = self.visible.get(ssid)
            if existing is None or signal > existing["signal"]:
                self.visible[ssid] = {
                    "signal": signal,
                    "key_mgmt": list(bss.get("keyMgmt") or []),
                }

        self.saved = {}
        network_paths = {}
        for network in config.get("networks") or []:
            ssid = network.get("ssid", "")
            if not ssid:
                continue
            self.saved[ssid] = network.get("keyMgmt") or "WPA-PSK"
            network_paths[network.get("path")] = ssid

        connected = config.get("connected") or {}
        self.connected_ssid = network_paths.get(connected.get("network"), None)

        self.powered = True
        self.hard_blocked = False
        self.scanning = False
        self.last_error = ""
        self.failed_ssid = ""
        self.needs_retry = False
        self.error_sequence = 0
        self.pending = {}
        self.sequence = 0


    def start(self):
        self.server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.server.bind(self.path)
        self.server.listen(16)
        self.server.settimeout(0.1)
        threading.Thread(target=self._accept_loop, daemon=True).start()
        return self

    def stop(self):
        with self.lock:
            self.stopping = True
            for timer in self.timers:
                timer.cancel()
            self.timers = []
            subscribers, self.subscribers = self.subscribers, []
            passive, self.passive_subscribers = self.passive_subscribers, []
        for connection in subscribers + passive:
            try:
                connection.close()
            except OSError:
                pass
        try:
            self.server.close()
        except OSError:
            pass

    @staticmethod
    def _recv_exact(connection, count):
        data = b""
        while len(data) < count:
            chunk = connection.recv(count - len(data))
            if not chunk:
                raise RuntimeError("the client closed before the frame was complete")
            data += chunk
        return data

    @staticmethod
    def _send(connection, frame):
        data = json.dumps(frame, separators=(",", ":")).encode()
        connection.sendall(len(data).to_bytes(4, "big") + data)

    def _accept_loop(self):
        while True:
            with self.lock:
                if self.stopping:
                    return
            try:
                connection, _ = self.server.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            threading.Thread(target=self._serve, args=(connection,), daemon=True).start()

    def _serve(self, connection):
        keep_open = False
        try:
            header = self._recv_exact(connection, 4)
            body = self._recv_exact(connection, int.from_bytes(header, "big"))
            request = json.loads(body)
            action = request.get("action")
            if action == "subscribe":
                topics = (request.get("payload") or {}).get("topics") or []
                with self.lock:
                    wifi_snapshot = self._snapshot_locked()
                    subscribed = []
                    snapshots = {}
                    if "wifi" in topics:
                        subscribed.append("wifi")
                        snapshots["wifi"] = wifi_snapshot
                    if "bluetooth" in topics:
                        subscribed.append("bluetooth")
                        snapshots["bluetooth"] = {
                            "available": False,
                            "powered": False,
                            "adapterPath": "",
                            "adapterName": "",
                            "adapterAddress": "",
                            "discovering": False,
                            "lastError": "",
                            "sequence": 0,
                            "devices": [],
                        }
                    if "display" in topics:
                        subscribed.append("display")
                        snapshots["display"] = display_snapshot()
                    if not subscribed:
                        self._send(connection, {
                            "schema": "nitropie.rpc-response",
                            "version": 1,
                            "requestId": request["requestId"],
                            "status": "refused",
                            "error": "the mock daemon serves the wifi, bluetooth and display topics",
                        })
                        return
                    self._send(connection, {
                        "schema": "nitropie.rpc-response",
                        "version": 1,
                        "requestId": request["requestId"],
                        "status": "ok",
                        "result": {"subscribed": subscribed, "snapshots": snapshots},
                    })
                    if "wifi" in topics:
                        self.subscribers.append(connection)
                    if "bluetooth" in topics or "display" in topics:
                        self.passive_subscribers.append(connection)
                keep_open = True
                return
            if action == "display-status":
                self._send(connection, {
                    "schema": "nitropie.rpc-response",
                    "version": 1,
                    "requestId": request["requestId"],
                    "status": "ok",
                    "result": display_snapshot(),
                })
                return
            self._record(request)
            if action == "wifi-snapshot":
                with self.lock:
                    result = {"snapshot": self._snapshot_locked()}
            else:
                self._apply(request)
                result = {"accepted": True}
            self._send(connection, {
                "schema": "nitropie.rpc-response",
                "version": 1,
                "requestId": request["requestId"],
                "status": "ok",
                "result": result,
            })
        except (OSError, RuntimeError, ValueError):
            pass
        finally:
            if not keep_open:
                try:
                    connection.close()
                except OSError:
                    pass


    @staticmethod
    def _valid_passphrase(passphrase):
        if passphrase is None:
            return False
        if len(passphrase) == 64:
            return all(character in "0123456789abcdefABCDEF" for character in passphrase)
        return 8 <= len(passphrase) <= 63 and all(0x20 <= ord(c) <= 0x7E for c in passphrase)

    @staticmethod
    def _signal_percentage(rssi):
        if rssi >= 0 or rssi <= -100:
            return 0
        return min(100, 2 * (rssi + 100))

    @staticmethod
    def _security(key_mgmt):
        if any(item in ("WPA-EAP", "IEEE8021X") for item in key_mgmt):
            return "enterprise", "wpaEap"
        if key_mgmt:
            if any("SAE" in item for item in key_mgmt) and not any("PSK" in item for item in key_mgmt):
                return "personal", "sae"
            return "personal", "wpaPsk"
        return "open", "none"

    def _network_rows(self):
        connected = self.connected_ssid is not None
        rows = []
        for ssid, entry in self.visible.items():
            security, key_mgmt = self._security(entry["key_mgmt"])
            rows.append({
                "ssid": ssid,
                "security": security,
                "preferredKeyMgmt": key_mgmt,
                "visible": True,
                "saved": ssid in self.saved,
                "connected": connected and ssid == self.connected_ssid,
                "rssi": entry["signal"],
                "signal": self._signal_percentage(entry["signal"]),
                "pending": self.pending.get(ssid, "none"),
            })
        for ssid in self.saved:
            if ssid in self.visible:
                continue
            security, key_mgmt = self._security([self.saved[ssid]])
            rows.append({
                "ssid": ssid,
                "security": security,
                "preferredKeyMgmt": key_mgmt,
                "visible": False,
                "saved": True,
                "connected": connected and ssid == self.connected_ssid,
                "rssi": -100,
                "signal": 0,
                "pending": self.pending.get(ssid, "none"),
            })

        def group(row):
            if row["connected"]:
                return 0
            if row["saved"] and row["visible"]:
                return 1
            if row["visible"]:
                return 2
            return 3

        rows.sort(key=lambda row: (group(row),
                                   -row["signal"] if group(row) in (1, 2) else 0,
                                   row["ssid"]))
        return rows

    def _snapshot_locked(self):
        self.sequence += 1
        return {
            "available": True,
            "powered": self.powered,
            "hardBlocked": self.hard_blocked,
            "interfacePath": self.interface.get("path", ""),
            "interfaceName": self.interface.get("ifname", ""),
            "state": "completed" if self.connected_ssid is not None else "disconnected",
            "scanning": self.scanning,
            "connected": self.connected_ssid is not None,
            "activeSsid": self.connected_ssid or "",
            "ipAddress": self.ipv4 if self.connected_ssid is not None else "",
            "lastError": self.last_error,
            "failedSsid": self.failed_ssid,
            "lastErrorNeedsPasswordRetry": self.needs_retry,
            "errorSequence": self.error_sequence,
            "sequence": self.sequence,
            "networks": self._network_rows(),
        }

    def _publish_locked(self):
        if self.stopping:
            return
        snapshot = self._snapshot_locked()
        frame = {
            "schema": "nitropie.rpc-event",
            "version": 1,
            "topic": "wifi",
            "snapshot": snapshot,
        }
        broken = []
        for connection in self.subscribers:
            try:
                self._send(connection, frame)
            except OSError:
                broken.append(connection)
        for connection in broken:
            try:
                connection.close()
            except OSError:
                pass
            self.subscribers.remove(connection)

    def _schedule(self, delay_ms, callback):
        def fire():
            if self.stopping:
                return
            callback()

        timer = threading.Timer(delay_ms / 1000.0, fire)
        timer.daemon = True
        with self.lock:
            self.timers = [entry for entry in self.timers if entry.is_alive()]
            self.timers.append(timer)
        timer.start()

    def _record(self, request):
        action = request.get("action")
        if not action or not action.startswith("wifi-"):
            return
        payload = request.get("payload") or {}
        self.requests.append({
            "action": action,
            "ssid": payload.get("ssid"),
            "passphrase": payload.get("passphrase"),
            "powered": payload.get("powered"),
        })


    def _apply(self, request):
        action = request.get("action")
        payload = request.get("payload") or {}
        if action == "wifi-set-powered":
            self._set_powered(bool(payload.get("powered")))
        elif action == "wifi-start-scan":
            self._start_scan()
        elif action == "wifi-connect":
            self._connect(payload.get("ssid"), None)
        elif action == "wifi-connect-with-password":
            self._connect(payload.get("ssid"), payload.get("passphrase"))
        elif action == "wifi-disconnect":
            with self.lock:
                self.connected_ssid = None
                self._publish_locked()
        elif action == "wifi-forget":
            self._forget(payload.get("ssid"))

    def _set_powered(self, powered):
        with self.lock:
            if powered == self.powered:
                return
            self.powered = powered
            self.scanning = False
            self.pending.clear()
            self.connected_ssid = None
            self.last_error = ""
            self.failed_ssid = ""
            self.needs_retry = False
            self._publish_locked()
            if powered:
                delay = self.rfkill_transition_delay if self.rfkill_poll else 0
                self._schedule(delay, self._start_scan)

    def _start_scan(self):
        with self.lock:
            if not self.powered or self.stopping:
                return
            if self.scan_failure:
                self.scanning = False
                self.last_error = "The scan failed"
                self.failed_ssid = ""
                self.needs_retry = False
                self.error_sequence += 1
                self._publish_locked()
                return
            if self.scanning:
                return
            self.scanning = True
            self._publish_locked()
        self._schedule(100, self._finish_scan)

    def _finish_scan(self):
        with self.lock:
            if not self.scanning:
                return
            self.scanning = False
            self._publish_locked()

    def _connect(self, ssid, passphrase):
        if not ssid:
            return
        with self.lock:
            if not self.powered:
                return
            if passphrase is not None and not self._valid_passphrase(passphrase):
                self.last_error = "Password must be between 8 and 63 characters"
                self.failed_ssid = ssid
                self.needs_retry = True
                self.error_sequence += 1
                self.pending.pop(ssid, None)
                self._publish_locked()
                return

            self.last_error = ""
            self.failed_ssid = ""
            self.needs_retry = False
            self.connected_ssid = None
            self.pending[ssid] = "connecting"
            self.scanning = True
            self._publish_locked()

            expected = self.passphrases.get(ssid)
            wrong_password = (passphrase is not None and expected is not None and
                              passphrase != expected)
            if wrong_password:
                self._schedule(self.auth_failure_delay, lambda: self._fail_auth(ssid))
            else:
                self._schedule(self.association_delay, lambda: self._complete(ssid))
        self._schedule(300, self._finish_scan)

    def _complete(self, ssid):
        with self.lock:
            if self.pending.get(ssid) != "connecting":
                return
            self.pending.pop(ssid, None)
            self.saved[ssid] = self.saved.get(ssid, "WPA-PSK")
            self.connected_ssid = ssid
            self.scanning = False
            self.last_error = ""
            self.failed_ssid = ""
            self.needs_retry = False
            self._publish_locked()

    def _fail_auth(self, ssid):
        with self.lock:
            if self.pending.get(ssid) != "connecting":
                return
            self.pending.pop(ssid, None)
            self.connected_ssid = None
            self.scanning = False
            self.last_error = "The Wi-Fi password was not accepted"
            self.failed_ssid = ssid
            self.needs_retry = True
            self.error_sequence += 1
            self._publish_locked()

    def _forget(self, ssid):
        with self.lock:
            if not ssid:
                return
            self.saved.pop(ssid, None)
            self.pending.pop(ssid, None)
            if self.connected_ssid == ssid:
                self.connected_ssid = None
            self._publish_locked()


    def state(self):
        with self.lock:
            return {
                "requests": [dict(entry) for entry in self.requests],
                "saved": sorted(self.saved),
                "connected": self.connected_ssid,
                "powered": self.powered,
            }

    def check_expectations(self, spec, label):
        expected = spec.get("rpc", [])
        state = self.state()
        actual = state["requests"]
        if len(actual) != len(expected):
            summary = [(entry["action"], entry["ssid"], entry["powered"],
                        entry["passphrase"] is not None) for entry in actual]
            fail(f"{label}: the Wi-Fi daemon received {len(actual)} requests, expected "
                 f"{len(expected)} (action, ssid, powered, hasPassphrase): {summary}")
        for index, (want, got) in enumerate(zip(expected, actual)):
            if want.get("action") != got["action"]:
                fail(f"{label}: Wi-Fi request {index} is {got['action']!r}, expected "
                     f"{want.get('action')!r}")
            for field in ("ssid", "powered"):
                if field in want and want[field] != got[field]:
                    fail(f"{label}: Wi-Fi request {index} ({got['action']}) has {field} "
                         f"{got[field]!r}, expected {want[field]!r}")
            if "passphrase" in want:
                if got["passphrase"] != want["passphrase"]:
                    fail(f"{label}: Wi-Fi request {index} ({got['action']}) carried a different "
                         "passphrase")
            if want.get("passphraseInvalid"):
                if got["passphrase"] is None or self._valid_passphrase(got["passphrase"]):
                    fail(f"{label}: Wi-Fi request {index} ({got['action']}) was expected to "
                         "carry an invalid passphrase")

        if "saved" in spec and state["saved"] != sorted(spec["saved"]):
            fail(f"{label}: the Wi-Fi daemon saved {state['saved']}, expected "
                 f"{sorted(spec['saved'])}")
        if "connected" in spec and state["connected"] != spec["connected"]:
            fail(f"{label}: the Wi-Fi daemon is connected to {state['connected']!r}, expected "
                 f"{spec['connected']!r}")
        return state


def stage_switch(fixture_root, run_dir, profile, switch):
    """Stages a two-profile profile-mode run with the session switch environment.

    The active profile is the standard `profile` fixture entry (HOME and appdata under the run
    directory); the second profile is appended to the generated catalog and gets its own P tree.
    R holds the switch request path, and each launch gets a fresh nonce and readiness pipe.
    """
    settings = switch.get("settings", {})
    extras = switch_settings_entries(settings) if settings else []
    extra_seed = [entry for entry in extras if entry["name"] not in POLICY_SETTING_NAMES]
    extra_policy = [entry for entry in extras if entry["name"] in POLICY_SETTING_NAMES]

    # The settings flush failure is a stored known-key row whose type no longer matches, plus a
    # trigger on a ui_settings revision insert. Every profile start reaches saveFile() through the
    # ApplicationRelease block, so the first commit happens at startup and is only logged; the
    # switch flush's retry then fails with the existing report text.
    flush_fail = switch.get("flushFail")
    if flush_fail is not None and flush_fail != "settings":
        fail("switch.flushFail must be \"settings\"")

    home, appdata, env = stage_profile(fixture_root, run_dir, profile,
                                       extra_seed=extra_seed, extra_policy=extra_policy,
                                       settings_fail=flush_fail is not None,
                                       pre_seed_ui=True, write_bundle=False)

    policy_names, seed, primary_metadata = profile_bundle_inputs(
        fixture_root, profile, extra_seed, extra_policy)
    policy = policy_settings_entries(home, appdata, policy_names)
    bundle_profiles = [(profile["id"], seed, primary_metadata)]

    # A single-profile fixture keeps the switch environment but declares no second profile; the
    # menu entry must stay hidden because there is nothing to switch to.
    single = switch.get("singleProfile", False)
    catalog_path = env["NITROPIE_PROFILE_CATALOG"]
    if not single:
        second = switch.get("second")
        if not isinstance(second, dict) or "id" not in second or "metadata" not in second:
            fail("switch.second needs an id and a metadata fixture file")
        second_id = second["id"]
        if not re.fullmatch(r"[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-"
                            r"[0-9a-f]{12}", second_id):
            fail(f"switch.second id {second_id!r} is not a canonical UUIDv4")

        second_dir = os.path.join(run_dir, "profiles", "second")
        second_home = os.path.join(second_dir, "home")
        for directory in (os.path.join(second_home, "ES-DE"),
                          os.path.join(second_home, "saves"),
                          os.path.join(second_home, ".config"),
                          os.path.join(second_home, ".local", "share"),
                          os.path.join(second_home, ".local", "state"),
                          os.path.join(second_home, ".cache")):
            os.makedirs(directory, exist_ok=True)
        metadata_source = os.path.join(fixture_root, second["metadata"])
        if not os.path.isfile(metadata_source):
            fail(f"missing switch metadata fixture {metadata_source}")
        with open(metadata_source, encoding="utf-8") as handle:
            second_metadata = json.load(handle)
        if second_metadata.get("id") != second_id:
            fail(f"{second['metadata']} carries {second_metadata.get('id')!r}, the scenario "
                 f"declares {second_id!r}")
        # The catalog still names second/profile.json; ES-DE maps it to second/profile.db. The
        # second profile has no non-policy seed needs, so its seeded payload is {}.
        second_spec = profile_spec_from_documents(second_metadata, [])
        add_ui_settings_to_seed(second_spec, [])
        seed_profile_database(os.path.join(second_dir, "profile.db"), second_spec)
        bundle_profiles.append((second_id, [], second_metadata))

        with open(catalog_path, encoding="utf-8") as handle:
            catalog = json.load(handle)
        # The catalog keeps naming the Phase 1 path; ES-DE maps it to profile.db.
        catalog["profiles"].append({
            "id": second_id,
            "metadata": os.path.join(second_dir, "profile.json"),
            "home": second_home,
            "appdata": os.path.join(second_home, "ES-DE"),
            "saves": os.path.join(second_home, "saves"),
            "xdgConfigHome": os.path.join(second_home, ".config"),
            "xdgDataHome": os.path.join(second_home, ".local", "share"),
            "xdgStateHome": os.path.join(second_home, ".local", "state"),
            "xdgCacheHome": os.path.join(second_home, ".cache"),
        })
        with open(catalog_path, "w", encoding="utf-8") as handle:
            json.dump(catalog, handle, indent=2, sort_keys=True)
            handle.write("\n")

    # One bundle covers every catalog profile.
    write_profile_settings_bundle(env["NITROPIE_PROFILE_SETTINGS"], policy, bundle_profiles)

    session_root = os.path.join(run_dir, "R")
    os.makedirs(session_root, exist_ok=True)
    nonce = os.urandom(16).hex()
    must_set = switch.get("mustSetPassword", False)
    if not isinstance(must_set, bool):
        fail("switch.mustSetPassword must be a boolean")
    env.update({
        "NITROPIE_SESSION_MODE": "profile",
        "NITROPIE_SESSION_NONCE": nonce,
        "NITROPIE_SESSION_ROOT": session_root,
        "NITROPIE_SWITCH_REQUEST": os.path.join(session_root, "switch-request.json"),
        # The supervisor exports the first-login flag to every profile child.
        "NITROPIE_MUST_SET_PASSWORD": "1" if must_set else "0",
    })
    return home, appdata, env, nonce


# ------------------------------------------------------------------ supervised

# The session events that describe the child lifecycle. Every other event is either a startup
# failure, a refusal or a diagnostic, and a supervised scenario forbids all of those.
SUPERVISED_EVENT_KEYS = ("event", "mode", "profileId", "source", "target", "kind",
                         "action")
SUPERVISED_LIFECYCLE = ("child-started", "child-ready", "switch-accepted", "action-accepted",
                        "rpc-accepted", "notice", "notice-cleared", "child-crashed",
                        "migration-failed", "migration-fallback-chooser")
SUPERVISED_FORBIDDEN = ("notice", "ready-rejected", "ready-timeout", "switch-rejected",
                        "child-crashed", "residue", "stragglers", "rpc-refused")
SUPERVISED_STATE_SCHEMA = "nitropie.profile-session-state"
SUPERVISED_LAST_SCHEMA = "nitropie.profile-last"
UUID4_RE = re.compile(r"[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}")


def canonical_json(document):
    """The canonical JSON encoding the session files use: sorted keys, no spaces, one newline."""
    return json.dumps(document, sort_keys=True, separators=(",", ":")) + "\n"


def write_canonical(path, document):
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(canonical_json(document))


def supervised_profiles(supervised):
    """Validates the declared profiles of a supervised scenario and returns them in order.

    A first-boot journey declares no profiles at all: the device starts empty and the wizard
    creates its admin. Every other journey needs at least two, so a switch has a destination.
    A profile may carry its authoritative row values (role and the three login flags, or the
    stored passcode hash) instead of the imported-admin/plain-user defaults.
    """
    profiles = supervised.get("profiles")
    onboarding = supervised.get("onboarding", False)
    if not isinstance(onboarding, bool):
        fail("supervised.onboarding must be a boolean")
    if not isinstance(profiles, list):
        fail("supervised.profiles must be a list")
    if onboarding and profiles:
        fail("a supervised first-boot journey starts without profiles")
    if not onboarding and len(profiles) < 2:
        fail("supervised.profiles must declare at least two profiles")
    optional = {"role", "requireForLogin", "requireForKiosk", "mustSetPassword",
                "passcodeHash"}
    declared = []
    for entry in profiles:
        if (not isinstance(entry, dict) or not {"key", "id", "metadata"} <= set(entry) or
                set(entry) - optional - {"key", "id", "metadata"}):
            fail("every supervised profile needs key, id and metadata, plus optional "
                 "role/requireForLogin/requireForKiosk/mustSetPassword/passcodeHash")
        for field in ("key", "id", "metadata"):
            if not isinstance(entry[field], str) or not entry[field]:
                fail(f"supervised.profiles: {field} must be a non-empty string")
        if not UUID4_RE.fullmatch(entry["id"]):
            fail(f"supervised.profiles: {entry['id']!r} is not a canonical UUIDv4")
        if os.path.basename(entry["metadata"]) != entry["metadata"]:
            fail(f"supervised.profiles: {entry['metadata']!r} must be a bare fixture file name")
        if entry["key"] in [other["key"] for other in declared]:
            fail(f"supervised.profiles: duplicate key {entry['key']!r}")
        if entry["id"] in [other["id"] for other in declared]:
            fail(f"supervised.profiles: duplicate id {entry['id']!r}")
        role = entry.get("role", "user")
        if role not in ("admin", "user"):
            fail(f"supervised.profiles {entry['key']!r}: role must be admin or user")
        for flag in ("requireForLogin", "requireForKiosk", "mustSetPassword"):
            if flag in entry and not isinstance(entry[flag], bool):
                fail(f"supervised.profiles {entry['key']!r}: {flag} must be a boolean")
        if "passcodeHash" in entry:
            check_passcode_hash(entry["passcodeHash"],
                                f"supervised.profiles {entry['key']}")
        require_login = entry.get("requireForLogin", role == "admin")
        must_set = entry.get("mustSetPassword", role == "admin")
        if role == "admin" and not require_login:
            fail(f"supervised.profiles {entry['key']!r}: an admin must require a login")
        if role == "admin" and not must_set and "passcodeHash" not in entry:
            fail(f"supervised.profiles {entry['key']!r}: an admin needs a passcode or "
                 "mustSetPassword")
        if require_login and not must_set and "passcodeHash" not in entry:
            fail(f"supervised.profiles {entry['key']!r}: a login-gated profile needs a "
                 "passcode hash or mustSetPassword")
        declared.append(entry)
    return declared


def profile_key_map(profiles):
    """The key-to-id map used by expectation entries, which name profiles by their key."""
    return {entry["key"]: entry["id"] for entry in profiles}


def resolve_profile_value(value, keys, what, staging=None):
    """Resolves a profile key in an expectation to its id; an id must be declared.

    `chooser` and `onboarding` are the pre-login sources. `$admin` is the admin the wizard
    created, read from the authoritative device database at check time because its id is
    generated by the supervisor.
    """
    if value is None:
        return None
    if not isinstance(value, str) or not value:
        fail(f"{what} must be a profile key, an id or null")
    if value in ("chooser", "onboarding"):
        return value
    if value in keys:
        return keys[value]
    if value in keys.values():
        return value
    if value == "$admin" and staging is not None:
        admin_id = created_admin_id(staging)
        if admin_id is None:
            fail(f"{what}: the scenario expects a created admin but device.db has none")
        return admin_id
    if value == "$guest":
        return GUEST_PROFILE_ID
    if value == "$signup" and staging is not None:
        signup_id = created_signup_id(staging)
        if signup_id is None:
            fail(f"{what}: the scenario expects a self-signup user but device.db has none")
        return signup_id
    fail(f"{what} names an undeclared profile {value!r}")


def created_admin_id(staging):
    """The admin the wizard created, or None. Read from the authoritative database."""
    database = os.path.join(staging["sessionRoot"], "device.db")
    if not os.path.isfile(database):
        return None
    connection = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
    try:
        row = connection.execute(
            "SELECT id FROM users WHERE role = 'admin' ORDER BY created_at, id LIMIT 1"
        ).fetchone()
    finally:
        connection.close()
    return None if row is None else row[0]


def created_signup_id(staging):
    """The self-signup user the chooser created (newest non-declared user), or None."""
    database = os.path.join(staging["sessionRoot"], "device.db")
    if not os.path.isfile(database):
        return None
    declared = set(staging["keys"].values())
    connection = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
    try:
        rows = connection.execute("SELECT id FROM users ORDER BY rowid DESC").fetchall()
    finally:
        connection.close()
    for (user_id,) in rows:
        if user_id not in declared:
            return user_id
    return None


def expects_token(expect, token):
    """True when a phase expectation names a runtime profile token."""
    for entry in expect.get("events", []):
        for field in ("profileId", "source", "target"):
            if entry.get(field) == token:
                return True
    for start in expect.get("starts", []):
        if start.get("profileId") == token:
            return True
    if expect.get("lastProfile") == token:
        return True
    if token in (expect.get("users") or {}):
        return True
    guest = expect.get("guest")
    return token == "$guest" and isinstance(guest, dict)


# The touch monitor is detached from the runner: the SIGKILLed wrapper leaves it reparented, so
# its exit/post-exit lines land asynchronously after the supervisor returns. Wait for its terminal
# marker before asserting the log, but never longer than this.
MONITOR_COMPLETION_TIMEOUT = 10.0

MONITOR_SOURCE = '# Per-child inotify monitor. No product code; the harness writes this file\n# into the run directory and starts one copy for every ES-DE child the session spawns.\nimport ctypes\nimport hashlib\nimport json\nimport os\nimport select\nimport struct\nimport sys\nimport time\n\nIN_ACCESS = 0x00000001\nIN_MODIFY = 0x00000002\nIN_ATTRIB = 0x00000004\nIN_CLOSE_WRITE = 0x00000008\nIN_OPEN = 0x00000020\nIN_MOVED_FROM = 0x00000040\nIN_MOVED_TO = 0x00000080\nIN_CREATE = 0x00000100\nIN_DELETE = 0x00000200\nIN_DELETE_SELF = 0x00000400\nIN_MOVE_SELF = 0x00000800\nIN_Q_OVERFLOW = 0x00004000\n\nFILE_MASK = (IN_ACCESS | IN_MODIFY | IN_ATTRIB | IN_CLOSE_WRITE | IN_OPEN |\n             IN_DELETE_SELF | IN_MOVE_SELF)\nDIR_MASK = IN_CREATE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_DELETE_SELF\n\n\ndef snapshot(paths):\n    document = {}\n    for path in paths:\n        try:\n            info = os.stat(path)\n            with open(path, "rb") as handle:\n                digest = hashlib.sha256(handle.read()).hexdigest()\n            document[path] = {"exists": True, "sha256": digest, "inode": info.st_ino,\n                              "mtimeNs": info.st_mtime_ns, "size": info.st_size}\n        except FileNotFoundError:\n            document[path] = {"exists": False}\n    return document\n\n\ndef events(log, buffer, watched):\n    while len(buffer) >= 16:\n        wd, mask, _cookie, length = struct.unpack_from("iIII", buffer, 0)\n        name = buffer[16:16 + length].split(b"\\0")[0].decode("utf-8", "replace")\n        buffer = buffer[16 + length:]\n        if mask & IN_Q_OVERFLOW:\n            log.write("overflow %d\\n" % time.monotonic_ns())\n            continue\n        entry = watched.get(wd)\n        if entry is None:\n            continue\n        path, basename = entry\n        if name and name != basename:\n            continue\n        log.write("event %d %s 0x%x %s\\n" % (time.monotonic_ns(), path, mask, name))\n    return buffer\n\n\ndef main():\n    pid = int(sys.argv[1])\n    log_path = sys.argv[2]\n    pre_path = sys.argv[3]\n    write_fd = int(sys.argv[4])\n    with open(pre_path, encoding="utf-8") as handle:\n        pre = json.load(handle)\n\n    libc = ctypes.CDLL("libc.so.6", use_errno=True)\n    descriptor = libc.inotify_init1(os.O_NONBLOCK | os.O_CLOEXEC)\n    if descriptor < 0:\n        os.write(write_fd, b"-")\n        raise SystemExit(66)\n\n    watched = {}\n    for path in pre:\n        basename = os.path.basename(path)\n        watched[libc.inotify_add_watch(descriptor, os.fsencode(os.path.dirname(path)),\n                                       DIR_MASK)] = (path, basename)\n        if os.path.exists(path):\n            watched[libc.inotify_add_watch(descriptor, os.fsencode(path), FILE_MASK)] = (\n                path, basename)\n\n    # The child\'s exit is the boundary: pidfd_open wakes exactly when the process dies, so\n    # there is no poll interval in which the session\'s next prepare could be attributed to it.\n    pidfd = os.pidfd_open(pid)\n\n    log = open(log_path, "w", encoding="utf-8", buffering=1)\n    log.write("armed %d n=%d pid=%d\\n" % (time.monotonic_ns(), len(pre), pid))\n    for path in sorted(pre):\n        log.write("watch %s exists=%s\\n" % (path, pre[path].get("exists")))\n    os.write(write_fd, b"a")\n    os.close(write_fd)\n\n    poller = select.poll()\n    poller.register(descriptor, select.POLLIN)\n    poller.register(pidfd, select.POLLIN)\n    exited = False\n    while not exited:\n        for ready, _mask in poller.poll(1000):\n            if ready == descriptor:\n                try:\n                    buffer = os.read(descriptor, 65536)\n                except BlockingIOError:\n                    continue\n                events(log, buffer, watched)\n            elif ready == pidfd:\n                exited = True\n\n    # Drain what the kernel queued before the exit was reported.\n    while True:\n        try:\n            buffer = os.read(descriptor, 65536)\n        except BlockingIOError:\n            break\n        if not buffer:\n            break\n        events(log, buffer, watched)\n\n    log.write("exit %d\\n" % time.monotonic_ns())\n    log.write("post-exit %s\\n" % json.dumps(snapshot(pre.keys()), sort_keys=True))\n    log.write("done %d\\n" % time.monotonic_ns())\n    log.close()\n\n\nif __name__ == "__main__":\n    main()\n'


CRASH_KILLER_SOURCE = '''# Kills the supervised frontend once the watched play_status row is committed. The wrapper
# execs the frontend, so this process is its child and knows the supervisor-visible pid.
import os
import signal
import sqlite3
import sys
import time
import urllib.parse

parent = int(sys.argv[1])
database = sys.argv[2]
system = sys.argv[3]
record_type = sys.argv[4]
record_path = sys.argv[5]
favorite = sys.argv[6] == "1"
timeout = float(sys.argv[7])

uri = "file:" + urllib.parse.quote(database) + "?mode=ro"
deadline = time.time() + timeout
while time.time() < deadline:
    connection = None
    try:
        connection = sqlite3.connect(uri, uri=True, timeout=1)
        row = connection.execute(
            "SELECT favorite FROM play_status WHERE system = ? AND record_type = ? "
            "AND record_path = ?", (system, record_type, record_path)).fetchone()
        if row is not None and bool(row[0]) == favorite:
            os.kill(parent, signal.SIGKILL)
            raise SystemExit(0)
    except sqlite3.Error:
        pass
    finally:
        if connection is not None:
            connection.close()
    time.sleep(0.05)
'''


def write_supervisor_wrapper(run_dir, binary, scenarios_dir, ledger_path, counters_dir,
                             start_failures, crash, watch_chooser, watch_profile_settings):
    """Writes the child entry point the supervisor runs instead of ES-DE.

    The supervisor hands each child the mode, the profile id and a fresh nonce. The wrapper picks
    the driver script from those values and a per-id start counter, records one ledger line, and
    replaces itself with the real frontend so the process the supervisor watches is the frontend.

    A scenario can inject two faults. A start failure ends the child before the frontend runs, so
    the supervisor sees a startup failure. A crash runs the frontend as a child, forwards its
    readiness line, waits until the favourite it watches has reached the profile state file, then
    kills the frontend and itself with SIGKILL, so the supervisor sees signal 9.
    """
    wrapper = os.path.join(run_dir, "bin", "start-child")
    os.makedirs(os.path.dirname(wrapper))
    touch_dir = os.path.join(run_dir, "touch")
    os.makedirs(touch_dir, exist_ok=True)
    monitor = os.path.join(touch_dir, "monitor.py")
    with open(monitor, "w", encoding="utf-8") as handle:
        handle.write(MONITOR_SOURCE)
    body = f"""#!{sys.executable}
import hashlib
import json
import os
import signal
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

SCENARIOS = {scenarios_dir!r}
LEDGER = {ledger_path!r}
COUNTERS = {counters_dir!r}
BINARY = {binary!r}
RUN = {run_dir!r}
TOUCH = {touch_dir!r}
MONITOR = {monitor!r}
KILLER = {CRASH_KILLER_SOURCE!r}
WATCH_PROFILE = {sorted(watch_profile_settings)!r}
WATCH_CHOOSER = {sorted(watch_chooser)!r}
START_FAILURES = {start_failures!r}
CRASH = {crash!r}

# The supervisor's stderr carries its JSON event log and every child inherits it. Move the
# frontend's own log to a per-child file so the two streams cannot splice into each other.
error_path = os.path.join(RUN, f"child-{{os.getpid()}}.err")
error_fd = os.open(error_path, os.O_CREAT | os.O_WRONLY | os.O_APPEND, 0o644)
os.dup2(error_fd, 2)
os.close(error_fd)

mode = os.environ.get("NITROPIE_SESSION_MODE", "")
profile = os.environ.get("NITROPIE_PROFILE_ID", "")
# The chooser is not in profile mode: it owns its own es_settings.xml. Both modes must leave the
# prepared profile.json files alone.
WATCH = WATCH_CHOOSER if mode == "chooser" else WATCH_PROFILE
key = "chooser" if mode == "chooser" else profile
counter = os.path.join(COUNTERS, key)
try:
    with open(counter, encoding="utf-8") as handle:
        index = int(handle.read().strip() or "0")
except FileNotFoundError:
    index = 0
index += 1
with open(counter, "w", encoding="utf-8") as handle:
    handle.write(str(index))

if mode == "chooser":
    numbered = f"chooser-{{index}}.txt"
    script = (numbered if os.path.isfile(os.path.join(SCENARIOS, numbered))
              else "chooser.txt")
else:
    script = f"{{profile}}-{{index}}.txt"
    # A profile the wizard created has an id the scenario cannot name, so a
    # journey may ship one script for any freshly created profile.
    if not os.path.isfile(os.path.join(SCENARIOS, script)):
        fallback = f"profile-{{index}}.txt"
        if os.path.isfile(os.path.join(SCENARIOS, fallback)):
            script = fallback

fault = None
if [key, index] in START_FAILURES:
    fault = "start-failure"
elif CRASH and CRASH["profileId"] == profile and CRASH["attempt"] == index:
    fault = "crash"

line = {{
    "mode": mode,
    "profileId": profile or None,
    "nonce": os.environ.get("NITROPIE_SESSION_NONCE", ""),
    "pid": os.getpid(),
    "home": os.environ.get("HOME", ""),
    "xdgRuntimeDir": os.environ.get("XDG_RUNTIME_DIR", ""),
    "script": script,
    "fault": fault,
    "profileSettings": os.environ.get("NITROPIE_PROFILE_SETTINGS"),
}}
with open(LEDGER, "a", encoding="utf-8") as handle:
    handle.write(json.dumps(line, sort_keys=True) + "\\n")

# No-touch proof. The snapshot is taken here, in the child, which the session starts only after
# prepare::run_derived has run, so it is the post-preparation state. The monitor is armed
# before the frontend exists and reports the same targets at the child's exit, so the bytes,
# inode and mtime comparison is scoped to the child's own lifetime.
def _touch_state(path):
    try:
        info = os.stat(path)
        with open(path, "rb") as handle:
            digest = hashlib.sha256(handle.read()).hexdigest()
        return {{"exists": True, "sha256": digest, "inode": info.st_ino,
                 "mtimeNs": info.st_mtime_ns, "size": info.st_size}}
    except FileNotFoundError:
        return {{"exists": False}}

def prepare_touch():
    document = {{path: _touch_state(path) for path in WATCH}}
    target = os.path.join(TOUCH, "pre-spawn-%d.json" % os.getpid())
    with open(target, "w", encoding="utf-8") as handle:
        json.dump(document, handle, sort_keys=True)
        handle.write("\\n")
    return document

def arm_touch(child_pid, document):
    target = os.path.join(TOUCH, "pre-spawn-%d.json" % child_pid)
    if not os.path.isfile(target):
        with open(target, "w", encoding="utf-8") as handle:
            json.dump(document, handle, sort_keys=True)
            handle.write("\\n")
    read_fd, write_fd = os.pipe()
    process = subprocess.Popen(
        [sys.executable, MONITOR, str(child_pid), os.path.join(
            TOUCH, "read-events-%d.log" % child_pid), target, str(write_fd)],
        pass_fds=(write_fd,), close_fds=True)
    os.close(write_fd)
    armed = os.read(read_fd, 1)
    os.close(read_fd)
    if armed != b"a":
        print("[supervised] FAIL the touch monitor did not arm", flush=True)
        sys.exit(65)
    return process

TOUCH_PRE = prepare_touch()

# Injected start failure: end before the frontend exists, so nothing acknowledges readiness.
if fault == "start-failure":
    sys.exit(70)

path = os.path.join(SCENARIOS, script)
if not os.path.isfile(path):
    print(f"[supervised] FAIL missing driver script {{path}}", flush=True)
    sys.exit(64)

os.environ["ES_DE_UI_TEST_SCRIPT"] = path
environment = dict(os.environ)
command = [BINARY, "--no-splash", "--gamelist-only", "--debug", "--resolution", "1280", "720"]

if fault != "crash":
    arm_touch(os.getpid(), TOUCH_PRE)
    os.execv(BINARY, command)

# Crash fault: keep this pid, which the supervisor watches, and replace this process with the
# frontend so its socket peer credentials name the live session child exactly as in production.
# A helper watches the play_status row and kills this pid (now the frontend) once the favourite
# is committed, which the supervisor sees as a crash. The frontend writes the readiness line
# itself, so the supervisor's ready pipe is passed through unchanged.
watch = CRASH["watch"]
database = os.path.join(RUN, "P", CRASH["profileId"], "profile.db")
killer = os.path.join(TOUCH, "crash-killer.py")
with open(killer, "w", encoding="utf-8") as handle:
    handle.write(KILLER)
subprocess.Popen(
    [sys.executable, killer, str(os.getpid()), database, watch["system"],
     watch["recordType"], watch["recordPath"], "1" if watch["favorite"] else "0",
     str(CRASH["timeout"])],
    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, close_fds=True)
arm_touch(os.getpid(), TOUCH_PRE)
os.execv(BINARY, command)
"""
    with open(wrapper, "w", encoding="utf-8") as handle:
        handle.write(body)
    os.chmod(wrapper, 0o755)
    return wrapper


# Device database schema v2 (pkgs/nitropied/src/device.rs). The harness writes the same
# tables, CHECK constraints and seeded scopes the supervisor owns, so a supervised scenario starts
# from the authoritative store instead of a declarative catalog.
DEVICE_SCHEMA = """
CREATE TABLE users (
    id                TEXT PRIMARY KEY,
    display_name      TEXT NOT NULL,
    avatar_id         TEXT NOT NULL,
    role              TEXT NOT NULL CHECK (role IN ('admin', 'user')),
    passcode_hash     TEXT,
    require_for_login INTEGER NOT NULL DEFAULT 0 CHECK (require_for_login IN (0, 1)),
    require_for_kiosk INTEGER NOT NULL DEFAULT 0 CHECK (require_for_kiosk IN (0, 1)),
    must_set_password INTEGER NOT NULL DEFAULT 0 CHECK (must_set_password IN (0, 1)),
    created_at        TEXT NOT NULL,
    CHECK (role != 'admin' OR require_for_login = 1),
    CHECK (role != 'admin' OR must_set_password = 1 OR passcode_hash IS NOT NULL),
    CHECK (require_for_login = 0 OR must_set_password = 1 OR passcode_hash IS NOT NULL),
    CHECK (require_for_kiosk = 0 OR passcode_hash IS NOT NULL)
);

CREATE TABLE global_settings (
    scope      TEXT NOT NULL CHECK (scope IN ('global_unprivileged', 'global_privileged', 'seed_defaults')),
    key        TEXT NOT NULL,
    value_type TEXT NOT NULL CHECK (value_type IN ('bool', 'int', 'float', 'string')),
    value_text TEXT NOT NULL,
    PRIMARY KEY (scope, key)
);

CREATE TABLE revisions (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    scope       TEXT NOT NULL CHECK (scope IN ('global_unprivileged', 'global_privileged', 'seed_defaults')),
    parent_id   INTEGER REFERENCES revisions(id),
    actor_id    TEXT,
    summary     TEXT NOT NULL,
    created_at  TEXT NOT NULL,
    snapshot    TEXT NOT NULL
);

CREATE TABLE scope_heads (
    scope       TEXT PRIMARY KEY CHECK (scope IN ('global_unprivileged', 'global_privileged', 'seed_defaults')),
    revision_id INTEGER NOT NULL REFERENCES revisions(id)
);
"""

DEVICE_SCOPES = ("global_unprivileged", "global_privileged", "seed_defaults")
DEVICE_CREATED_AT = "2026-12-01T00:00:00Z"

# The deterministic PBKDF2 of the default Guest Konami passcode (1122343465) with the fixed
# factory salt. Byte-identical to the supervisor's seeded value and the shared golden vector.
DEVICE_GUEST_PASSCODE_HASH = (
    "pbkdf2_sha256$100000$bml0cm9waWUtZ3Vlc3QhIQ=="
    "$vgeEZrijjImmSsUW8YVJFbBxgKuEfcnHmDejk1s0rpQ="
)

# The PBKDF2 of "000000" from the shared golden vectors. A supervised journey that is not about
# the first-login wizard seeds its default admin with this passcode already set, so the real
# first-login modal does not sit on top of a switch or migration journey. The first-login
# journeys declare mustSetPassword explicitly instead.
DEVICE_ADMIN_PASSCODE_HASH = (
    "pbkdf2_sha256$100000$MDEyMzQ1Njc4OWFiY2RlZg=="
    "$ZvY2g3BT4Rs2j8QIg274jQD+LnFlIp5h6UMZSXGwMCI="
)


def seed_device_database(path, entries, seed_defaults, admin_id, guest_require_passcode=True,
                         guest_passcode_hash=DEVICE_GUEST_PASSCODE_HASH, unprivileged=()):
    """Writes R/device.db with schema v2, the fixture users and the seeded scopes.

    The default profile is an admin (login required, passcode already set) and every other
    profile is a plain user, unless the scenario declares role/requireForLogin/requireForKiosk/
    mustSetPassword/passcodeHash. Seeds come from the scenario's non-policy settings, exactly
    what the device configuration's seedDefaults preset carries.
    """
    os.makedirs(os.path.dirname(path), exist_ok=True)
    connection = sqlite3.connect(path, isolation_level=None)
    try:
        connection.execute("PRAGMA journal_mode = WAL")
        connection.execute("PRAGMA foreign_keys = ON")
        connection.executescript(DEVICE_SCHEMA)
        connection.execute("PRAGMA user_version = 2")
        connection.execute("BEGIN IMMEDIATE")
        scopes = {
            "global_unprivileged": list(unprivileged),
            "global_privileged": [
                {"name": "EnableGuestProfile", "type": "bool", "value": "true"},
                {"name": "AllowSelfSignup", "type": "bool", "value": "true"},
                {"name": "GuestPasscodeHash", "type": "string",
                 "value": guest_passcode_hash},
                {"name": "GuestRequirePasscode", "type": "bool",
                 "value": "true" if guest_require_passcode else "false"},
            ],
            "seed_defaults": seed_defaults,
        }
        for scope in DEVICE_SCOPES:
            for entry in scopes[scope]:
                connection.execute(
                    "INSERT INTO global_settings (scope, key, value_type, value_text) "
                    "VALUES (?, ?, ?, ?)",
                    (scope, entry["name"], entry["type"], entry["value"]))
        for entry in entries:
            imported_admin = entry["id"] == admin_id
            role = entry.get("role", "admin" if imported_admin else "user")
            admin = role == "admin"
            require_login = entry.get("requireForLogin", admin)
            require_kiosk = entry.get("requireForKiosk", False)
            must_set = entry.get("mustSetPassword", False)
            passcode_hash = entry.get("passcodeHash")
            if admin and not must_set and passcode_hash is None:
                # A settled admin: the imported row would carry must_set_password = 1, but a
                # journey that is not about the first-login wizard starts with the passcode set.
                passcode_hash = DEVICE_ADMIN_PASSCODE_HASH
            connection.execute(
                "INSERT INTO users (id, display_name, avatar_id, role, passcode_hash, "
                "require_for_login, require_for_kiosk, must_set_password, created_at) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                (entry["id"], entry["displayName"], entry["avatar"], role, passcode_hash,
                 1 if require_login else 0, 1 if require_kiosk else 0,
                 1 if must_set else 0, DEVICE_CREATED_AT))
        for scope in DEVICE_SCOPES:
            rows = connection.execute(
                "SELECT key, value_type, value_text FROM global_settings "
                "WHERE scope = ? ORDER BY key", (scope,)).fetchall()
            snapshot = {key: {"type": kind, "value": value}
                        for key, kind, value in rows}
            cursor = connection.execute(
                "INSERT INTO revisions (scope, parent_id, actor_id, summary, created_at, "
                "snapshot) VALUES (?, NULL, 'system', 'factory defaults', ?, ?)",
                (scope, DEVICE_CREATED_AT,
                 json.dumps(snapshot, ensure_ascii=False, separators=(",", ":"),
                            sort_keys=True)))
            connection.execute(
                "INSERT INTO scope_heads (scope, revision_id) VALUES (?, ?)",
                (scope, cursor.lastrowid))
        connection.execute("COMMIT")
        connection.execute("PRAGMA wal_checkpoint(TRUNCATE)")
    finally:
        connection.close()
    os.chmod(path, 0o640)
    os.chmod(os.path.dirname(path), 0o700)


def stage_supervised(fixture_root, run_dir, supervised, binary, supervisor, scenarios_dir):
    """Stages a real session for the compiled supervisor around the real frontend binary.

    The staged tree is the production shape: four disjoint roots (library, profiles, session and
    backups), the canonical per-profile layout, the catalog, a complete migration receipt and its
    inventory, plus the neutral chooser home. Nothing below the roots is pre-populated with state
    the frontend would write, so the assertions see only what the run itself produced.
    """
    profiles = supervised_profiles(supervised)
    keys = profile_key_map(profiles)
    default_key = supervised.get("default")
    if supervised.get("onboarding"):
        if default_key is not None:
            fail("a supervised first-boot journey declares no default profile")
        default_id = None
    else:
        if default_key not in keys:
            fail(f"supervised.default {default_key!r} is not a declared profile key")
        default_id = keys[default_key]

    # Scenario faults. They live in the wrapper, not in the frontend: the real binary has no
    # failure hook, and the supervisor contract is what these journeys exercise.
    faults = supervised.get("faults", {})
    if not isinstance(faults, dict):
        fail("supervised.faults must be an object")
    start_failures = []
    for entry in faults.get("startFailure", []):
        if not isinstance(entry, dict) or set(entry) - {"profileId", "attempt"}:
            fail("supervised.faults.startFailure entries need profileId and attempt")
        key = entry.get("profileId")
        if key == "chooser":
            resolved = "chooser"
        else:
            resolved = resolve_profile_value(key, keys, "faults.startFailure profileId")
        attempt = entry.get("attempt", 1)
        if not isinstance(attempt, int) or attempt < 1:
            fail("faults.startFailure attempt must be a positive integer")
        start_failures.append([resolved, attempt])
    crash = faults.get("crash")
    if crash is not None:
        if not isinstance(crash, dict) or set(crash) - {"profileId", "attempt", "watch",
                                                        "timeout"}:
            fail("supervised.faults.crash needs profileId, attempt, watch and timeout")
        watch = crash.get("watch")
        if not isinstance(watch, dict):
            fail("faults.crash watch must be a play_status query object")
        for field in ("system", "recordType", "recordPath"):
            if not isinstance(watch.get(field), str) or not watch[field]:
                fail(f"faults.crash watch {field} must be a non-empty string")
        if not isinstance(watch.get("favorite"), bool):
            fail("faults.crash watch favorite must be a boolean")
        crash = {
            "profileId": resolve_profile_value(crash.get("profileId"), keys,
                                               "faults.crash profileId"),
            "attempt": crash.get("attempt", 1),
            "watch": watch,
            "timeout": crash.get("timeout", 30),
        }
        if not isinstance(crash["attempt"], int) or crash["attempt"] < 1:
            fail("faults.crash attempt must be a positive integer")
        if not isinstance(crash["timeout"], (int, float)) or crash["timeout"] <= 0:
            fail("faults.crash timeout must be a positive number")

    session_root = os.path.join(run_dir, "R")
    profiles_root = os.path.join(run_dir, "P")
    library_root = os.path.join(run_dir, "L")
    migrate = supervised.get("migrate", False)
    if not isinstance(migrate, bool):
        fail("supervised.migrate must be a boolean")
    corrupt_key = supervised.get("corrupt")
    corrupt_id = (resolve_profile_value(corrupt_key, keys, "corrupt")
                  if corrupt_key is not None else None)
    last_key = supervised.get("last")
    last_id = (resolve_profile_value(last_key, keys, "last")
               if last_key is not None else None)
    resume_key = supervised.get("resume")
    resume_id = (resolve_profile_value(resume_key, keys, "resume")
                 if resume_key is not None else None)
    backup_root = os.path.join(run_dir, "B")
    runtime_dir = os.path.join(run_dir, "runtime")
    chooser_home = os.path.join(session_root, "chooser-home")
    for directory in (session_root, os.path.join(profiles_root), library_root, backup_root,
                      runtime_dir):
        os.makedirs(directory)
    os.chmod(session_root, 0o700)
    os.chmod(runtime_dir, 0o700)
    os.makedirs(chooser_home)
    os.chmod(chooser_home, 0o700)

    # Supervised profiles use the catalog's per-profile home/appdata as their roots, so the bundle
    # carries no ROMDirectory/MediaDirectory policy (the defaults are exactly those roots). Each
    # profile gets the fixture's non-policy settings as its seed.
    supervised_settings = read_settings_xml(
        os.path.join(fixture_root, "settings", "es_settings.xml"))
    # A scenario can enforce additional policy keys, exactly as the module's settings.policy does.
    scenario_policy = supervised.get("policy", [])
    if not isinstance(scenario_policy, list):
        fail("supervised.policy must be a list of {name,type,value} entries")
    for entry in scenario_policy:
        if (not isinstance(entry, dict) or set(entry) != {"name", "type", "value"} or
                not all(isinstance(entry[key], str) for key in entry)):
            fail(f"supervised.policy entry {entry!r} needs name, type and value strings")
    scenario_seed = supervised.get("seed", [])
    if not isinstance(scenario_seed, list):
        fail("supervised.seed must be a list of {name,type,value} entries")
    for entry in scenario_seed:
        if (not isinstance(entry, dict) or set(entry) != {"name", "type", "value"} or
                not all(isinstance(entry[key], str) for key in entry)):
            fail(f"supervised.seed entry {entry!r} needs name, type and value strings")
    supervised_policy, supervised_seed = split_settings_entries(
        supervised_settings, extra_seed=scenario_seed, extra_policy=scenario_policy)
    # profile.json and es_settings.xml of every profile, plus the chooser's settings: the exact
    # files the session prepares before a spawn and the frontend must never touch.
    watch_profiles = []
    watch_profile_settings = []
    chooser_settings = os.path.join(chooser_home, "ES-DE", "settings", "es_settings.xml")

    entries = []
    homes = {}
    for profile in profiles:
        base = os.path.join(profiles_root, profile["id"])
        home = os.path.join(base, "home")
        appdata = os.path.join(home, "ES-DE")
        for directory in (os.path.join(appdata, "settings"),
                          os.path.join(appdata, "custom_systems"),
                          os.path.join(appdata, "profile-state"),
                          os.path.join(home, "saves"),
                          os.path.join(home, "ROMs", "snes"),
                          os.path.join(home, "config"),
                          os.path.join(home, "data"),
                          os.path.join(home, "state"),
                          os.path.join(home, "cache")):
            os.makedirs(directory, exist_ok=True)
        settings_path = os.path.join(appdata, "settings", "es_settings.xml")
        shutil.copyfile(os.path.join(fixture_root, "settings", "es_settings.xml"),
                        settings_path)
        shutil.copyfile(os.path.join(fixture_root, "custom_systems", "es_systems.xml"),
                        os.path.join(appdata, "custom_systems", "es_systems.xml"))
        rom_source = os.path.join(fixture_root, "roms", "snes")
        for name in sorted(os.listdir(rom_source)):
            shutil.copyfile(os.path.join(rom_source, name),
                            os.path.join(home, "ROMs", "snes", name))
        metadata_path = os.path.join(base, "profile.json")
        metadata_source = os.path.join(fixture_root, profile["metadata"])
        with open(metadata_source, encoding="utf-8") as handle:
            metadata = json.load(handle)
        if metadata.get("id") != profile["id"]:
            fail(f"{profile['metadata']} carries {metadata.get('id')!r}, the scenario declares "
                 f"{profile['id']!r}")
        display_name = metadata.get("displayName")
        avatar = metadata.get("avatar")
        if not isinstance(display_name, str) or not display_name:
            fail(f"{profile['metadata']} has no displayName")
        if not isinstance(avatar, str) or not avatar:
            fail(f"{profile['metadata']} has no avatar")
        # The supervisor compares the catalog path string to <profiles_root>/<id>/profile.json
        # but never requires the file; ES-DE maps that path to <id>/profile.db. Only the database
        # is staged. (pkgs/nitropie-session/src/validate.rs, validate_layout.)
        if migrate:
            # Stage the Phase 1 files and no database; the session's migration hook
            # builds profile.db from them through the real CLI. A scenario may stage a corrupt
            # primary with a .bak for one profile: the CLI refuses it and the hook must not
            # retry from the backup.
            if profile["id"] == corrupt_id:
                with open(metadata_path, "w", encoding="utf-8") as handle:
                    handle.write("not json\n")
                with open(metadata_path + ".bak", "w", encoding="utf-8") as handle:
                    handle.write("{}")
            else:
                shutil.copyfile(metadata_source, metadata_path)
        else:
            profile_spec = profile_spec_from_documents(metadata, [])
            add_ui_settings_to_seed(profile_spec, supervised_seed)
            seed_profile_database(os.path.join(base, "profile.db"), profile_spec)
        watch_profiles.append(metadata_path)
        watch_profile_settings.append(metadata_path)
        watch_profile_settings.append(settings_path)
        entry = {
            "id": profile["id"],
            "displayName": display_name,
            "avatar": avatar,
            "metadata": metadata_path,
            "home": home,
            "appdata": appdata,
            "saves": os.path.join(home, "saves"),
            "xdgConfigHome": os.path.join(home, "config"),
            "xdgDataHome": os.path.join(home, "data"),
            "xdgStateHome": os.path.join(home, "state"),
            "xdgCacheHome": os.path.join(home, "cache"),
        }
        # The authoritative row values a journey declares; the seed writer applies the
        # imported-admin/plain-user defaults for whatever is absent.
        for field in ("role", "requireForLogin", "requireForKiosk", "mustSetPassword",
                      "passcodeHash"):
            if field in profile:
                entry[field] = profile[field]
        entries.append(entry)
        homes[profile["key"]] = home

    shutil.copytree(os.path.join(fixture_root, "library", "gamelists"),
                    os.path.join(library_root, "gamelists"))
    shared_roms = os.path.join(library_root, "roms", "snes")
    os.makedirs(shared_roms, exist_ok=True)
    os.makedirs(os.path.join(library_root, "media"), exist_ok=True)
    rom_source = os.path.join(fixture_root, "roms", "snes")
    for name in sorted(os.listdir(rom_source)):
        shutil.copyfile(os.path.join(rom_source, name), os.path.join(shared_roms, name))

    avatars_dir = os.path.join(profiles_root, "avatars")
    os.makedirs(avatars_dir)
    manifest_source = os.path.join(fixture_root, "avatars.json")
    shutil.copyfile(manifest_source, os.path.join(avatars_dir, "avatars.json"))
    with open(manifest_source, encoding="utf-8") as handle:
        manifest = json.load(handle)
    png = tiny_png()
    for avatar in manifest.get("avatars", []):
        name = avatar.get("file")
        if not isinstance(name, str) or not name or os.path.basename(name) != name:
            fail(f"{manifest_source}: an avatar file must be a bare file name")
        with open(os.path.join(avatars_dir, name), "wb") as handle:
            handle.write(png)

    if last_id is not None:
        write_json(os.path.join(session_root, "last-profile.json"), {
            "schema": "nitropie.profile-last",
            "version": 1,
            "profileId": last_id,
            "committedAt": "2026-12-01T00:00:00Z",
        })
    if resume_id is not None:
        # Stage the state a crashed session leaves behind in this boot, so the supervisor resumes
        # the profile instead of a cold boot. The boot id is the one the session will read.
        with open("/proc/sys/kernel/random/boot_id", encoding="utf-8") as handle:
            boot_id = handle.read().strip()
        write_json(os.path.join(session_root, "session-state.json"), {
            "schema": "nitropie.profile-session-state",
            "version": 1,
            "phase": "running",
            "active": resume_id,
            "target": None,
            "nonce": None,
            "lastRequestId": None,
            "bootId": boot_id,
        })

    ledger_path = os.path.join(run_dir, "ledger.jsonl")
    counters_dir = os.path.join(run_dir, "counters")
    os.makedirs(counters_dir)
    wrapper = write_supervisor_wrapper(run_dir, binary, scenarios_dir, ledger_path, counters_dir,
                                      start_failures, crash,
                                      watch_profiles + [chooser_settings],
                                      watch_profile_settings)
    supervisor_home = os.path.join(run_dir, "supervisor-home")
    os.makedirs(supervisor_home)
    # The session produces R/profile-settings.json and exports it to its profile children; the
    # harness no longer stages a bundle for the supervised path.
    session_bundle_path = os.path.join(session_root, "profile-settings.json")
    env = base_environment(supervisor_home, os.path.join(supervisor_home, "ES-DE"), run_dir)
    env["XDG_RUNTIME_DIR"] = runtime_dir
    env["MESA_SHADER_CACHE_DISABLE"] = "1"

    migration_tool = os.path.join(os.path.dirname(os.path.abspath(binary)), "es-de-migration")
    if not os.path.isfile(migration_tool):
        migration_tool = os.path.join(os.path.dirname(os.path.abspath(binary)), "..",
                                      "libexec", "es-de", "es-de-migration")
    migration_tool = os.path.abspath(migration_tool)
    if not os.path.isfile(migration_tool):
        fail(f"the supervised session needs the migration tool for migratorExec: "
             f"{migration_tool}")

    config = {
        "apiVersion": "nitropie.sh/v1alpha1",
        "kind": "ProfileConfig",
        "metadata": {"name": "ui-test"},
        "spec": {
            "libraryRoot": library_root,
            "profilesRoot": profiles_root,
            "sessionRoot": session_root,
            "backupRoot": backup_root,
            "exec": [wrapper],
            "chooserExec": [wrapper],
            # The per-profile Phase 1 migration tool next to the frontend binary: the dev-loop
            # places it beside es-de, the packaged frontend in ../libexec/es-de.
            "migratorExec": migration_tool,
            "mediaRoot": os.path.join(library_root, "media"),
            "romsRoot": os.path.join(library_root, "roms"),
            "settingsPolicy": supervised_policy,
            # Profiles are authoritative rows in R/device.db, not declarations. The factory
            # seedDefaults preset is copied into every new profile by the supervisor.
            "seedDefaults": supervised_seed,
            "templates": [],
        },
    }
    config_path = os.path.join(run_dir, "profile-config.json")
    write_canonical(config_path, config)
    guest_require = supervised.get("guestRequirePasscode", True)
    if not isinstance(guest_require, bool):
        fail("supervised.guestRequirePasscode must be a boolean")
    unprivileged = supervised.get("globalUnprivileged", [])
    if not isinstance(unprivileged, list):
        fail("supervised.globalUnprivileged must be a list of settings")
    for entry in unprivileged:
        if (not isinstance(entry, dict) or set(entry) != {"name", "type", "value"} or
                not all(isinstance(entry[field], str) and entry[field]
                        for field in ("name", "type", "value"))):
            fail("supervised.globalUnprivileged entries need name, type and value strings")
    seed_device_database(os.path.join(session_root, "device.db"), entries,
                         supervised_seed, default_id,
                         guest_require_passcode=guest_require,
                         unprivileged=unprivileged)

    cgroup_path = os.path.join(run_dir, "cgroup-procs")
    facts_path = os.path.join(run_dir, "process-facts.json")
    evidence_path = os.path.join(run_dir, "process-evidence.jsonl")
    runner_path = os.path.join(run_dir, "run-session")
    script = """#!/bin/sh
set -u
run_dir=@RUN_DIR@
session_root=@SESSION_ROOT@
facts=@FACTS@
cgroup=@CGROUP@
evidence=@EVIDENCE@
supervisor=@SUPERVISOR@
config=@CONFIG@
daemon_pid=
session_pid=
now_ms() { date +%s%3N; }
record() { printf '%s\\n' "$1" >> "$evidence"; }
cleanup() {
  [ -n "$session_pid" ] && kill "$session_pid" 2>/dev/null || true
  [ -n "$daemon_pid" ] && kill "$daemon_pid" 2>/dev/null || true
}
trap 'cleanup; exit 1' TERM INT
# Each phase owns its fixture facts: a stale MainPID from the previous phase would be read before
# this phase's session publishes its own, and the daemon would refuse the peer.
rm -f "$facts" "$cgroup" "$facts.tmp" "$cgroup.tmp"
export NITROPIE_CHECK_PROCESS_FACTS="$facts"
daemon_start=$(now_ms)
"$supervisor" daemon --config-file "$config" --session-unit es-de.service \\
  --session-uid "$(id -u)" --session-cgroup /check/session &
daemon_pid=$!
record "{\\"process\\":\\"daemon\\",\\"event\\":\\"started\\",\\"pid\\":$daemon_pid,\\"atMs\\":$daemon_start}"
socket="$session_root/nitropied-session.sock"
deadline=$((daemon_start + 30000))
while [ ! -S "$socket" ]; do
  if ! kill -0 "$daemon_pid" 2>/dev/null; then
    wait "$daemon_pid"
    dstatus=$?
    record "{\\"process\\":\\"daemon\\",\\"event\\":\\"exited-before-ready\\",\\"pid\\":$daemon_pid,\\"status\\":$dstatus,\\"atMs\\":$(now_ms)}"
    cleanup
    exit 1
  fi
  if [ "$(now_ms)" -ge "$deadline" ]; then
    record "{\\"process\\":\\"daemon\\",\\"event\\":\\"start-timeout\\",\\"pid\\":$daemon_pid,\\"atMs\\":$(now_ms)}"
    cleanup
    exit 1
  fi
  sleep 0.02
done
record "{\\"process\\":\\"daemon\\",\\"event\\":\\"ready\\",\\"pid\\":$daemon_pid,\\"atMs\\":$(now_ms)}"
session_start=$(now_ms)
"$supervisor" session --config-file "$config" --ready-timeout-secs 60 \\
  --backoff-seconds 0.05 --cgroup-procs-file "$cgroup" &
session_pid=$!
printf '%s\\n' "$session_pid" > "$cgroup.tmp"
mv "$cgroup.tmp" "$cgroup"
printf '{"mainPid":%s,"cgroup":"/check/session","ppid":%s,"parentCgroup":"/check/runner"}\\n' \\
  "$session_pid" "$$" > "$facts.tmp"
mv "$facts.tmp" "$facts"
record "{\\"process\\":\\"session\\",\\"event\\":\\"started\\",\\"pid\\":$session_pid,\\"atMs\\":$session_start}"
wait "$session_pid"
status=$?
record "{\\"process\\":\\"session\\",\\"event\\":\\"exited\\",\\"pid\\":$session_pid,\\"status\\":$status,\\"atMs\\":$(now_ms)}"
kill "$daemon_pid" 2>/dev/null || true
teardown_deadline=$(( $(now_ms) + 10000 ))
while kill -0 "$daemon_pid" 2>/dev/null; do
  if [ "$(now_ms)" -ge "$teardown_deadline" ]; then
    kill -9 "$daemon_pid" 2>/dev/null || true
    record "{\\"process\\":\\"daemon\\",\\"event\\":\\"killed-after-timeout\\",\\"pid\\":$daemon_pid,\\"atMs\\":$(now_ms)}"
    break
  fi
  sleep 0.02
done
wait "$daemon_pid" 2>/dev/null
dstatus=$?
record "{\\"process\\":\\"daemon\\",\\"event\\":\\"exited\\",\\"pid\\":$daemon_pid,\\"status\\":$dstatus,\\"atMs\\":$(now_ms)}"
exit "$status"
"""
    replacements = {
        "@RUN_DIR@": repr(run_dir),
        "@SESSION_ROOT@": repr(session_root),
        "@FACTS@": repr(facts_path),
        "@CGROUP@": repr(cgroup_path),
        "@EVIDENCE@": repr(evidence_path),
        "@SUPERVISOR@": repr(supervisor),
        "@CONFIG@": repr(config_path),
    }
    for placeholder, value in replacements.items():
        script = script.replace(placeholder, value)
    with open(runner_path, "w", encoding="utf-8") as handle:
        handle.write(script)
    os.chmod(runner_path, 0o755)
    command = [runner_path]

    return {
        "profiles": profiles,
        "keys": keys,
        "default": default_key,
        "sessionRoot": session_root,
        "profilesRoot": profiles_root,
        "libraryRoot": library_root,
        "chooserHome": chooser_home,
        "runtimeDir": runtime_dir,
        "env": env,
        "command": command,
        "ledgerPath": ledger_path,
        "wrapper": wrapper,
        "runDir": run_dir,
        "touchTargets": {"chooser": sorted(watch_profiles + [chooser_settings]),
                         "profile": sorted(watch_profile_settings)},
        "chooserSettings": chooser_settings,
        "sessionBundlePath": session_bundle_path,
        "migrate": migrate,
        "corruptId": corrupt_id,
        "policyNames": [entry["name"] for entry in scenario_policy],
        "writes": supervised.get("writes", []),
        "defaultKey": supervised.get("default"),
        "onboarding": bool(supervised.get("onboarding")),
        "expectedMetadata": {entry["id"]: {"displayName": entry["displayName"],
                                           "avatar": entry["avatar"]} for entry in entries},
    }


def parse_supervisor_events(path, allow_partial_tail=False):
    """Parses the supervisor's event log from its stderr.

    The supervisor writes one JSON object per line. The children inherit the same stderr, so the
    frontend's own log lines are interleaved with the events; every line that looks like a JSON
    object must be a well-formed event, and everything else is child output.

    While the supervisor is still running, `allow_partial_tail` drops a final line that has not
    received its terminating newline yet. Once the process has exited the tail is parsed strictly,
    because the writer must have completed every line.
    """
    events = []
    if not os.path.isfile(path):
        return events
    with open(path, encoding="utf-8", errors="replace") as handle:
        lines = handle.readlines()
    for number, line in enumerate(lines, start=1):
        if allow_partial_tail and number == len(lines) and not line.endswith("\n"):
            continue
        text = line.strip()
        if not text.startswith("{"):
            continue
        try:
            event = json.loads(text)
        except json.JSONDecodeError:
            fail(f"the supervisor wrote a malformed JSON stderr line {number}: {text!r}")
        if not isinstance(event, dict):
            fail(f"the supervisor wrote a non-object JSON line {number}: {text!r}")
        if isinstance(event.get("event"), str):
            events.append(event)
            continue
        if event.get("status") == "refused":
            continue
        fail(f"the supervisor wrote a JSON line without an event name on stderr "
             f"line {number}")
    return events


def session_lock_held(lock_path):
    """True while another process holds a session lock on the file.

    The supervisor takes its lock before the first child starts and keeps it until it exits, so an
    exclusive non-blocking attempt from here fails exactly while the run is live.
    """
    fd = os.open(lock_path, os.O_RDONLY)
    try:
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            return True
        fcntl.flock(fd, fcntl.LOCK_UN)
        return False
    finally:
        os.close(fd)


def read_ledger(path):
    lines = []
    if not os.path.isfile(path):
        return lines
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, start=1):
            text = line.strip()
            if not text:
                continue
            try:
                lines.append(json.loads(text))
            except json.JSONDecodeError:
                fail(f"the supervised wrapper wrote a non-JSON ledger line {number}: {text!r}")
    return lines


def print_process_evidence(run_dir):
    """Prints the wrapper's bounded daemon/session startup and teardown evidence."""
    path = os.path.join(run_dir, "process-evidence.jsonl")
    if not os.path.isfile(path):
        return
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            text = line.strip()
            if text:
                print(f"[ui-runner] process {text}", file=sys.stderr)


def run_supervised(staging, timeout, phase_index=0):
    """Runs the check-only daemon and the real session once through the wrapper.

    Each phase writes its own wrapper stdout/stderr files, so the evidence of an earlier
    daemon/session start survives a later one. The wrapper owns the cgroup-procs file and the
    file-backed process facts; the runner only bounds the whole run.
    """
    run_dir = staging["runDir"]
    stdout_path = os.path.join(run_dir, f"supervisor-{phase_index}.out")
    stderr_path = os.path.join(run_dir, f"supervisor-{phase_index}.err")
    lock_path = os.path.join(staging["sessionRoot"], "session.lock")

    started = time.time()
    with open(stdout_path, "wb") as stdout, open(stderr_path, "wb") as stderr:
        process = subprocess.Popen(staging["command"], env=staging["env"], cwd=run_dir,
                                   stdout=stdout, stderr=stderr)

        deadline = time.time() + timeout
        lock_held = None
        while process.poll() is None:
            if time.time() > deadline:
                # SIGTERM lets the wrapper drive its own daemon/session shutdown; SIGKILL would
                # leave an orphaned daemon or frontend behind.
                process.terminate()
                try:
                    process.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                print_process_evidence(run_dir)
                fail(f"the supervised session did not finish within {timeout} seconds")
            if lock_held is None:
                if any(event["event"] == "child-started"
                       for event in parse_supervisor_events(stderr_path, allow_partial_tail=True)):
                    lock_held = session_lock_held(lock_path)
            time.sleep(0.05)
        status = process.wait()
    print_process_evidence(run_dir)

    with open(stdout_path, encoding="utf-8", errors="replace") as handle:
        stdout_text = handle.read()
    print(stdout_text, end="")
    events = parse_supervisor_events(stderr_path)
    with open(stderr_path, encoding="utf-8", errors="replace") as handle:
        stderr_text = handle.read()
    if stderr_text:
        print(stderr_text, end="", file=sys.stderr)
    for name in sorted(os.listdir(run_dir)):
        if not (name.startswith("child-") and name.endswith(".err")):
            continue
        with open(os.path.join(run_dir, name), encoding="utf-8", errors="replace") as handle:
            child_text = handle.read()
        if child_text:
            print(child_text, end="", file=sys.stderr)

    captures = {}
    completed = 0
    for line in stdout_text.splitlines():
        match = CAPTURE_RE.match(line)
        if match:
            name = match.group(1)
            if name in captures:
                fail(f"two supervised children captured the scene {name!r}; capture names must "
                     "be unique across the whole journey")
            captures[name] = {"hashes": list(match.groups()[1:]), "text": []}
            continue
        match = TEXT_RE.match(line)
        if match:
            name = match.group(1)
            if name not in captures:
                fail(f"the scene {name!r} was captured without a frame line")
            captures[name]["text"].append(match.group(2))
            continue
        if line.startswith("[ui-test] FAIL"):
            print(f"[ui-runner] scenario {line}", file=sys.stderr)
            fail("a supervised child reported a failure")
        # A driver that leaves through the switch outcome cannot report a pass: it announces
        # expect-exit and the process ends inside the action. Both endings count as one completed
        # child, and the scenario still requires the pass of the ordinary quit at the end.
        if line.startswith("[ui-test] PASS") or line.startswith("[ui-test] expect-exit"):
            completed += 1
    if not captures:
        fail("the supervised run captured no scene")

    return {
        "exit": status,
        "seconds": time.time() - started,
        "events": events,
        "captures": captures,
        "completed": completed,
        "ledger": read_ledger(staging["ledgerPath"]),
        "lockHeld": lock_held,
    }


def manifest_changes(before, after):
    """The sorted paths whose type, mode, size or content differ between two manifests."""
    previous = {entry[0]: entry for entry in before}
    current = {entry[0]: entry for entry in after}
    return sorted(path for path in set(previous) | set(current)
                  if previous.get(path) != current.get(path))


def read_json_file(path, what):
    if not os.path.isfile(path):
        fail(f"{what} was not written: {path}")
    with open(path, encoding="utf-8") as handle:
        try:
            return json.load(handle)
        except json.JSONDecodeError as error:
            fail(f"{what} is not valid JSON: {error}")


def check_profile_state(staging, expected):
    """Checks the favourite flag of the named games in one profile's play_status table.

    The personal store only records games it has seen state for, so an expectation of `true`
    requires a favourite row and an expectation of `false` requires the flag not to be set,
    whether the row is absent or present. Only the profile database is read; an untouched
    profile's file is left byte-identical.
    """
    observed = {}
    for key, games in expected.items():
        profile_id = staging["keys"].get(key)
        if profile_id is None:
            fail(f"supervised.profileState names an undeclared profile {key!r}")
        path = os.path.join(staging["profilesRoot"], profile_id, "profile.db")
        connection = open_database_snapshot(path)
        try:
            rows = connection.execute(
                "SELECT record_path, favorite FROM play_status "
                "WHERE system = 'snes' AND record_type = 'game'").fetchall()
        finally:
            connection.close()
        fields = {row["record_path"]: bool(row["favorite"]) for row in rows}
        for game, favourite in games.items():
            if favourite is True:
                if game not in fields:
                    fail(f"{key}'s profile state has no entry for {game}")
                if not fields[game]:
                    fail(f"{key}'s profile state does not mark {game} as favourite")
            elif favourite is False:
                if fields.get(game) is True:
                    fail(f"{key}'s profile state marks {game} as favourite, which the scenario "
                         "does not expect")
            else:
                fail(f"supervised.profileState {key}/{game} must be true or false")
        observed[key] = {"favourite": sorted(game for game, value in games.items() if value),
                         "notFavourite": sorted(game for game, value in games.items()
                                                if value is False)}
    return observed


def supervised_phases(supervised):
    """The ordered supervisor invocations of a scenario; one run is the common case."""
    phases = supervised.get("phases")
    if phases is None:
        phases = [supervised.get("expect")]
    if not isinstance(phases, list) or not phases:
        fail("supervised needs an expect block or a non-empty phases list")
    for index, phase in enumerate(phases, start=1):
        if not isinstance(phase, dict):
            fail(f"supervised phase {index} must be an object")
        if not isinstance(phase.get("events"), list):
            fail(f"supervised phase {index} needs an events list")
        if not isinstance(phase.get("starts"), list):
            fail(f"supervised phase {index} needs a starts list")
    return phases


def monitor_finished(log_path):
    try:
        with open(log_path, encoding="utf-8", errors="replace") as handle:
            return any(line.startswith("done ") for line in handle)
    except FileNotFoundError:
        return False


def wait_for_monitor(log_path, mode, pid):
    """Waits until the detached touch monitor has written its final marker.

    The wrapper that arms the monitor dies by SIGKILL in a crash phase, so the monitor is
    reparented and the runner never reaps it. Reading the log as soon as the supervisor returns is
    the post-exit race that made supervised-crash-resume flap under parallel load: the file was
    read after `armed` but before `exit`/`post-exit`.
    """
    deadline = time.time() + MONITOR_COMPLETION_TIMEOUT
    while time.time() < deadline:
        if monitor_finished(log_path):
            return
        time.sleep(0.02)
    fail(f"the {mode} child {pid} monitor did not write its done marker; "
         f"kept {log_path}")


def check_touch_proof(staging, starts, deleted_profiles=()):
    """Asserts the per-child read/write proof of one phase and returns a summary.

    A live non-self deletion removes another profile's tree while the actor child runs; the
    monitor sees the daemon's removal, so the named deleted profiles are outside the proof.

    A monitor that never fired would pass vacuously, so the armed line, the watch list, the exit
    marker and the post-exit snapshot are all required. An event on a watched path means ES-DE
    opened, read, modified or replaced a file the session prepared; the bytes, inode and mtime
    snapshots must also be identical between the child's start and exit.
    """
    touch = os.path.join(staging["runDir"], "touch")
    deleted_prefixes = [os.path.join(staging["profilesRoot"], staging["keys"][name])
                        for name in deleted_profiles if name in staging["keys"]]

    def is_deleted(path):
        return any(path == prefix or path.startswith(prefix + os.sep)
                   for prefix in deleted_prefixes)

    summary = []
    for start in starts:
        if start.get("fault") == "start-failure":
            continue
        expected = staging["touchTargets"][start.get("mode")]
        pid = start.get("pid")
        log_path = os.path.join(touch, f"read-events-{pid}.log")
        pre_path = os.path.join(touch, f"pre-spawn-{pid}.json")
        if not os.path.isfile(log_path):
            fail(f"the {start.get('mode')} child {pid} has no touch monitor log")
        if not os.path.isfile(pre_path):
            fail(f"the {start.get('mode')} child {pid} has no pre-spawn snapshot")
        wait_for_monitor(log_path, start.get("mode"), pid)
        with open(pre_path, encoding="utf-8") as handle:
            pre = json.load(handle)
        if sorted(pre) != expected:
            fail(f"the {start.get('mode')} child {pid} watched {sorted(pre)}, expected "
                 f"{expected}")
        with open(log_path, encoding="utf-8") as handle:
            lines = handle.read().splitlines()
        armed = [line for line in lines if line.startswith("armed ")]
        exited = [line for line in lines if line.startswith("exit ")]
        post = [line for line in lines if line.startswith("post-exit ")]
        if not armed or not exited or not post:
            fail(f"the {start.get('mode')} child {pid} monitor is incomplete: armed={len(armed)} "
                 f"exit={len(exited)} post={len(post)}")
        overflow = [line for line in lines if line.startswith("overflow ")]
        if overflow:
            fail(f"the {start.get('mode')} child {pid} overflowed the inotify queue")
        observed = {}
        for line in lines:
            if not line.startswith("event "):
                continue
            _tag, _stamp, event_path, mask, _name = line.split(" ", 4)
            observed.setdefault(event_path, []).append(int(mask, 16))

        # profile.json is never created or touched, and a profile-mode child no longer
        # reads es_settings.xml at startup (Settings::skipInitialLoad), so the monitor must see
        # ZERO events on either file. The chooser owns its own settings file; its events are
        # recorded, not asserted.
        mode = start.get("mode")
        own_settings = os.path.join(start.get("home", ""), "ES-DE", "settings",
                                    "es_settings.xml")
        for event_path in sorted(observed):
            if is_deleted(event_path):
                continue
            masks = observed[event_path]
            if os.path.basename(event_path) == "profile.json":
                fail(f"the {mode} child {pid} touched {event_path}: "
                     f"{[hex(mask) for mask in masks]}")
            if mode == "chooser" and event_path == staging["chooserSettings"]:
                continue
            if event_path == own_settings:
                fail(f"the profile child {pid} read its es_settings.xml at startup: "
                     f"{[hex(mask) for mask in masks]}")
            fail(f"the {mode} child {pid} touched another profile's settings: "
                 f"{event_path} {[hex(mask) for mask in masks]}")

        state = json.loads(post[-1][len("post-exit "):])
        for event_path in pre:
            if is_deleted(event_path):
                continue
            if mode == "chooser" and event_path == staging["chooserSettings"]:
                continue  # the chooser writes its own settings on exit
            if pre[event_path] != state.get(event_path):
                fail(f"the {mode} child {pid} left {event_path} changed between start and "
                     f"exit: {pre[event_path]} -> {state.get(event_path)}")
        recorded = {}
        if mode != "chooser":
            recorded = {os.path.relpath(path, staging["runDir"]):
                        [hex(mask) for mask in masks]
                        for path, masks in sorted(observed.items())
                        if not is_deleted(path)}
        summary.append({"mode": mode, "watched": len(pre), "events": recorded})
    return summary


def check_guest_tree(staging, expected):
    """Checks the ephemeral Guest tree after one supervisor phase."""
    if expected is None:
        return None
    if not isinstance(expected, dict) or set(expected) - {"present", "profileDb"}:
        fail("supervised.expect.guest may only carry present and profileDb")
    root = os.path.join(staging["sessionRoot"], "guest", GUEST_PROFILE_ID)
    present = os.path.isdir(root)
    if "present" in expected and present != expected["present"]:
        fail(f"the Guest tree presence is {present}, expected {expected['present']}")
    database = os.path.isfile(os.path.join(root, "profile.db"))
    if "profileDb" in expected and database != expected["profileDb"]:
        fail(f"the Guest profile database presence is {database}, "
             f"expected {expected['profileDb']}")
    return {"present": present, "profileDb": database}


def check_phase(staging, expect, result, ledger, seen_nonces):
    """Checks one supervisor invocation against its phase expectation.

    A scenario can start the supervisor more than once over the same session root, so the
    ledger is the slice of starts belonging to this phase and every nonce has to be unique
    across the whole scenario.
    """
    keys = staging["keys"]

    if result["exit"] != expect.get("exit"):
        fail(f"the supervisor exited with {result['exit']}, expected {expect.get('exit')}")
    if expect.get("maxSeconds") is not None and result["seconds"] > expect["maxSeconds"]:
        fail(f"the phase took {result['seconds']:.1f}s, more than the declared "
             f"{expect['maxSeconds']}s; the supervisor retried instead of routing on")

    lifecycle = []
    for event in result["events"]:
        if event["event"] not in SUPERVISED_LIFECYCLE:
            continue
        entry = {}
        for key in SUPERVISED_EVENT_KEYS:
            if event.get(key) is not None:
                entry[key] = event[key]
        lifecycle.append(entry)
    expected_events = expect.get("events")
    if not isinstance(expected_events, list):
        fail("supervised.expect.events must be a list")
    resolved = []
    for entry in expected_events:
        if not isinstance(entry, dict) or "event" not in entry:
            fail("every supervised.expect.events entry needs an event name")
        item = {"event": entry["event"]}
        for field in ("mode", "profileId", "source", "target", "kind", "action"):
            if field in entry:
                value = entry[field]
                if field == "profileId":
                    value = (value if value in ("$admin", "$signup") else
                         resolve_profile_value(value, keys, "expect.events profileId",
                                               staging))
                elif field in ("source", "target") and value != "chooser":
                    value = (value if value in ("$admin", "$signup") else
                             resolve_profile_value(value, keys, f"expect.events {field}",
                                                   staging))
                item[field] = value
        resolved.append(item)
    # A profile the wizard created has a random id: normalise it so the
    # expectation and the run-to-run comparison use the stable token.
    for token, resolver in (("$admin", created_admin_id), ("$signup", created_signup_id)):
        if not expects_token(expect, token):
            continue
        runtime_id = resolver(staging)
        if runtime_id is None:
            continue
        for item in lifecycle:
            for field in ("profileId", "source", "target"):
                if item.get(field) == runtime_id:
                    item[field] = token
    if lifecycle != resolved:
        print(json.dumps(lifecycle, indent=2, sort_keys=True), file=sys.stderr)
        fail("the supervisor event order does not match the expectation")

    expected_names = {item["event"] for item in resolved}
    for event in result["events"]:
        if event["event"] in SUPERVISED_FORBIDDEN and event["event"] not in expected_names:
            fail(f"the supervisor logged a forbidden event: {event}")

    starts = expect["starts"]
    if len(ledger) != len(starts):
        fail(f"the wrapper recorded {len(ledger)} starts, expected {len(starts)}")
    # An injected fault ends the child before the driver can report a pass (the crash fault
    # runs the driver but kills it), so only the fault-free starts are expected to complete.
    expected_completed = sum(1 for start in ledger if start.get("fault") is None)
    if result["completed"] != expected_completed:
        fail(f"the driver completed {result['completed']} children, expected "
             f"{expected_completed}")
    for start, wanted in zip(ledger, starts):
        wanted_id = resolve_profile_value(wanted.get("profileId"), keys, "expect.starts",
                                          staging)
        if start.get("mode") != wanted.get("mode") or start.get("profileId") != wanted_id or \
                start.get("script") != wanted.get("script"):
            fail(f"the wrapper start {start} does not match {wanted}")
        if wanted.get("fault") is not None and start.get("fault") != wanted.get("fault"):
            fail(f"the wrapper start {start} did not carry the injected "
                 f"{wanted.get('fault')!r} fault")
        if wanted.get("mode") == "chooser":
            expected_home = staging["chooserHome"]
        elif wanted_id == GUEST_PROFILE_ID:
            expected_home = os.path.join(staging["sessionRoot"], "guest", GUEST_PROFILE_ID,
                                         "home")
        else:
            expected_home = os.path.join(staging["profilesRoot"], wanted_id, "home")
        if start.get("home") != expected_home:
            fail(f"the {wanted.get('mode')} start got HOME {start.get('home')!r}")
        if start.get("xdgRuntimeDir") != staging["runtimeDir"]:
            fail(f"the {wanted.get('mode')} start got XDG_RUNTIME_DIR "
                 f"{start.get('xdgRuntimeDir')!r}, expected the supervisor's own")

    nonces = [start.get("nonce") for start in ledger]
    if any(not isinstance(nonce, str) or not re.fullmatch(r"[0-9a-f]{32}", nonce)
           for nonce in nonces):
        fail(f"the wrapper got a nonce that is not 128-bit lowercase hex: {nonces}")
    if len(set(nonces)) != len(nonces):
        fail(f"two children shared a nonce: {nonces}")
    if any(nonce in seen_nonces for nonce in nonces):
        fail(f"a later supervisor invocation reused a nonce: {nonces}")
    started = {event.get("pid"): event for event in result["events"]
               if event["event"] == "child-started"}
    for start in ledger:
        event = started.get(start.get("pid"))
        if event is None:
            fail(f"the wrapper start pid {start.get('pid')} has no child-started event")
        if event.get("nonce") != start.get("nonce"):
            fail(f"the wrapper nonce does not match the supervisor event for pid "
                 f"{start.get('pid')}")

    if result["lockHeld"] is not True:
        fail("the session lock was not held while the session was running")

    # The session produces R/profile-settings.json in its exclusive transaction and exports that
    # path to every profile child; the chooser must not see it at all.
    # A factory-reset phase removes the bundle and starts onboarding, so it declares the
    # absence explicitly; every ordinary phase must have written the bundle.
    if expect.get("sessionBundle", True) and not os.path.isfile(staging["sessionBundlePath"]):
        fail("the session did not write R/profile-settings.json")
    for start in ledger:
        if start.get("mode") == "chooser":
            if start.get("profileSettings") is not None:
                fail(f"the chooser child got NITROPIE_PROFILE_SETTINGS "
                     f"{start.get('profileSettings')!r}")
            continue
        if start.get("profileSettings") != staging["sessionBundlePath"]:
            fail(f"the {start.get('mode')} child got NITROPIE_PROFILE_SETTINGS "
                 f"{start.get('profileSettings')!r}, expected the session bundle "
                 f"{staging['sessionBundlePath']!r}")
    touch = check_touch_proof(staging, ledger, expect.get("deletedProfiles", []))
    guest = check_guest_tree(staging, expect.get("guest"))

    seen_nonces.extend(nonces)
    return {
        "events": lifecycle,
        "touch": touch,
        # A profile the wizard created has a random id. The run-to-run comparison
        # must not see it as a difference, so the $admin token is kept.
        "starts": [{"mode": start["mode"],
                    "profileId": (wanted.get("profileId")
                                  if wanted.get("profileId") in ("$admin", "$signup", "$guest")
                                  else start["profileId"]),
                    "script": start["script"], "fault": start.get("fault")}
                   for start, wanted in zip(ledger, starts)],
        "lockHeld": result["lockHeld"],
        "guest": guest,
    }


def profile_residue(base, appdata):
    """The .tmp/.bak.tmp leftovers the supervisor treats as switch-blocking residue."""
    directories = (
        (base, False),
        (os.path.join(appdata, "profile-state"), True),
        (os.path.join(appdata, "collections"), True),
        (os.path.join(appdata, "settings"), True),
    )
    found = []
    for directory, recursive in directories:
        if not os.path.isdir(directory):
            continue
        if recursive:
            for dirpath, _, names in os.walk(directory):
                for name in names:
                    if name.endswith(".tmp") or name.endswith(".bak.tmp"):
                        found.append(os.path.join(dirpath, name))
        else:
            for name in os.listdir(directory):
                if name.endswith(".tmp") or name.endswith(".bak.tmp"):
                    found.append(os.path.join(directory, name))
    return sorted(found)


DEVICE_USER_FIELDS = ("role", "requireForLogin", "requireForKiosk", "mustSetPassword",
                      "passcodeHash")


def check_device_users(staging, expected):
    """Asserts the authoritative user rows after a journey, read from R/device.db.

    This is the evidence a request golden cannot give: the committed flags, the stored hash
    (never its value) and the role of the users the journey created or changed.
    """
    if not expected:
        return {}
    if not isinstance(expected, dict):
        fail("supervised.expect.users must be an object")
    keys = staging["keys"]
    database = os.path.join(staging["sessionRoot"], "device.db")
    connection = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
    try:
        result = {}
        for name, want in sorted(expected.items()):
            if not isinstance(want, dict) or set(want) != set(DEVICE_USER_FIELDS):
                fail(f"expect.users[{name!r}] needs exactly {sorted(DEVICE_USER_FIELDS)}")
            if want["role"] not in ("admin", "user"):
                fail(f"expect.users[{name!r}].role must be admin or user")
            for flag in ("requireForLogin", "requireForKiosk", "mustSetPassword"):
                if not isinstance(want[flag], bool):
                    fail(f"expect.users[{name!r}].{flag} must be a boolean")
            if want["passcodeHash"] not in ("stored", "absent"):
                fail(f"expect.users[{name!r}].passcodeHash must be stored or absent")
            user_id = resolve_profile_value(name, keys, "expect.users", staging)
            row = connection.execute(
                "SELECT role, require_for_login, require_for_kiosk, must_set_password, "
                "passcode_hash FROM users WHERE id = ?", (user_id,)).fetchone()
            if row is None:
                fail(f"expect.users[{name!r}]: the database has no user {user_id}")
            actual = {
                "role": row[0],
                "requireForLogin": bool(row[1]),
                "requireForKiosk": bool(row[2]),
                "mustSetPassword": bool(row[3]),
                "passcodeHash": "absent" if row[4] is None else "stored",
            }
            if actual != want:
                fail(f"expect.users[{name!r}] is {actual}, expected {want}")
            result[name] = actual
    finally:
        connection.close()
    return result


def check_device_users_absent(staging, expected):
    """Asserts the named profile keys have no users row after a journey."""
    if not expected:
        return []
    if not isinstance(expected, list) or not all(isinstance(name, str) and name
                                                 for name in expected):
        fail("supervised.expect.usersAbsent must be a list of profile keys")
    keys = staging["keys"]
    database = os.path.join(staging["sessionRoot"], "device.db")
    connection = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
    try:
        for name in expected:
            user_id = resolve_profile_value(name, keys, "expect.usersAbsent", staging)
            row = connection.execute("SELECT 1 FROM users WHERE id = ?", (user_id,)).fetchone()
            if row is not None:
                fail(f"expect.usersAbsent: {name} still has a users row")
    finally:
        connection.close()
    return list(expected)


def check_profile_meta(staging, expected):
    """Asserts the committed profile_meta projection of the named profiles."""
    if not expected:
        return {}
    if not isinstance(expected, dict):
        fail("supervised.expect.profileMeta must be an object of profile key -> metadata")
    keys = staging["keys"]
    result = {}
    for name, want in sorted(expected.items()):
        if not isinstance(want, dict) or set(want) != {"displayName", "avatar"}:
            fail(f"expect.profileMeta[{name!r}] needs exactly displayName and avatar")
        if not all(isinstance(want[field], str) and want[field]
                   for field in ("displayName", "avatar")):
            fail(f"expect.profileMeta[{name!r}] values must be non-empty strings")
        profile_id = keys.get(name)
        if profile_id is None:
            fail(f"expect.profileMeta names an undeclared profile {name!r}")
        path = os.path.join(staging["profilesRoot"], profile_id, "profile.db")
        connection = open_database_snapshot(path)
        try:
            row = connection.execute(
                "SELECT display_name, avatar_id FROM profile_meta WHERE profile_id = ?",
                (profile_id,)).fetchone()
        finally:
            connection.close()
        if row is None or row[0] != want["displayName"] or row[1] != want["avatar"]:
            fail(f"expect.profileMeta[{name!r}] is {row}, expected "
                 f"{(want['displayName'], want['avatar'])}")
        result[name] = {"displayName": row[0], "avatar": row[1]}
    return result


def check_device_settings(staging, expect):
    """Checks the supervisor-written device scopes, revisions and Guest hash."""
    database = os.path.join(staging["sessionRoot"], "device.db")
    result = {}
    wanted = expect.get("deviceSettings", {})
    if not isinstance(wanted, dict):
        fail("supervised.expect.deviceSettings must be an object")
    revisions = expect.get("deviceRevisions", {})
    if not isinstance(revisions, dict):
        fail("supervised.expect.deviceRevisions must be an object")
    guest_digits = expect.get("guestPasscode")
    if guest_digits is not None and not isinstance(guest_digits, str):
        fail("supervised.expect.guestPasscode must be a digits string")
    if wanted or revisions or guest_digits is not None:
        connection = sqlite3.connect(f"file:{database}?mode=ro", uri=True)
        try:
            for scope, entries in wanted.items():
                if not isinstance(entries, dict):
                    fail(f"deviceSettings[{scope!r}] must be an object")
                for key, value in entries.items():
                    row = connection.execute(
                        "SELECT value_type, value_text, enforced FROM global_settings "
                        "WHERE scope = ? AND key = ?", (scope, key)).fetchone()
                    if value is None:
                        if row is not None:
                            fail(f"deviceSettings[{scope!r}][{key!r}] should be absent, got {row}")
                        continue
                    if row is None:
                        fail(f"deviceSettings[{scope!r}][{key!r}] is missing")
                    if isinstance(value, dict):
                        if set(value) not in ({"type", "value"}, {"type", "value", "enforced"}):
                            fail(f"deviceSettings[{scope!r}][{key!r}] needs type and value "
                                 "and may specify enforced")
                        actual = {"type": row[0], "value": row[1]}
                        if "enforced" in value:
                            if not isinstance(value["enforced"], bool):
                                fail(f"deviceSettings[{scope!r}][{key!r}].enforced must be boolean")
                            actual["enforced"] = bool(row[2])
                        if actual != value:
                            fail(f"deviceSettings[{scope!r}][{key!r}] is {actual}, "
                                 f"expected {value}")
                    elif value == "stored":
                        if not row[1]:
                            fail(f"deviceSettings[{scope!r}][{key!r}] is empty")
                    elif row[1] != value:
                        fail(f"deviceSettings[{scope!r}][{key!r}] is {row[1]!r}, "
                             f"expected {value!r}")
                result[scope] = entries
            for scope, want in revisions.items():
                if not isinstance(want, dict) or set(want) - {"count", "headSummary"}:
                    fail(f"deviceRevisions[{scope!r}] needs count/headSummary")
                count = connection.execute(
                    "SELECT COUNT(*) FROM revisions WHERE scope = ?", (scope,)).fetchone()[0]
                if "count" in want and count != want["count"]:
                    fail(f"deviceRevisions[{scope!r}] count is {count}, expected {want['count']}")
                if "headSummary" in want:
                    row = connection.execute(
                        "SELECT r.summary FROM scope_heads h JOIN revisions r "
                        "ON r.id = h.revision_id WHERE h.scope = ?", (scope,)).fetchone()
                    if row is None or row[0] != want["headSummary"]:
                        fail(f"deviceRevisions[{scope!r}] head is {row}, expected "
                             f"{want['headSummary']!r}")
                result.setdefault("revisions", {})[scope] = count
            if guest_digits is not None:
                row = connection.execute(
                    "SELECT value_text FROM global_settings "
                    "WHERE scope = 'global_privileged' AND key = 'GuestPasscodeHash'").fetchone()
                if row is None:
                    fail("the Guest passcode hash is missing")
                parts = row[0].split("$")
                if len(parts) != 4:
                    fail("the Guest passcode hash is malformed")
                salt = base64.b64decode(parts[2], validate=True)
                expected = base64.b64encode(
                    hashlib.pbkdf2_hmac("sha256", guest_digits.encode("utf-8"), salt, 100000)).decode()
                if parts[3] != expected:
                    fail("the Guest passcode hash does not match the configured digits")
                result["guestPasscode"] = "verified"
        finally:
            connection.close()
    return result


def check_profile_settings(staging, expected, absent=None):
    """Checks ui_settings rows in a permanent profile or the active Guest tree."""
    absent = absent or {}
    if not expected and not absent:
        return {}
    if not isinstance(expected, dict):
        fail("supervised.expect.profileSettings must be an object")
    if not isinstance(absent, dict):
        fail("supervised.expect.profileSettingsAbsent must be an object")
    result = {}
    for key, values in expected.items():
        if not isinstance(values, dict):
            fail(f"profileSettings[{key!r}] must be an object")
        if key == "$guest":
            path = os.path.join(staging["sessionRoot"], "guest", GUEST_PROFILE_ID,
                               "profile.db")
        else:
            if key == "$signup":
                profile_id = created_signup_id(staging)
                if profile_id is None:
                    fail("profileSettings names $signup but no signup profile exists")
            else:
                profile_id = staging["keys"].get(key)
                if profile_id is None:
                    fail(f"profileSettings names an undeclared profile {key!r}")
            path = os.path.join(staging["profilesRoot"], profile_id, "profile.db")
        if not os.path.isfile(path):
            fail(f"profileSettings[{key!r}] has no profile.db at {path}")
        connection = sqlite3.connect(f"file:{path}?mode=ro", uri=True)
        try:
            for name, want in values.items():
                row = connection.execute(
                    "SELECT value_type, value_text FROM ui_settings WHERE key = ?",
                    (name,)).fetchone()
                if isinstance(want, dict):
                    if set(want) != {"type", "value"}:
                        fail(f"profileSettings[{key!r}][{name!r}] needs type and value")
                    if row is None or {"type": row[0], "value": row[1]} != want:
                        fail(f"profileSettings[{key!r}][{name!r}] is {row}, expected {want}")
                elif row is None or row[1] != want:
                    fail(f"profileSettings[{key!r}][{name!r}] is {row}, expected {want!r}")
        finally:
            connection.close()
        result[key] = values
    return result


def check_profile_settings_absent(staging, expected):
    """Checks that the named profile has no explicit ui_settings row for a key."""
    if not expected:
        return {}
    if not isinstance(expected, dict):
        fail("supervised.expect.profileSettingsAbsent must be an object")
    result = {}
    for key, names in expected.items():
        if not isinstance(names, list) or not all(isinstance(name, str) for name in names):
            fail(f"profileSettingsAbsent[{key!r}] must be a list of setting names")
        if key == "$guest":
            path = os.path.join(staging["sessionRoot"], "guest", GUEST_PROFILE_ID,
                               "profile.db")
        else:
            if key == "$signup":
                profile_id = created_signup_id(staging)
                if profile_id is None:
                    fail("profileSettingsAbsent names $signup but no signup profile exists")
            else:
                profile_id = staging["keys"].get(key)
                if profile_id is None:
                    fail(f"profileSettingsAbsent names an undeclared profile {key!r}")
            path = os.path.join(staging["profilesRoot"], profile_id, "profile.db")
        if not os.path.isfile(path):
            fail(f"profileSettingsAbsent[{key!r}] has no profile.db at {path}")
        connection = sqlite3.connect(f"file:{path}?mode=ro", uri=True)
        try:
            for name in names:
                row = connection.execute(
                    "SELECT value_type, value_text FROM ui_settings WHERE key = ?",
                    (name,)).fetchone()
                if row is not None:
                    fail(f"profileSettingsAbsent[{key!r}][{name!r}] is present as {row}")
        finally:
            connection.close()
        result[key] = names
    return result


def check_bundle_seed(staging, expected):
    """Checks that every bundle profile carries the live seed default."""
    if not expected:
        return {}
    if not isinstance(expected, dict):
        fail("supervised.expect.bundleSeed must be an object")
    path = staging.get("sessionBundlePath")
    document = read_json_file(path, "profile-settings.json")
    for entry in document.get("profiles", []):
        seed = {row.get("name"): row.get("value") for row in entry.get("settingsSeed", [])}
        for name, value in expected.items():
            if seed.get(name) != value:
                fail(f"bundle profile {entry.get('id')} seed {name!r} is "
                     f"{seed.get(name)!r}, expected {value!r}")
    return dict(expected)


def check_profile_meta_revisions(staging, expected):
    """Asserts the committed profile_meta revision count per profile key."""
    if not expected:
        return {}
    if not isinstance(expected, dict):
        fail("supervised.expect.profileMetaRevisions must be an object")
    keys = staging["keys"]
    result = {}
    for name, want in sorted(expected.items()):
        if not isinstance(want, int) or want < 0:
            fail(f"expect.profileMetaRevisions[{name!r}] must be a non-negative integer")
        profile_id = keys.get(name)
        if profile_id is None:
            fail(f"expect.profileMetaRevisions names an undeclared profile {name!r}")
        path = os.path.join(staging["profilesRoot"], profile_id, "profile.db")
        connection = open_database_snapshot(path)
        try:
            count = connection.execute(
                "SELECT COUNT(*) FROM revisions WHERE scope_type = 'profile_meta'").fetchone()[0]
        finally:
            connection.close()
        if count != want:
            fail(f"expect.profileMetaRevisions[{name!r}] is {count}, expected {want}")
        result[name] = count
    return result


def check_final(staging, expect, before_manifest, after_manifest, started_ids):
    """Checks the committed session state and the staged trees after the last phase.

    The session migrates a profile on its first launch, not eagerly for the whole catalog, so a
    migrated profile that the journey never selected must still have no database.
    """
    keys = staging["keys"]

    state = read_json_file(os.path.join(staging["sessionRoot"], "session-state.json"),
                           "session-state.json")
    if state.get("schema") != SUPERVISED_STATE_SCHEMA or state.get("version") != 1:
        fail("session-state.json has the wrong schema or version")
    if state.get("phase") != expect.get("phase"):
        fail(f"session-state.json ended in phase {state.get('phase')!r}, expected "
             f"{expect.get('phase')!r}")
    last_path = os.path.join(staging["sessionRoot"], "last-profile.json")
    if expect.get("lastProfile") is None and not os.path.exists(last_path):
        last_profile_id = None
    else:
        last = read_json_file(last_path, "last-profile.json")
        if last.get("schema") != SUPERVISED_LAST_SCHEMA or last.get("version") != 1:
            fail("last-profile.json has the wrong schema or version")
        last_id = resolve_profile_value(expect.get("lastProfile"), keys, "expect.lastProfile",
                                        staging)
        if last.get("profileId") != last_id:
            fail(f"last-profile.json committed {last.get('profileId')!r}, expected {last_id!r}")
        last_profile_id = last.get("profileId")

    profile_state = check_profile_state(staging, expect.get("profileState", {}))
    device_users = check_device_users(staging, expect.get("users", {}))
    users_absent = check_device_users_absent(staging, expect.get("usersAbsent", []))
    profile_meta = check_profile_meta(staging, expect.get("profileMeta", {}))
    profile_meta_revisions = check_profile_meta_revisions(
        staging, expect.get("profileMetaRevisions", {}))
    device_settings = check_device_settings(staging, expect)
    profile_settings = check_profile_settings(staging, expect.get("profileSettings", {}))
    profile_settings_absent = check_profile_settings_absent(
        staging, expect.get("profileSettingsAbsent", {}))
    bundle_seed = check_bundle_seed(staging, expect.get("bundleSeed", {}))

    changes = manifest_changes(before_manifest, after_manifest)
    before_paths = {entry[0] for entry in before_manifest}
    library_changes = [path for path in changes if path == "L" or path.startswith("L/")]
    if library_changes:
        fail(f"the shared library changed: {library_changes}")
    library_entries = [entry for entry in after_manifest if entry[0].startswith("L/")]
    digest = hashlib.sha256(repr(library_entries).encode("utf-8")).hexdigest()
    print(f"[ui-runner] shared library unchanged ({len(library_entries)} entries, "
          f"sha256 {digest})")

    deleted_profiles = expect.get("deletedProfiles", [])
    if not isinstance(deleted_profiles, list):
        fail("supervised.expect.deletedProfiles must be a list of profile keys")
    for name in deleted_profiles:
        if name not in staging["keys"]:
            fail(f"expect.deletedProfiles names an undeclared profile {name!r}")

    changed_by_profile = {}
    for profile in staging["profiles"]:
        if profile["key"] in deleted_profiles:
            # A self-delete removes the whole P/<id> tree; that is the expected
            # change, not an out-of-home write.
            if os.path.exists(os.path.join(staging["runDir"], "P", profile["id"])):
                fail(f"{profile['key']}'s tree still exists after the delete")
            continue
        prefix = os.path.join("P", profile["id"])
        own = sorted(os.path.relpath(path, prefix) for path in changes
                     if path == prefix or path.startswith(prefix + os.sep))
        # The session keeps its own migration evidence beside the database; it is staged state,
        # not a frontend change.
        own = [path for path in own if not path.split(os.sep, 1)[0].startswith(".profile-db-")]
        if staging.get("policyNames") and profile["key"] == staging.get("defaultKey"):
            database_path = os.path.join(staging["runDir"], prefix, "profile.db")
            connection = sqlite3.connect(f"file:{database_path}?mode=ro", uri=True)
            try:
                rows = dict(connection.execute("SELECT key, value_text FROM ui_settings"))
            finally:
                connection.close()
            for name in staging["policyNames"]:
                if name in rows:
                    fail(f"{profile['key']}'s policy key {name} was written to ui_settings: "
                         f"{rows[name]!r}")
            for name in staging.get("writes", []):
                if name not in rows:
                    fail(f"{profile['key']}'s expected write {name} is missing from "
                         f"ui_settings; rows={sorted(rows)}")
        if staging.get("migrate") and profile["id"] != staging.get("corruptId"):
            # The migrated database carries the Phase 1 metadata from the CLI's seed-only mode.
            # Compare it with the harness-declared expectation, never with the session's bundle.
            # A profile the scenario declares corrupt is refused by the CLI and has no database.
            database_path = os.path.join(staging["runDir"], prefix, "profile.db")
            database_relative = os.path.join(prefix, "profile.db")
            if profile["id"] not in started_ids:
                if database_relative in before_paths or os.path.isfile(database_path):
                    fail(f"{profile['key']} has a profile.db before it was first selected")
            else:
                if database_relative in before_paths:
                    fail(f"{profile['key']} already had a profile.db in the staged tree")
                if not os.path.isfile(database_path):
                    fail(f"{profile['key']} has no profile.db after its first launch")
                connection = sqlite3.connect(f"file:{database_path}?mode=ro", uri=True)
                try:
                    row = connection.execute(
                        "SELECT display_name, avatar_id FROM profile_meta WHERE profile_id = ?",
                        (profile["id"],)).fetchone()
                finally:
                    connection.close()
                expected = staging["expectedMetadata"][profile["id"]]
                if (row is None or row[0] != expected["displayName"]
                        or row[1] != expected["avatar"]):
                    fail(f"{profile['key']}'s migrated profile_meta is {row}, expected "
                         f"{(expected['displayName'], expected['avatar'])}")
        if "profile.json" in own:
            # The session's prepare::run_derived creates profile.json before the first spawn;
            # ES-DE must never touch it (the per-child monitor proves that separately). What is
            # written must be exactly the bundle's metadata seed for this profile.
            metadata_path = os.path.join(staging["runDir"], prefix, "profile.json")
            with open(metadata_path, encoding="utf-8") as handle:
                metadata = json.load(handle)
            seed = None
            with open(staging["sessionBundlePath"], encoding="utf-8") as handle:
                bundle = json.load(handle)
            for entry in bundle.get("profiles", []):
                if entry.get("id") == profile["id"]:
                    seed = entry.get("metadataSeed") or {}
            if seed is None:
                fail(f"{profile['key']} is missing from the session settings bundle")
            if (metadata.get("schema") != "nitropie.profile" or metadata.get("version") != 1 or
                    metadata.get("id") != profile["id"] or
                    metadata.get("displayName") != seed.get("displayName") or
                    metadata.get("avatar") != seed.get("avatar")):
                fail(f"{profile['key']}'s profile.json is not the bundle's metadata seed: "
                     f"{metadata}")
            own = [path for path in own if path != "profile.json"]
        # The SQLite database lives beside the catalog's profile.json path, so profile.db is the
        # one expected change outside home/. The session also keeps its own migration evidence
        # there (.profile-db-failed-*); that is not a frontend write. A .tmp/.bak.tmp leftover is
        # switch-blocking residue.
        outside = [path for path in own
                   if not (path.startswith("home" + os.sep) or path == "profile.db" or
                           path.split(os.sep, 1)[0].startswith(".profile-db-"))]
        if outside:
            fail(f"{profile['key']}'s tree changed outside its home: {outside}")
        residue = profile_residue(os.path.join(staging["profilesRoot"], profile["id"]),
                                  os.path.join(staging["profilesRoot"], profile["id"], "home",
                                               "ES-DE"))
        if residue:
            fail(f"{profile['key']}'s tree carries write residue: {residue}")
        changed_by_profile[profile["key"]] = own
        print(f"[ui-runner] {profile['key']} changed paths: {own}")
    expected_changes = expect.get("changedPaths", {})
    for key, wanted in expected_changes.items():
        if changed_by_profile.get(key) != sorted(wanted):
            fail(f"{key}'s changed paths are {changed_by_profile.get(key)}, expected "
                 f"{sorted(wanted)}")

    request_path = os.path.join(staging["sessionRoot"], "switch-request.json")
    if expect.get("requestAbsent") and os.path.exists(request_path):
        fail("a switch request was written, but the scenario expects a refusal")

    return {
        "profileState": profile_state,
        "users": device_users,
        "usersAbsent": users_absent,
        "profileMeta": profile_meta,
        "profileMetaRevisions": profile_meta_revisions,
        "deviceSettings": device_settings,
        "profileSettings": profile_settings,
        "profileSettingsAbsent": profile_settings_absent,
        "bundleSeed": bundle_seed,
        "changedByProfile": changed_by_profile,
        "libraryChanges": library_changes,
        "phase": state.get("phase"),
        "lastProfile": (expect.get("lastProfile")
                        if expect.get("lastProfile") in ("$admin", "$signup", "$guest")
                        else last_profile_id),
        "requestAbsent": bool(expect.get("requestAbsent")),
    }


def dump_frontend_log(run_dir):
    """Prints the tail of the frontend's own log, which is where launch problems are reported."""
    path = os.path.join(run_dir, "appdata", "logs", "es_log.txt")
    if not os.path.isfile(path):
        return
    print("[ui-runner] frontend log tail:", file=sys.stderr)
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle.readlines()[-40:]:
            print(f"[ui-runner]   {line.rstrip()}", file=sys.stderr)


def run_launch(binary, script, env, run_dir, timeout, expected_exit=0, ready_expected=None,
               ready_mask=None):
    environment = dict(env)
    environment["ES_DE_UI_TEST_SCRIPT"] = script
    command = [binary, "--no-splash", "--gamelist-only", "--debug", "--resolution", "1280",
               "720"]

    ready_read = None
    ready_write = None
    pass_fds = ()
    if ready_expected is not None:
        ready_read, ready_write = os.pipe()
        environment["NITROPIE_READY_FD"] = str(ready_write)
        pass_fds = (ready_write,)

    try:
        try:
            completed = subprocess.run(command, env=environment, cwd=run_dir, capture_output=True,
                                       text=True, timeout=timeout, pass_fds=pass_fds)
        except subprocess.TimeoutExpired:
            fail(f"the frontend did not finish within {timeout} seconds")
        finally:
            if ready_write is not None:
                os.close(ready_write)
                ready_write = None

        ready = None
        if ready_read is not None:
            with os.fdopen(ready_read, "rb") as handle:
                ready = handle.read(4096)
            ready_read = None
    finally:
        if ready_write is not None:
            os.close(ready_write)
        if ready_read is not None:
            os.close(ready_read)

    print(completed.stdout, end="")
    if completed.stderr:
        print(completed.stderr, end="", file=sys.stderr)

    if completed.returncode != expected_exit:
        fail(f"the frontend exited with {completed.returncode}, expected {expected_exit}")
    if "[ui-test] FAIL" in completed.stdout:
        # The driver's own failure line names the step and the reason; repeat it here so the
        # runner's generic failure is never the only thing in the log.
        for line in completed.stdout.splitlines():
            if line.startswith("[ui-test] FAIL"):
                print(f"[ui-runner] scenario {line}", file=sys.stderr)
        fail("the scenario reported a failure")
    # A scenario may declare that the application exits on its own, for example through a dialog
    # that quits; a clean exit stands in for the PASS line then.
    expected_pass = "[ui-test] expect-exit" in completed.stdout
    if "[ui-test] PASS" not in completed.stdout and not expected_pass:
        fail("the scenario did not report a pass")

    if ready_expected is not None:
        expected = ready_expected.encode()
        if ready != expected:
            fail(f"the readiness pipe carries {ready!r}, expected {expected!r}")
        shown = ready.decode("utf-8", "replace")
        if ready_mask:
            shown = shown.replace(ready_mask, "<nonce>")
        print(f"[ui-runner] readiness line {shown!r} ok")

    captures = {}
    shutdown_commands = []
    for line in completed.stdout.splitlines():
        match = CAPTURE_RE.match(line)
        if match:
            captures[match.group(1)] = {"hashes": list(match.groups()[1:]), "text": []}
            continue
        match = TEXT_RE.match(line)
        if match:
            captures.setdefault(match.group(1), {"hashes": None, "text": []})["text"].append(
                match.group(2))
            continue
        match = SHUTDOWN_RE.match(line)
        if match:
            shutdown_commands.append(match.group(1))

    if not captures:
        fail("the scenario captured no scene")

    return captures, shutdown_commands


def apply_scene_text_masks(captures, masks, label):
    """Masks volatile scene text (for example a wall-clock revision time) before the
    run-to-run comparison. The declared rules must match, so a mask cannot silently
    become a no-op and hide a real difference."""
    if not masks:
        return
    if not isinstance(masks, dict):
        fail("sceneTextMasks must be an object of capture name -> mask list")
    for scene, rules in sorted(masks.items()):
        if scene not in captures:
            fail(f"sceneTextMasks names an uncaptured scene {scene!r}")
        if not isinstance(rules, list):
            fail(f"sceneTextMasks[{scene!r}] must be a list")
        text = "\n".join(captures[scene]["text"])
        captures[scene]["text"] = apply_masks(
            text, rules, f"{label} scene {scene}").split("\n")


def apply_masks(text, masks, what):
    """Applies the masking rules of one declared file to a text.

    A mask is {"pattern": <regex>, "replace": <text>}. It must match at least once and must not
    match again after the replacement, so a mask can never silently become a no-op.
    """
    for mask in masks:
        pattern = mask["pattern"]
        replacement = mask["replace"]
        masked, count = re.subn(pattern, replacement, text)
        if count == 0:
            print(text)
            fail(f"{what}: the mask pattern {pattern!r} matched nothing")
        if re.search(pattern, masked):
            fail(f"{what}: the mask pattern {pattern!r} still matches after masking")
        text = masked
    return text


def parse_masks(entry):
    """Validates the optional `mask` list of a `files` entry and compiles its patterns."""
    if "mask" not in entry:
        return []
    masks = entry["mask"]
    if not isinstance(masks, list) or not masks:
        fail(f"{entry['path']}: mask must be a non-empty list")
    for mask in masks:
        if not isinstance(mask, dict) or set(mask) != {"pattern", "replace"}:
            fail(f"{entry['path']}: every mask needs exactly a pattern and a replace")
        if not isinstance(mask["pattern"], str) or not mask["pattern"]:
            fail(f"{entry['path']}: a mask pattern must be a non-empty string")
        if not isinstance(mask["replace"], str):
            fail(f"{entry['path']}: a mask replace must be a string")
        # Bounded: one regex per named file, of a sane length, and it may not match the empty
        # string, which would let it rewrite arbitrary text.
        if len(mask["pattern"]) > 200:
            fail(f"{entry['path']}: the mask pattern {mask['pattern']!r} is longer than 200 "
                 "characters")
        try:
            compiled = re.compile(mask["pattern"])
        except re.error as error:
            fail(f"{entry['path']}: the mask pattern {mask['pattern']!r} is not valid: {error}")
        if compiled.match(""):
            fail(f"{entry['path']}: the mask pattern {mask['pattern']!r} can match an empty "
                 "string")
    return masks


def check_gamelist(gamelist, expected):
    tree = ET.parse(gamelist)
    root = tree.getroot()
    games = {}
    for game in root.findall("game"):
        path = game.findtext("path")
        if path is None:
            fail("a persisted game has no path")
        games[path] = game

    for path, fields in expected.items():
        if path not in games:
            fail(f"the persisted gamelist has no entry for {path}")
        game = games[path]
        for field, value in fields.items():
            actual = game.findtext(field)
            if actual != value:
                with open(gamelist, encoding="utf-8") as handle:
                    print(handle.read())
                fail(f"{path}: expected {field}={value}, found {actual}")

    return {path: {field: game.findtext(field) for field in expected[path]}
            for path, game in games.items() if path in expected}


def worker_temp_root(index):
    return os.path.join(tempfile.gettempdir(), f"esde-ui-{os.getpid()}-{index}")


def run_worker(args, name, index, baseline_args=(), write_baseline=None):
    """Runs one scenario in its own process so independent scenarios can overlap.

    Each worker keeps the normal single-scenario path, including the sceneBaseline dependency
    resolution, and writes its run directories below the parallel work directory. The short temp
    root is owned by this parent: a successful worker removes it, and a failed one has it moved
    into the preserved failure tree before the next invocation can reuse the path.
    """
    worker_root = worker_temp_root(index)
    remove_tree(worker_root)
    command = [
        sys.executable, os.path.abspath(__file__),
        "--binary", args.binary,
        "--fixtures", args.fixtures,
        "--scenarios", args.scenarios,
        "--work-dir", os.path.join(args.work_dir, "parallel", name),
        "--scenario", name,
        "--timeout", str(args.timeout),
        "--jobs", "1",
        "--temp-root", worker_root,
    ]
    if args.capture_dir:
        command += ["--capture-dir", args.capture_dir]
    if args.supervisor:
        command += ["--supervisor", args.supervisor]
    if args.discard_passed_frames:
        command.append("--discard-passed-frames")
    if write_baseline is not None:
        command += ["--write-baseline", write_baseline]
    if baseline_args:
        command += list(baseline_args)
    completed = subprocess.run(command, capture_output=True, text=True)
    if completed.returncode != 0:
        preserve_failure_tree(args.work_dir, name, worker_root)
    else:
        remove_tree(worker_root)
    if completed.stdout:
        sys.stdout.write(completed.stdout)
    if completed.stderr:
        sys.stderr.write(completed.stderr)
    return completed.returncode, completed.stdout


# Measured longest-first scenario order from the parallel suite (worker seconds). Starting the
# slowest first stops a long journey from becoming the single-worker tail; unknown supervised
# scenarios follow the known ones, and everything else is sorted by name.
DEFAULT_SCENARIO_WEIGHT = 10.0

# Measured M2 legacy scenario durations in seconds (worker time). M1 cold per-scenario
# elapsedSeconds are scaled by the M2 run count (one run by default, two for the determinism
# sentinels), with M2 targeted remeasurements for the trimmed and consolidated scenarios.
# Unlisted scenarios use DEFAULT_SCENARIO_WEIGHT; the deterministic longest-first order and
# twelve-shard LPT balance are derived from this table.
SCENARIO_DURATION_WEIGHTS = {
    "option-editor-repair-roundtrip": 38.5,
    "preset-picker-defaults-roundtrip": 33.4,
    "preset-picker-device-defaults-roundtrip": 32.9,
    "adhoc-marker": 32.5,
    "option-editor-repair-repoint": 28.1,
    "preset-picker-list": 27.0,
    "option-editor-repair-adhoc": 26.6,
    "option-editor-repair-reset": 25.3,
    "preset-picker-async-busy-close": 23.6,
    "adhoc-reconfigure": 20.8,
    "preset-picker-configure": 20.4,
    "adhoc-success": 20.3,
    "option-editor-template-switch": 20.2,
    "preset-picker-rename": 20.0,
    "adhoc-reset": 19.9,
    "option-editor-invalid-run": 19.8,
    "wifi-switch-realistic": 19.6,
    "option-editor-core-switch": 17.7,
    "supervised-profile-security": 17.7,
    "supervised-pattern-b": 17.6,
    "option-editor-problems-reset": 17.0,
    "option-editor-repair-schema-too-new": 16.8,
    "preset-picker-editor-launch-failure-return": 16.8,
    "preset-picker-editor-launch-return": 16.7,
    "config-history-restore-theme": 16.3,
    "option-editor-save-preset": 16.3,
    "option-editor-unavailable": 14.7,
    "helpbar-menu": 14.6,
    "supervised-switch-roundtrip": 14.2,
    "wifi-switch-password-cancel": 14.1,
    "preset-picker-delete": 13.2,
    "preset-picker-kiosk": 13.0,
    "wifi-switch-while-connected": 12.8,
    "preset-picker-order": 11.7,
    "preset-picker-launch-return": 11.5,
    "option-editor-edit-latency": 11.2,
    "preset-picker-adhoc-effective": 11.2,
    "supervised-manage-users": 11.0,
    "preset-picker-kid": 10.9,
    "preset-picker-launch": 10.4,
    "profilelaunch": 10.4,
    "wifi-connect-forget": 10.4,
    "option-editor-submenu-problems": 10.2,
    "preset-picker-incompatible-default": 9.4,
    "profilecollections": 9.3,
    "supervised-device-settings-guest-passcode": 8.7,
    "supervised-admin-policy": 8.6,
    "supervised-profile-metadata": 8.6,
    "supervised-profile-login-toggle": 8.5,
    "option-editor-submenus": 7.4,
    "supervised-live-defaults": 7.0,
    "wifi-declarative-connect": 6.4,
    "supervised-guest-exit": 6.2,
    "supervised-factory-reset": 5.8,
    "profile-reset": 5.5,
    "supervised-profile-atomic": 5.1,
    "supervised-start-failure": 5.0,
    "supervised-profile-admin-lock": 4.4,
    "profileeditinvalid": 4.3,
    "rbac-kid-restore": 4.2,
    "rbac-kid-toggle": 4.1,
    "supervised-phase1-migration": 4.0,
    "favourite": 3.9,
    "supervised-first-login": 3.8,
    "supervised-guest-open": 3.8,
    "wifi-error": 3.8,
    "profileflushfail": 3.7,
    "ethernet-status": 3.6,
    "noprofile": 3.6,
    "profilemaintenance": 3.6,
    "supervised-kiosk-passcode": 3.6,
    "passcode-keyboard": 3.5,
    "config-history-filters": 3.2,
    "profiletoggle": 3.2,
    "supervised-login-refused-retry": 3.2,
    "passcode-gamepad": 3.1,
    "rbac-guest-menu": 3.1,
    "profileempty": 3.0,
    "supervised-crash-resume": 3.0,
    "passcode-verify": 2.9,
    "preset-launch-run": 2.9,
    "chooser-screensaver": 2.8,
    "config-history-game-restore": 2.8,
    "profilebackupfailure": 2.8,
    "config-history-label-pin": 2.7,
    "profile-settings-persist": 2.7,
    "supervised-signup-passcode": 2.7,
    "wifi-password-retry": 2.7,
    "profilesave": 2.6,
    "profilesaverestart": 2.6,
    "rbac-kiosk-menu": 2.6,
    "supervised-profile-delete": 2.6,
    "supervised-profile-last-admin": 2.6,
    "launch-error-78": 2.5,
    "legacyedit": 2.5,
    "profilerestart": 2.5,
    "profileupgrade": 2.5,
    "rbac-admin-gamelist": 2.5,
    "adhoc-marker-reset": 2.4,
    "supervised-first-login-cancel": 2.4,
    "wifi-scan-error": 2.4,
    "preset-picker-naked": 2.3,
    "profile-logout-collection-edit": 2.3,
    "supervised-onboarding": 2.3,
    "supervised-policy-lock": 2.3,
    "supervised-signup": 2.2,
    "legacyrescan": 2.1,
    "profileunknown": 2.0,
    "profile-text-entry": 1.9,
    "profilename": 1.9,
    "wifi-power-on-scan-race": 1.9,
    "chooser-power-reboot": 1.8,
    "chooser-power-shutdown": 1.8,
    "policy-enforcement-refused": 1.8,
    "profile-history-layout": 1.8,
    "profileinvalid": 1.8,
    "rbac-listener-removal": 1.8,
    "glyph-vocabulary": 1.7,
    "supervised-chooser-second": 1.7,
    "onboarding-gamepad": 1.6,
    "security-incomplete-reply": 1.6,
    "chooser-signup": 1.5,
    "profileavatar": 1.5,
    "chooser-system-menu": 1.4,
    "legacyempty": 1.4,
    "chooser-no-escape": 1.3,
    "chooser-signup-passcode": 1.3,
    "onboarding-baked-in-avatars": 1.3,
    "profile-logout-happy": 1.3,
    "profilesavealways": 1.3,
    "rbac-one-profile-logout": 1.3,
    "wifi-disabled": 1.3,
    "chooser-controller-no-escape": 1.2,
    "chooser-login-cancel": 1.2,
    "first-login-passcode": 1.2,
    "legacy-kid-menu": 1.2,
    "onboarding-keyboard": 1.2,
    "profile-menu-single-profile": 1.2,
    "supervised-migration-refusal": 1.2,
    "chooser-onboarding": 1.1,
    "first-login-cancel": 1.1,
    "profileload": 1.0,
    "chooser-boot": 0.9,
    "chooser-login": 0.9,
    "chooser-login-controller": 0.9,
    "profile-settings-bundle-invalid": 0.9,
    "profilebadmetaempty": 0.9,
    "profileunresolved": 0.9,
    "chooser-carousel": 0.8,
    "chooser-controller-navigate": 0.7,
    "noprofile-state-ignored": 0.7,
    "chooser-navigate": 0.6,
    "chooser-rows": 0.6,
    "chooser-baked-in-avatars": 0.5,
    "chooser-guest": 0.5,
    "chooser-notice-long-message": 0.5,
    "chooser-notice-switch-interrupted": 0.5,
    "chooser-readonly-v1": 0.5,
    "chooser-unresolved-selectable": 0.5,
    "chooser-controller-select": 0.4,
    "chooser-no-systems": 0.4,
    "chooser-notice-invalid": 0.4,
    "chooser-notice-last-profile-unknown": 0.4,
    "chooser-notice-session-recovered": 0.4,
    "chooser-notice-start-failed": 0.4,
    "chooser-notice-start-failed-unresolved": 0.4,
    "chooser-notice-switch-aborted": 0.4,
    "chooser-select": 0.4,
}

SLOW_SCENARIO_ORDER = tuple(
    sorted(SCENARIO_DURATION_WEIGHTS, key=lambda name: (-SCENARIO_DURATION_WEIGHTS[name], name)))


def parallel_order(names):
    """Orders scenarios longest-first by the measured order, then by name."""
    rank = {name: index for index, name in enumerate(SLOW_SCENARIO_ORDER)}
    return sorted(names, key=lambda name: (
        (0, rank[name]) if name in rank else
        (1, name) if name.startswith("supervised-") else
        (2, name)))


def scenario_weight(name):
    return SCENARIO_DURATION_WEIGHTS.get(name, DEFAULT_SCENARIO_WEIGHT)


def parse_shard(spec):
    if not isinstance(spec, str) or not re.fullmatch(r"[0-9]+/[0-9]+", spec):
        fail(f"malformed --shard {spec!r}: expected K/N with positive integers")
    index_text, total_text = spec.split("/")
    index = int(index_text)
    total = int(total_text)
    if total < 1 or index < 1 or index > total:
        fail(f"--shard {spec!r} is out of range: expected 1 <= K <= N")
    return index, total


def shard_scenarios(names, index, total):
    if (not isinstance(index, int) or not isinstance(total, int) or total < 1 or
            index < 1 or index > total):
        fail(f"invalid shard {index}/{total}: expected 1 <= K <= N")
    stable = parallel_order(names)
    position = {name: offset for offset, name in enumerate(stable)}
    ordered = sorted(stable, key=lambda name: (-scenario_weight(name), position[name]))
    shards = [[] for _ in range(total)]
    loads = [0.0] * total
    for name in ordered:
        target = min(range(total), key=lambda slot: (loads[slot], slot))
        shards[target].append(name)
        loads[target] += scenario_weight(name)
    return shards[index - 1]


def parse_baseline_files(entries):
    mapping = {}
    for entry in entries or []:
        if not isinstance(entry, str) or "=" not in entry:
            fail(f"malformed --baseline-file {entry!r}: expected <scenario>=<path>")
        scenario, path = entry.split("=", 1)
        if not scenario or not path:
            fail(f"malformed --baseline-file {entry!r}: expected <scenario>=<path>")
        if scenario in mapping:
            fail(f"duplicate --baseline-file for scenario {scenario!r}")
        mapping[scenario] = path
    return mapping


def baseline_path_for(scenario, baseline_files, baseline_dir):
    if scenario in baseline_files:
        return baseline_files[scenario]
    if baseline_dir:
        return os.path.join(baseline_dir, f"{scenario}.json")
    return None


def scenario_baseline_name(scenarios_dir, name):
    path = os.path.join(scenarios_dir, f"{name}.json")
    if not os.path.isfile(path):
        return None
    with open(path, encoding="utf-8") as handle:
        expectations = json.load(handle)
    if not isinstance(expectations, dict):
        return None
    baseline = expectations.get("sceneBaseline")
    if isinstance(baseline, dict) and isinstance(baseline.get("scenario"), str):
        return baseline["scenario"]
    return None


def order_baseline_producers(scenarios_dir, scenarios):
    planned = list(dict.fromkeys(scenarios))
    planned_set = set(planned)
    ordered = []
    visited = set()
    visiting = []

    def visit(name):
        if name in visited:
            return
        if name in visiting:
            fail(f"sceneBaseline cycle: {' -> '.join(visiting + [name])}")
        visiting.append(name)
        baseline_name = scenario_baseline_name(scenarios_dir, name)
        if baseline_name is not None and baseline_name in planned_set:
            visit(baseline_name)
        visiting.pop()
        visited.add(name)
        ordered.append(name)

    for name in planned:
        visit(name)
    return ordered


def plan_scenarios(scenarios_dir, selected, standalone, baseline_files, baseline_dir):
    """Orders selected scenarios and loads explicitly requested scene baselines.

    A scenario with sceneBaseline falls back to running the baseline scenario in front of it only
    for a standalone manual run with no baseline input. When a baseline file or baseline directory
    is supplied, or the baseline scenario is already selected, the cached baseline is consumed
    instead of rerunning chooser-boot. Missing or corrupt explicit baselines fail immediately.
    """
    selected_set = set(selected)
    preloaded = {}
    planned = list(selected)
    for name in list(selected):
        baseline_name = scenario_baseline_name(scenarios_dir, name)
        if baseline_name is None:
            continue
        explicit_path = baseline_path_for(baseline_name, baseline_files, baseline_dir)
        if explicit_path is not None:
            if baseline_name not in preloaded:
                preloaded[baseline_name] = read_scene_baseline(explicit_path, baseline_name)
            continue
        if baseline_name in selected_set:
            continue
        if standalone:
            if baseline_name not in planned:
                planned.insert(0, baseline_name)
                selected_set.add(baseline_name)
            continue
        fail(f"{name}: the baseline scenario {baseline_name} is not selected and no baseline "
             f"file or --baseline-dir was provided")
    for baseline_name, path in baseline_files.items():
        if baseline_name not in preloaded:
            preloaded[baseline_name] = read_scene_baseline(path, baseline_name)
    return order_baseline_producers(scenarios_dir, planned), preloaded


def run_parallel(args, scenarios):
    """Runs baseline producers first, then every other scenario on bounded workers.

    A selected baseline producer such as chooser-boot runs once, writes its scene baseline JSON
    under <work-dir>/baselines, and the dependent workers consume that cache instead of re-running
    chooser-boot. Explicit --baseline-file and --baseline-dir input is passed through and must
    already be valid; a missing or corrupt cache fails the run instead of falling back.
    """
    started = time.monotonic()
    explicit_files = parse_baseline_files(getattr(args, "baseline_file", None))
    explicit_dir = getattr(args, "baseline_dir", None)
    for scenario, path in explicit_files.items():
        read_scene_baseline(path, scenario)
    needed_by = {}
    for name in scenarios:
        baseline_name = scenario_baseline_name(args.scenarios, name)
        if (baseline_name is not None and baseline_name in scenarios and
                baseline_name != name and baseline_name not in explicit_files and
                explicit_dir is None):
            needed_by.setdefault(baseline_name, []).append(name)
    producers = []
    for name in scenarios:
        if name == "chooser-boot" or name in needed_by:
            if name not in producers:
                producers.append(name)
    ordered_producers = parallel_order(producers)
    if "chooser-boot" in ordered_producers:
        ordered_producers.remove("chooser-boot")
        ordered_producers.insert(0, "chooser-boot")
    ordered_producers = order_baseline_producers(args.scenarios, ordered_producers)
    parallel = parallel_order([name for name in scenarios if name not in producers])
    results = {}
    failures = []

    def collect(name, code, output):
        if code != 0:
            failures.append(name)
            return
        elapsed = None
        for line in output.splitlines():
            match = re.match(r"^\[ui-runner\] PASS " + re.escape(name) +
                             r" \(\d+ runs?, ([0-9.]+)s,", line)
            if match:
                elapsed = float(match.group(1))
                break
        results[name] = {"elapsedSeconds": elapsed if elapsed is not None else 0.0}

    worker_baseline_args = []
    for scenario, path in explicit_files.items():
        worker_baseline_args += ["--baseline-file", f"{scenario}={path}"]
    if explicit_dir is not None:
        worker_baseline_args += ["--baseline-dir", explicit_dir]
    generated_dir = os.path.join(args.work_dir, "baselines") if needed_by else None
    next_index = 0
    for name in ordered_producers:
        write_path = (os.path.join(generated_dir, f"{name}.json")
                      if generated_dir and name in needed_by else None)
        if write_path is not None:
            clear_baseline_output(write_path)
        code, output = run_worker(args, name, next_index, baseline_args=worker_baseline_args,
                                  write_baseline=write_path)
        next_index += 1
        collect(name, code, output)
        if code != 0:
            with open(os.path.join(args.work_dir, "results.json"), "w", encoding="utf-8") as handle:
                json.dump(results, handle, indent=2, sort_keys=True)
            fail(f"scenarios failed: {name}; dependent workers were not started")
        if write_path is not None:
            read_scene_baseline(write_path, name)
    if generated_dir is not None:
        worker_baseline_args += ["--baseline-dir", generated_dir]

    from concurrent.futures import ThreadPoolExecutor, as_completed

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = {pool.submit(run_worker, args, name, next_index + offset,
                               worker_baseline_args): name
                   for offset, name in enumerate(parallel, start=1)}
        for future in as_completed(futures):
            name = futures[future]
            code, output = future.result()
            collect(name, code, output)

    with open(os.path.join(args.work_dir, "results.json"), "w", encoding="utf-8") as handle:
        json.dump(results, handle, indent=2, sort_keys=True)

    wall = time.monotonic() - started
    total = sum(entry["elapsedSeconds"] for entry in results.values())
    slowest = sorted(results.items(), key=lambda item: (-item[1]["elapsedSeconds"], item[0]))[:10]
    shard_label = getattr(args, "shard", None) or "all"
    print(f"[ui-runner] parallel {len(results)} scenarios, shard {shard_label}, worker time sum "
          f"{total:.1f}s, wall {wall:.1f}s, jobs {args.jobs}")
    for name, entry in sorted(results.items(),
                              key=lambda item: (-item[1]["elapsedSeconds"], item[0])):
        print(f"[ui-runner] timing {entry['elapsedSeconds']:.3f}s {name}")
    for name, entry in slowest:
        print(f"[ui-runner] slowest {entry['elapsedSeconds']:.1f}s {name}")
    if failures:
        fail("scenarios failed: " + ", ".join(sorted(failures)))


def select_scenarios(scenarios_dir, group):
    names = sorted(os.path.splitext(name)[0]
                   for name in os.listdir(scenarios_dir) if name.endswith(".json"))
    if group is None:
        return names

    selected = []
    for name in names:
        with open(os.path.join(scenarios_dir, f"{name}.json"), encoding="utf-8") as handle:
            scenario_group = json.load(handle).get("group", "legacy")
        if scenario_group not in ("legacy", "codec"):
            fail(f"{name}: unknown scenario group {scenario_group!r}")
        if scenario_group == group:
            selected.append(name)
    return selected


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True)
    parser.add_argument("--fixtures", required=True)
    parser.add_argument("--scenarios", required=True)
    parser.add_argument("--work-dir", required=True)
    parser.add_argument("--scenario")
    parser.add_argument("--scenario-group", choices=("legacy", "codec"))
    parser.add_argument("--discard-passed-frames", action="store_true")
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--supervisor", default=os.environ.get("NITROPIE_DAEMON_BIN"))
    parser.add_argument("--jobs", type=int, default=default_jobs())
    parser.add_argument("--shard")
    parser.add_argument("--exclude-scenario", action="append", default=[])
    parser.add_argument("--write-baseline")
    parser.add_argument("--baseline-file", action="append", default=[])
    parser.add_argument("--baseline-dir")
    parser.add_argument("--capture-dir")
    parser.add_argument("--temp-root", help=argparse.SUPPRESS)
    args = parser.parse_args()

    if args.jobs < 1:
        fail("--jobs must be at least 1")
    shard = parse_shard(args.shard) if args.shard is not None else None
    baseline_files = parse_baseline_files(args.baseline_file)
    if args.write_baseline is not None:
        if not args.scenario:
            fail("--write-baseline requires --scenario")
        clear_baseline_output(args.write_baseline)

    if not os.access(args.binary, os.X_OK):
        fail(f"the frontend binary {args.binary} is not executable")

    selected = ([args.scenario] if args.scenario
                else select_scenarios(args.scenarios, args.scenario_group))
    excluded = set(args.exclude_scenario or [])
    selected = [name for name in selected if name not in excluded]
    if shard is not None:
        selected = shard_scenarios(selected, shard[0], shard[1])
    if not selected:
        fail(f"no scenarios found in {args.scenarios}")

    scenarios, preloaded_baselines = plan_scenarios(
        args.scenarios, selected, args.scenario is not None, baseline_files, args.baseline_dir)

    os.makedirs(args.work_dir, exist_ok=True)
    if args.jobs > 1 and args.scenario is None and len(scenarios) > 1:
        run_parallel(args, scenarios)
        return
    # A Unix socket path is limited to ~104 bytes. The build-tree work directory
    # is longer than that for several names, so keep every run under a short
    # per-process root; the tests only read their own run_dir. A parallel worker
    # receives the root it must use from its parent.
    short_work = args.temp_root or os.path.join(tempfile.gettempdir(), f"esde-ui-{os.getpid()}")
    os.makedirs(short_work, exist_ok=True)
    capture_root = os.path.abspath(args.capture_dir) if args.capture_dir else None
    if capture_root is not None and (capture_root == short_work or
                                     capture_root.startswith(short_work + os.sep)):
        fail("--capture-dir must not be inside the runner temp root")
    # `fail()` exits the process, so an end-of-function cleanup would be skipped. This hook
    # runs on every exit: a successful process removes its temp root, a direct run preserves it
    # in the failure tree, and a worker's root is left to its parent, which preserves it.
    finished = {"ok": False}

    def finish_temp_root_hook():
        finish_temp_root(short_work, finished["ok"], args.temp_root is None, args.work_dir,
                         args.scenario or "suite")

    atexit.register(finish_temp_root_hook)

    results = {}
    scenes = {}
    suite_started = time.monotonic()

    for name in scenarios:
        scenario_started = time.monotonic()
        expectations_path = os.path.join(args.scenarios, f"{name}.json")
        if not os.path.isfile(expectations_path):
            fail(f"missing expectations {expectations_path}")

        with open(expectations_path, encoding="utf-8") as handle:
            expectations = json.load(handle)

        expected_exit = expectations.get("exitStatus", 0)
        if not isinstance(expected_exit, int):
            fail(f"{name}: exitStatus must be an integer")

        wifi = expectations.get("wifi", {})
        wifi_backend = expectations.get("wifiBackend")
        if wifi_backend not in (None, "required", "absent"):
            fail(f"{name}: wifiBackend must be \"required\" or \"absent\"")

        profile = expectations.get("profile")
        chooser = expectations.get("chooser")
        switch = expectations.get("switch")
        supervised = expectations.get("supervised")
        if chooser is not None and profile:
            fail(f"{name}: chooser and profile are mutually exclusive")
        if switch is not None and profile is None:
            fail(f"{name}: switch needs a profile block")
        if switch is not None and chooser is not None:
            fail(f"{name}: switch and chooser are mutually exclusive")
        if supervised is not None:
            if chooser is not None or profile or switch is not None:
                fail(f"{name}: supervised cannot be combined with chooser, profile or switch")
            if not isinstance(supervised, dict):
                fail(f"{name}: supervised must be an object")
            # A supervised scenario drives the compiled supervisor, so a run without it is never
            # silently downgraded to a plain launch or skipped.
            if not args.supervisor:
                fail(f"{name}: the scenario is supervised but --supervisor was not given")
            if not os.access(args.supervisor, os.X_OK):
                fail(f"the supervisor {args.supervisor} is not executable")
            for unsupported in ("files", "request", "unchanged", "persisted", "settings", "wifi",
                                "database", "shutdownCommand"):
                if unsupported in expectations:
                    fail(f"{name}: {unsupported} is not supported in a supervised scenario")
            phases = supervised_phases(supervised)
        if supervised is not None:
            fixture_root = os.path.join(args.fixtures, supervised.get("fixture", name))
        elif chooser is not None:
            fixture_root = os.path.join(args.fixtures, chooser.get("fixture", name))
        elif profile:
            fixture_root = os.path.join(args.fixtures, profile.get("fixture", name))
        else:
            fixture_root = os.path.join(args.fixtures, expectations.get("fixture", name))
        if not os.path.isdir(fixture_root):
            fail(f"missing fixture directory {fixture_root}")

        script_names = expectations.get("launch", [f"{name}.txt"])
        runs = scenario_runs(expectations, name)

        observed = []
        for index in range(runs):
            run_dir = os.path.join(short_work, str(index))
            remove_tree(run_dir)

            global CURRENT_RUN_DIR
            CURRENT_RUN_DIR = run_dir
            nonce = None
            ready_expected = None
            staging = None
            if supervised is not None:
                # The journey's driver scripts live beside the scenario's expectations, under a
                # directory named after the scenario.
                staging = stage_supervised(fixture_root, run_dir, supervised, args.binary,
                                           args.supervisor,
                                           os.path.join(args.scenarios, name))
                env = staging["env"]
                extra_env = {}
            elif chooser is not None:
                nonce = os.urandom(16).hex()
                home, appdata, extra_env = stage_chooser(fixture_root, run_dir, chooser, nonce)
                env = base_environment(home, appdata, run_dir)
                # The supervisor hands the chooser a neutral environment: no appdata override, no
                # profile identity and none of the profile XDG homes. XDG_RUNTIME_DIR stays.
                for variable in ("ESDE_APPDATA_DIR", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
                                 "XDG_STATE_HOME", "XDG_CACHE_HOME"):
                    env.pop(variable, None)
                for variable in [key for key in env if key.startswith("NITROPIE_")]:
                    env.pop(variable)
                ready_expected = f"READY {nonce} chooser\n"
            elif switch is not None:
                home, appdata, extra_env, nonce = stage_switch(fixture_root, run_dir, profile,
                                                               switch)
                env = base_environment(home, appdata, run_dir)
                ready_expected = f"READY {nonce} {profile['id']}\n"
            elif profile:
                home, appdata, extra_env = stage_profile(fixture_root, run_dir, profile)
                env = base_environment(home, appdata, run_dir)
            else:
                home, appdata, extra_env = stage_gamelist(fixture_root, run_dir)
                env = base_environment(home, appdata, run_dir)
            env.update(extra_env)
            gif_test = expectations.get("gifTest")
            if gif_test:
                theme = os.path.join(appdata, "themes", "modern-es-de")
                source_root = os.path.dirname(os.path.abspath(args.binary))
                shutil.copytree(os.path.join(source_root, "themes", "modern-es-de"), theme,
                                dirs_exist_ok=True)
                shutil.copyfile(os.path.join(source_root, "es-core", "tests", "data", "imageio",
                                             gif_test["fixture"]),
                                os.path.join(theme, "assets", "test-animation.gif"))
                theme_file = os.path.join(theme, "theme.xml")
                with open(theme_file, encoding="utf-8") as source:
                    xml = source.read()
                animation = ('<animation name="test-animation"><pos>0.25 0.25</pos>'
                             '<size>0.3 0.3</size><path>./assets/test-animation.gif</path>'
                             '<zIndex>99</zIndex><speed>1</speed>'
                             f'<direction>{gif_test["direction"]}</direction>'
                             f'<iterationCount>{gif_test.get("iterations", 0)}</iterationCount>'
                             '</animation>')
                marker = '<view name="system">'
                if marker not in xml:
                    fail(f"{name}: bundled theme has no system view")
                with open(theme_file, "w", encoding="utf-8") as target:
                    target.write(xml.replace(marker, marker + animation, 1))
                env["ES_DE_UI_FIXED_STEP_MS"] = "20"
                env["ES_DE_UI_CAPTURE_RECT"] = "320 180 384 216"
                env["ES_DE_UI_ANIMATION_WARMUP_TICKS"] = "20"
                if gif_test.get("replacement"):
                    replacement = os.path.join(theme, "assets", "test-animation-replacement.gif")
                    shutil.copyfile(os.path.join(source_root, "es-core", "tests", "data", "imageio",
                                                 gif_test["replacement"]), replacement)
                    env["ES_DE_UI_GIF_REPLACEMENT"] = replacement
                    env["ES_DE_UI_GIF_REPLACEMENT_TICK"] = "45"
                if gif_test.get("pause"):
                    env["ES_DE_UI_ANIMATION_PAUSE_START"] = "25"
                    env["ES_DE_UI_ANIMATION_PAUSE_END"] = "35"
                if gif_test.get("late"):
                    env["ES_DE_UI_LATE_STEP_TICK"] = "30"
                    env["ES_DE_UI_LATE_STEP_MS"] = str(gif_test["late"])
            if expectations.get("glyphCase"):
                env["ES_DE_UI_TEST_GLYPH_CASE"] = "1"
            pixel_checker = expectations.get("pixelChecker")
            pixel_checkers = {
                "imageio": "check_imageio_frames.py",
                "miximage": "check_miximage_frames.py",
                "backcover": "check_backcover_frame.py",
                "gif": "check_gif_frames.py",
                "helpbar": "check_help_bar_frames.py",
                "glyph": "check_glyph_frames.py",
            }
            if pixel_checker:
                if pixel_checker not in pixel_checkers:
                    fail(f"{name}: unknown pixel checker {pixel_checker!r}")
                env["ES_DE_UI_SAVE_FRAMES"] = "1"

            # Only the first determinism run writes PNGs: the second only proves the same
            # frames, so a second set would overwrite the reference set with identical bytes.
            if args.capture_dir and index == 0:
                env["ES_DE_UI_TEST_CAPTURE_DIR"] = os.path.join(args.capture_dir, name)

            passcode = expectations.get("passcode")
            if passcode is not None:
                if not isinstance(passcode, dict) or set(passcode) != {"hash"}:
                    fail(f"{name}: passcode must be an object with only a hash")
                check_passcode_hash(passcode["hash"], name)
                env["ES_DE_UI_PASSCODE_HASH"] = passcode["hash"]

            # A `unchanged` database expectation compares the bytes against the staged seed, so
            # the snapshot has to be taken before the frontend runs.
            database_expectations = expectations.get("database", [])
            if not isinstance(database_expectations, list):
                fail(f"{name}: database must be a list of expectations")
            database_baseline = {}
            for entry in database_expectations:
                if not isinstance(entry, dict) or "path" not in entry:
                    fail(f"{name}: every database expectation needs a path")
                if entry.get("unchanged"):
                    database_baseline[entry["path"]] = database_file_state(
                        os.path.join(run_dir, entry["path"]))

            snapshot_expectation = expectations.get("preUpgradeSnapshot")
            if snapshot_expectation is not None:
                if (not isinstance(snapshot_expectation, dict) or
                        "path" not in snapshot_expectation):
                    fail(f"{name}: preUpgradeSnapshot must be an object with a path")

            manifest_relative = []
            manifest_before = None
            if staging is not None:
                # The shared library and every profile tree must end the journey with only the
                # writes the journey itself is allowed to make.
                manifest_before = manifest_of_paths(run_dir, ["L", "P"])
            elif chooser is not None and expectations.get("unchanged", True):
                manifest_relative = chooser_manifest_paths(run_dir)
                manifest_before = manifest_of_paths(run_dir, manifest_relative)

            wifi_daemon = None
            daemon_server = None
            if wifi_backend == "required":
                mock_path = os.path.join(fixture_root, wifi.get("mock", "wifi-mock.json"))
                if not os.path.isfile(mock_path):
                    fail(f"missing Wi-Fi mock configuration {mock_path}")
                with open(mock_path, encoding="utf-8") as handle:
                    mock_config = json.load(handle)
                if wifi.get("ipv4"):
                    mock_config["ipv4"] = wifi["ipv4"]
                socket_path = os.path.join(run_dir, "nitropied.sock")
                try:
                    os.unlink(socket_path)
                except FileNotFoundError:
                    pass
                wifi_daemon = WifiMockDaemon(socket_path, mock_config).start()
                env["NITROPIE_DAEMON_SOCKET"] = socket_path
            else:
                env.pop("NITROPIE_DAEMON_SOCKET", None)

            launch_captures = []
            launch_database_state = []
            snapshot_checks = []
            supervised_state = {}
            try:
                if staging is not None:
                    captures = {}
                    phase_states = []
                    seen_nonces = []
                    ledger = []
                    for phase_index, phase in enumerate(phases):
                        result = run_supervised(staging, args.timeout, phase_index)
                        # The ledger file accumulates across phases; each phase owns its slice.
                        fresh = result["ledger"][len(ledger):]
                        ledger = result["ledger"]
                        phase_states.append(check_phase(staging, phase, result, fresh,
                                                        seen_nonces))
                        for scene, data in result["captures"].items():
                            if scene in captures:
                                fail(f"two supervised children captured the scene {scene!r}")
                            captures[scene] = data
                    apply_scene_text_masks(captures, supervised.get("sceneTextMasks", {}), name)
                    launch_captures.append(captures)
                    started_ids = set()
                    for phase in phases:
                        for start in phase.get("starts", []):
                            if start.get("profileId") is not None:
                                started_ids.add(resolve_profile_value(
                                    start["profileId"], staging["keys"], "starts", staging))
                    supervised_state = {
                        "phases": phase_states,
                        "final": check_final(staging, phases[-1], manifest_before,
                                             manifest_of_paths(run_dir, ["L", "P"]),
                                             started_ids),
                    }
                else:
                    expected_shutdown = expectations.get("shutdownCommand", "none")
                    if expected_shutdown not in ("none", "poweroff", "reboot"):
                        fail(f"{name}: shutdownCommand must be none, poweroff or reboot")
                    daemon_request = expectations.get("daemonRequest")
                    display_mock = expectations.get("displayMock", False)
                    if not isinstance(display_mock, bool):
                        fail(f"{name}: displayMock must be a boolean")
                    if daemon_request is not None:
                        if (not isinstance(daemon_request, dict) or "golden" not in daemon_request
                                or set(daemon_request) -
                                {"golden", "refusal", "defaults", "revisions", "head"}):
                            fail(f"{name}: daemonRequest needs golden and only accepts refusal, "
                                 "defaults, revisions and head")
                    if daemon_request is not None or display_mock:
                        socket_path = os.path.join(
                            tempfile.gettempdir(),
                            f"esde-daemon-{os.getpid()}-{index}.sock")
                        try:
                            os.unlink(socket_path)
                        except FileNotFoundError:
                            pass
                        request = daemon_request or {}
                        daemon_server = start_daemon_server(
                            socket_path,
                            request.get("refusal"),
                            request.get("defaults"),
                            request.get("revisions"),
                            request.get("head"))
                        env["NITROPIE_DAEMON_SOCKET"] = socket_path
                    for launch_index, script_name in enumerate(script_names, start=1):
                        script = os.path.join(args.scenarios, script_name)
                        if not os.path.isfile(script):
                            fail(f"missing scenario {script}")
                        apply_launch_actions(run_dir, expectations.get("launchActions"),
                                             "before", launch_index, name)
                        captures, shutdown_commands = run_launch(
                            args.binary, script, env, run_dir, args.timeout, expected_exit,
                            ready_expected, nonce)
                        apply_scene_text_masks(captures,
                                               expectations.get("sceneTextMasks", {}),
                                               name)
                        launch_captures.append(captures)
                        if daemon_server is not None and daemon_request is not None:
                            check_daemon_request(
                                daemon_server,
                                os.path.join(fixture_root, daemon_request["golden"]), nonce)
                            try:
                                os.unlink(daemon_server["path"])
                            except FileNotFoundError:
                                pass
                            daemon_server = None
                        if expected_shutdown == "none":
                            if shutdown_commands:
                                fail(f"{name}: unexpected shutdown command "
                                     f"{shutdown_commands}")
                        elif shutdown_commands != [expected_shutdown]:
                            fail(f"{name}: shutdown commands {shutdown_commands}, expected "
                                 f"[{expected_shutdown!r}]")
                        after_launch_databases = [
                            entry for entry in database_expectations
                            if entry.get("afterLaunch") == launch_index]
                        if after_launch_databases:
                            checked = check_databases(
                                run_dir, fixture_root, after_launch_databases,
                                database_baseline, f"{name} launch {launch_index}")
                            launch_database_state.append(
                                {"launch": launch_index, "state": checked})
                        if snapshot_expectation is not None:
                            if snapshot_expectation.get("absentAfterLaunch") == launch_index:
                                snapshot_path = os.path.join(run_dir,
                                                             snapshot_expectation["path"])
                                if os.path.exists(snapshot_path):
                                    fail(f"{name}: the pre-upgrade snapshot was published "
                                         f"although launch {launch_index} should refuse")
                            after = snapshot_expectation.get("afterLaunch")
                            if after is None or after == launch_index:
                                summary, identity = check_pre_upgrade_snapshot(
                                    run_dir, snapshot_expectation,
                                    f"{name} launch {launch_index}")
                                snapshot_checks.append((summary, identity))
                        apply_launch_actions(run_dir, expectations.get("launchActions"),
                                             "after", launch_index, name)
            finally:
                if wifi_daemon is not None:
                    wifi_daemon.stop()
                if daemon_server is not None:
                    daemon_server["stop"]()
                    try:
                        os.unlink(daemon_server["path"])
                    except FileNotFoundError:
                        pass
                    daemon_server = None

            unchanged_state = {}
            if chooser is not None and manifest_before is not None:
                identical = check_unchanged(run_dir, manifest_relative, manifest_before, name)
                digest = hashlib.sha256(repr(manifest_before).encode("utf-8")).hexdigest()
                unchanged_state = {"identical": identical, "entries": len(manifest_before)}
                print(f"[ui-runner] staged manifest unchanged ({len(manifest_before)} entries, "
                      f"sha256 {digest})")
            log_state = {} if staging is not None else check_log(appdata, expectations, name)
            # A supervised journey keeps its expectations under supervised.expect (or the last
            # supervised phase); the frame assertions must read the same level.
            if staging is not None:
                frame_expectations = phases[-1] if phases else {}
            else:
                frame_expectations = expectations
            for captures in launch_captures:
                check_same_frames(captures, frame_expectations.get("sameFrames", []), name)
                check_different_frames(captures, frame_expectations.get("differentFrames", []),
                                       name)
                check_control_free(captures, frame_expectations.get("sceneControlFree", []), name)
            if pixel_checker:
                checker = os.path.join(os.path.dirname(__file__), pixel_checkers[pixel_checker])
                checker_args = [sys.executable, checker, run_dir]
                if pixel_checker == "gif":
                    checker_args.append(name)
                result = subprocess.run(checker_args, capture_output=True, text=True)
                if result.returncode:
                    fail(f"{name}: pixel checks failed: {result.stderr}")
                print(result.stdout, end="")

            wifi_state = {}
            if wifi_backend == "required":
                log_path = os.path.join(appdata, "logs", "es_log.txt")
                if not os.path.isfile(log_path):
                    fail("the frontend did not write es_log.txt")
                with open(log_path, encoding="utf-8", errors="replace") as handle:
                    log_text = handle.read()
                for forbidden in wifi.get("logForbid", []):
                    if forbidden in log_text:
                        fail(f"es_log.txt contains {forbidden!r}")

                wifi_state = wifi_daemon.check_expectations(wifi, name)
                if not any(request["action"] == "wifi-start-scan" or
                           request["action"].startswith("wifi-connect") or
                           request["action"] == "wifi-set-powered"
                           for request in wifi_state["requests"]):
                    fail(f"{name}: the frontend never contacted the Wi-Fi daemon")

            if profile is not None or switch is not None:
                staged_settings = os.path.join(fixture_root, "settings", "es_settings.xml")
                live_settings = os.path.join(appdata, "settings", "es_settings.xml")
                with open(staged_settings, "rb") as handle:
                    expected_settings = handle.read()
                if not os.path.isfile(live_settings):
                    fail("profile mode removed the staged es_settings.xml")
                with open(live_settings, "rb") as handle:
                    actual_settings = handle.read()
                if actual_settings != expected_settings:
                    fail("profile mode modified the staged es_settings.xml")
                print("[ui-runner] staged es_settings.xml unchanged (sha256 "
                      f"{hashlib.sha256(actual_settings).hexdigest()})")

            settings_state = {}
            settings_expectations = expectations.get("settings", {})
            if settings_expectations:
                settings_path = os.path.join(appdata, "settings", "es_settings.xml")
                if not os.path.isfile(settings_path):
                    fail("the frontend did not write es_settings.xml")
                # es_settings.xml is a flat list of elements without a root, so it cannot go
                # through ElementTree. The named boolean is matched directly instead.
                with open(settings_path, encoding="utf-8", errors="replace") as handle:
                    settings_text = handle.read()
                for setting_name, expected_value in settings_expectations.items():
                    match = re.search(r'<bool\s+name="' + re.escape(setting_name) +
                                      r'"\s+value="([^"]*)"', settings_text)
                    if not match:
                        fail(f"es_settings.xml has no bool {setting_name}")
                    actual_value = match.group(1)
                    if actual_value != str(expected_value):
                        fail(f"es_settings.xml has {setting_name}={actual_value}, "
                             f"expected {expected_value}")
                    settings_state[setting_name] = actual_value

            files = {}
            for entry in expectations.get("files", []):
                path = os.path.join(run_dir, entry["path"])
                golden = os.path.join(fixture_root, entry["golden"])
                if not os.path.isfile(path):
                    fail(f"{entry['path']} was not written")
                with open(path, "rb") as handle:
                    actual = handle.read()
                with open(golden, "rb") as handle:
                    expected = handle.read()

                masks = parse_masks(entry)
                if masks:
                    # A masked file is compared as text, with the same rules applied to the actual
                    # file, the golden and the two runs, so the masked form is what is recorded.
                    actual_text = apply_masks(actual.decode("utf-8", "replace"), masks,
                                              f"{entry['path']} (actual)")
                    expected_text = apply_masks(expected.decode("utf-8", "replace"), masks,
                                                f"{entry['golden']} (golden)")
                    if actual_text != expected_text:
                        print(actual_text)
                        fail(f"{entry['path']} does not match {entry['golden']} after masking")
                    files[entry["path"]] = actual_text
                    continue

                if actual != expected:
                    print(actual.decode("utf-8", "replace"))
                    fail(f"{entry['path']} does not match {entry['golden']}")
                files[entry["path"]] = actual.decode("utf-8", "replace")

            database_state = {}
            final_database_expectations = [
                entry for entry in database_expectations if entry.get("afterLaunch") is None]
            if final_database_expectations:
                database_state = check_databases(run_dir, fixture_root,
                                                 final_database_expectations,
                                                 database_baseline, name)
            snapshot_state = {}
            if snapshot_expectation is not None:
                if not snapshot_checks:
                    fail(f"{name}: preUpgradeSnapshot was never checked")
                stable_snapshot = all(identity == snapshot_checks[0][1]
                                      for _, identity in snapshot_checks[1:])
                if snapshot_expectation.get("stableAcrossLaunches"):
                    if len(snapshot_checks) < 2:
                        fail(f"{name}: preUpgradeSnapshot stableAcrossLaunches needs at least "
                             "two launches")
                    if not stable_snapshot:
                        fail(f"{name}: the pre-upgrade snapshot changed between launches")
                snapshot_state = dict(snapshot_checks[-1][0])
                snapshot_state["checks"] = len(snapshot_checks)
                snapshot_state["stableAcrossLaunches"] = stable_snapshot

            request_state = {}
            if chooser is not None or switch is not None:
                request_state = check_request(run_dir, fixture_root,
                                              expectations.get("request"), nonce)
            if chooser is not None:
                check_chooser_home(home)

            gamelist_checks = {}
            if not profile and chooser is None and expectations.get("persisted"):
                gamelist = os.path.join(appdata, "gamelists", "snes", "gamelist.xml")
                gamelist_checks = check_gamelist(gamelist, expectations["persisted"])

            observed.append({"captures": launch_captures, "files": files,
                             "database": database_state,
                             "launchDatabase": launch_database_state,
                             "snapshot": snapshot_state,
                             "persisted": gamelist_checks, "wifi": wifi_state,
                             "settings": settings_state, "request": request_state,
                             "unchanged": unchanged_state, "log": log_state,
                             "supervised": supervised_state})
            print(f"[ui-runner] run {index + 1}/{runs} of {name} passed")

        first = observed[0]
        compare_runs(name, observed, chooser is not None)

        baseline = expectations.get("sceneBaseline")
        if baseline is not None:
            if not isinstance(baseline, dict) or "scenario" not in baseline:
                fail(f"{name}: sceneBaseline needs a scenario")
            baseline_name = baseline["scenario"]
            if baseline_name in scenes:
                baseline_captures = scenes[baseline_name][0]
            elif baseline_name in preloaded_baselines:
                baseline_captures = preloaded_baselines[baseline_name]
            else:
                fail(f"{name}: the baseline scenario {baseline_name} has not run yet")
            check_scene_baseline(first["captures"][0], baseline_captures, baseline, name)
        scenes[name] = first["captures"]

        elapsed = time.monotonic() - scenario_started
        results[name] = {
            "runs": runs,
            "launches": len(first["captures"]),
            "scenes": sorted({scene for launch in first["captures"] for scene in launch}),
            "files": sorted(first["files"]),
            "elapsedSeconds": round(elapsed, 3),
        }
        if runs > 1:
            print(f"[ui-runner] PASS {name} ({runs} runs, {elapsed:.1f}s, identical scene text and "
                  "persisted files)")
        else:
            print(f"[ui-runner] PASS {name} (1 run, {elapsed:.1f}s, scene text and persisted files)")
        if args.discard_passed_frames and pixel_checker:
            for index in range(runs):
                run_dir = os.path.join(short_work, str(index))
                with os.scandir(run_dir) as entries:
                    for entry in entries:
                        if entry.name.endswith(".ppm") and entry.is_file(follow_symlinks=False):
                            os.remove(entry.path)

    with open(os.path.join(args.work_dir, "results.json"), "w", encoding="utf-8") as handle:
        json.dump(results, handle, indent=2, sort_keys=True)
    wall = time.monotonic() - suite_started
    total = sum(entry["elapsedSeconds"] for entry in results.values())
    shard_label = args.shard if args.shard else "all"
    print(f"[ui-runner] shard {shard_label} {len(results)} scenarios, worker time sum "
          f"{total:.1f}s, wall {wall:.1f}s, jobs {args.jobs}")
    for name, entry in sorted(results.items(),
                              key=lambda item: (-item[1]["elapsedSeconds"], item[0])):
        print(f"[ui-runner] timing {entry['elapsedSeconds']:.3f}s {name}")
    if args.write_baseline is not None:
        write_scene_baseline(args.write_baseline, args.scenario, scenes[args.scenario][0])
        print(f"[ui-runner] wrote scene baseline {args.scenario} to {args.write_baseline}")
    finished["ok"] = True


if __name__ == "__main__":
    # The seeding mode is a separate entry point: it needs neither a frontend binary nor a display,
    # and the C++ drift test calls exactly this path.
    if "--seed-profile-db" in sys.argv or "--seed-spec" in sys.argv:
        seed_cli(sys.argv[1:])
    elif "--emit-ui-settings" in sys.argv:
        settings_cli(sys.argv[1:])
    else:
        main()
