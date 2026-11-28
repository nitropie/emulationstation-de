#!/usr/bin/env python3
#  SPDX-License-Identifier: MIT
#
#  ES-DE Frontend
#  run_ui_tests.py
#
#  Runs the native UI scenarios against the real frontend binary and checks the persisted
#  results. See README.md in this directory.

import argparse
import fcntl
import hashlib
import json
import os
import re
import select
import shutil
import stat
import struct
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
import zlib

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
CHOOSER_NOTICE_KINDS = ("start-failed", "switch-aborted", "switch-interrupted",
                        "session-recovered", "last-profile-unknown")
REQUEST_ID_RE = re.compile(r'"requestId":"[0-9a-f]{32}"')


# The run directory of the run currently being checked, so fail() can print the frontend log.
CURRENT_RUN_DIR = None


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


def base_environment(home, appdata, run_dir):
    env = dict(os.environ)
    env.update({
        "HOME": home,
        "ESDE_APPDATA_DIR": appdata,
        "SDL_VIDEODRIVER": "offscreen",
        "SDL_VIDEO_DRIVER": "offscreen",
        "SDL_VIDEO_EGL_DRIVER": os.path.join(libglvnd_dir(), "libEGL.so.1"),
        "LIBGL_ALWAYS_SOFTWARE": "1",
        "GALLIUM_DRIVER": "llvmpipe",
        "LIBGL_DRIVERS_PATH": mesa_driver_dir(),
        "__EGL_VENDOR_LIBRARY_DIRS": egl_vendor_dir(),
        "LD_LIBRARY_PATH": libglvnd_dir(),
    })
    return env


def count_network_blocks(text, ssid):
    """Counts the network={} blocks for one SSID in a wpa_supplicant configuration."""
    count = 0
    for chunk in text.split("network={")[1:]:
        block = chunk.split("}", 1)[0]
        if f'ssid="{ssid}"' in block:
            count += 1
    return count


def remove_tree(path):
    """Removes a run directory after making every entry writable.

    The fixtures are copied from the Nix store, and scenarios such as profileflushfail make parts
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


def stage_gamelist_data(fixture_root, home, appdata):
    roms_root = os.path.join(home, "ROMs")
    for directory in (roms_root, os.path.join(appdata, "custom_systems"),
                      os.path.join(appdata, "gamelists"),
                      os.path.join(appdata, "settings")):
        os.makedirs(directory, exist_ok=True)

    shutil.copyfile(os.path.join(fixture_root, "custom_systems", "es_systems.xml"),
                    os.path.join(appdata, "custom_systems", "es_systems.xml"))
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
    return home, appdata, {}


def stage_profile(fixture_root, run_dir, profile):
    home = os.path.join(run_dir, "home")
    appdata = os.path.join(run_dir, "appdata")
    profile_dir = os.path.join(run_dir, "profile")
    avatars_dir = os.path.join(run_dir, "avatars")
    for directory in (home, appdata, profile_dir, avatars_dir,
                      os.path.join(appdata, "settings")):
        os.makedirs(directory)

    stage_gamelist_data(fixture_root, home, appdata)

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

    metadata = profile.get("metadata", "profile.json")
    metadata_path = os.path.join(profile_dir, "profile.json")
    shutil.copyfile(os.path.join(fixture_root, metadata), metadata_path)
    os.chmod(metadata_path, 0o644)

    with open(os.path.join(fixture_root, profile.get("catalog", "catalog.json.in")),
              encoding="utf-8") as handle:
        catalog = handle.read().replace("@RUN@", run_dir)
    catalog_path = os.path.join(profile_dir, "catalog.json")
    with open(catalog_path, "w", encoding="utf-8") as handle:
        handle.write(catalog)

    env = {
        "NITROPIE_PROFILE_CATALOG": catalog_path,
        "NITROPIE_PROFILE_ID": profile["id"],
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


def stage_chooser(fixture_root, run_dir, chooser, nonce):
    """Stages the chooser contract instead of a normal fixture.

    HOME is R/chooser-home and the catalog lives under P. The three catalog entries point into
    the P tree; only their metadata files and the avatar manifest are read by the chooser. R
    holds the committed last profile and, when declared, a session notice. The runner owns the
    readiness pipe; its write end is handed to each launch as NITROPIE_READY_FD.
    """
    session_root = os.path.join(run_dir, "R")
    profiles_root = os.path.join(run_dir, "P")
    home = os.path.join(session_root, "chooser-home")
    os.makedirs(home)

    # A scenario may stage a minimal es_settings.xml under the chooser HOME. The controller
    # scenarios disable the input-device notification popup so the scene stays deterministic.
    settings = chooser.get("settings", {})
    if settings:
        if not isinstance(settings, dict):
            fail("chooser.settings must be an object of boolean settings")
        settings_dir = os.path.join(home, "ES-DE", "settings")
        os.makedirs(settings_dir, exist_ok=True)
        with open(os.path.join(settings_dir, "es_settings.xml"), "w", encoding="utf-8") as handle:
            handle.write('<?xml version="1.0" encoding="UTF-8"?>\n<settings>\n')
            for name, value in sorted(settings.items()):
                if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9]+", name):
                    fail(f"chooser.settings has an invalid name {name!r}")
                if not isinstance(value, bool):
                    fail(f"chooser.settings[{name!r}] must be a boolean")
                handle.write(f'    <bool name="{name}" value="{str(value).lower()}" />\n')
            handle.write("</settings>\n")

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
        if slug.startswith("extra"):
            index = int(slug[5:])
            write_json(os.path.join(profile_dir, "profile.json"), {
                "schema": "nitropie.profile",
                "version": 1,
                "id": ids[slug],
                "displayName": extra[index - 1],
                "avatar": "dog" if index % 2 else "cat",
            })
        else:
            source = os.path.join(fixture_root, "profiles", f"{slug}.json")
            if not os.path.isfile(source):
                fail(f"missing chooser metadata fixture {source}")
            shutil.copyfile(source, os.path.join(profile_dir, "profile.json"))

    os.makedirs(os.path.join(profiles_root, "library"), exist_ok=True)
    avatars_dir = os.path.join(profiles_root, "avatars")
    os.makedirs(avatars_dir)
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

    with open(os.path.join(fixture_root, "catalog.json.in"), encoding="utf-8") as handle:
        catalog_text = handle.read().replace("@RUN@", run_dir)
    if extra:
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

    appdata = os.path.join(home, "ES-DE")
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
    """Checks `logAbsent` and `logPresent` against the frontend's own log."""
    absent = expectations.get("logAbsent", [])
    present = expectations.get("logPresent", [])
    for patterns in (absent, present):
        if not isinstance(patterns, list) or not all(isinstance(p, str) and p for p in patterns):
            fail(f"{label}: log patterns must be non-empty strings")
    if not absent and not present:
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
    return {"absent": list(absent), "present": list(present)}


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
    same = own["hashes"] == base["hashes"]
    if frame == "same" and not same:
        fail(f"{label}: the frame hash differs from the baseline")
    if frame == "differs" and same:
        fail(f"{label}: the frame hash equals the baseline")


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


def stage_switch(fixture_root, run_dir, profile, switch):
    """Stages a two-profile profile-mode run with the session switch environment.

    The active profile is the standard `profile` fixture entry (HOME and appdata under the run
    directory); the second profile is appended to the generated catalog and gets its own P tree.
    R holds the switch request path, and each launch gets a fresh nonce and readiness pipe.
    """
    home, appdata, env = stage_profile(fixture_root, run_dir, profile)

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
        metadata_path = os.path.join(second_dir, "profile.json")
        shutil.copyfile(metadata_source, metadata_path)

        with open(catalog_path, encoding="utf-8") as handle:
            catalog = json.load(handle)
        catalog["profiles"].append({
            "id": second_id,
            "metadata": metadata_path,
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

    settings = switch.get("settings", {})
    if settings:
        if not isinstance(settings, dict):
            fail("switch.settings must be an object of string settings")
        settings_path = os.path.join(appdata, "settings", "es_settings.xml")
        if not os.path.isfile(settings_path):
            fail("switch.settings needs a staged settings fixture")
        with open(settings_path, encoding="utf-8") as handle:
            settings_text = handle.read()
        additions = ""
        for name, value in sorted(settings.items()):
            if not isinstance(name, str) or not re.fullmatch(r"[A-Za-z0-9]+", name):
                fail(f"switch.settings has an invalid name {name!r}")
            if isinstance(value, bool):
                additions += f'    <bool name="{name}" value="{str(value).lower()}" />\n'
            elif isinstance(value, int):
                additions += f'    <int name="{name}" value="{value}" />\n'
            elif isinstance(value, str):
                additions += f'    <string name="{name}" value="{value}" />\n'
            else:
                fail(f"switch.settings[{name!r}] must be a string, integer or boolean")
        settings_text = settings_text.replace("</settings>", additions + "</settings>")
        with open(settings_path, "w", encoding="utf-8") as handle:
            handle.write(settings_text)

    # Make the settings flush fail: pugixml cannot write over a directory at the settings path.
    flush_fail = switch.get("flushFail")
    if flush_fail is not None:
        if flush_fail != "settings":
            fail("switch.flushFail must be \"settings\"")
        settings_path = os.path.join(appdata, "settings", "es_settings.xml")
        if os.path.exists(settings_path):
            os.remove(settings_path)
        os.makedirs(settings_path)

    session_root = os.path.join(run_dir, "R")
    os.makedirs(session_root, exist_ok=True)
    nonce = os.urandom(16).hex()
    env.update({
        "NITROPIE_SESSION_MODE": "profile",
        "NITROPIE_SESSION_NONCE": nonce,
        "NITROPIE_SESSION_ROOT": session_root,
        "NITROPIE_SWITCH_REQUEST": os.path.join(session_root, "switch-request.json"),
    })
    return home, appdata, env, nonce


# ------------------------------------------------------------------ supervised

# The session events that describe the child lifecycle. Every other event is either a startup
# failure, a refusal or a diagnostic, and a supervised scenario forbids all of those.
SUPERVISED_EVENT_KEYS = ("event", "mode", "profileId", "source", "target", "kind")
SUPERVISED_LIFECYCLE = ("child-started", "child-ready", "switch-accepted", "notice",
                        "notice-cleared", "child-crashed")
SUPERVISED_FORBIDDEN = ("notice", "ready-rejected", "ready-timeout", "switch-rejected",
                        "child-crashed", "residue", "stragglers")
SUPERVISED_STATE_SCHEMA = "nitropie.profile-session-state"
SUPERVISED_LAST_SCHEMA = "nitropie.profile-last"
SUPERVISED_PROFILE_STATE_SCHEMA = "nitropie.profile-state"
SUPERVISED_LAYOUT_SCHEMA = "nitropie.profile-layout"
SUPERVISED_RECEIPT_SCHEMA = "nitropie.profile-migration"
SUPERVISED_INVENTORY_SCHEMA = "nitropie.profile-migration-inventory"
UUID4_RE = re.compile(r"[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}")


def canonical_json(document):
    """The canonical JSON encoding the session files use: sorted keys, no spaces, one newline."""
    return json.dumps(document, sort_keys=True, separators=(",", ":")) + "\n"


def write_canonical(path, document):
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(canonical_json(document))


def supervised_profiles(supervised):
    """Validates the declared profiles of a supervised scenario and returns them in order."""
    profiles = supervised.get("profiles")
    if not isinstance(profiles, list) or len(profiles) < 2:
        fail("supervised.profiles must declare at least two profiles")
    declared = []
    for entry in profiles:
        if not isinstance(entry, dict) or set(entry) != {"key", "id", "metadata"}:
            fail("every supervised profile needs exactly key, id and metadata")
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
        declared.append(entry)
    return declared


def profile_key_map(profiles):
    """The key-to-id map used by expectation entries, which name profiles by their key."""
    return {entry["key"]: entry["id"] for entry in profiles}


def resolve_profile_value(value, keys, what):
    """Resolves a profile key in an expectation to its id; an id must be declared."""
    if value is None:
        return None
    if not isinstance(value, str) or not value:
        fail(f"{what} must be a profile key, an id or null")
    if value in keys:
        return keys[value]
    if value in keys.values():
        return value
    fail(f"{what} names an undeclared profile {value!r}")


def write_supervisor_wrapper(run_dir, binary, scenarios_dir, ledger_path, counters_dir,
                             start_failures, crash):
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
    body = f"""#!{sys.executable}
import json
import os
import signal
import subprocess
import sys
import time

SCENARIOS = {scenarios_dir!r}
LEDGER = {ledger_path!r}
COUNTERS = {counters_dir!r}
BINARY = {binary!r}
RUN = {run_dir!r}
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
}}
with open(LEDGER, "a", encoding="utf-8") as handle:
    handle.write(json.dumps(line, sort_keys=True) + "\\n")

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
    os.execv(BINARY, command)

# Crash fault: relay the readiness line, wait for the watched profile state, then die by signal.
ready_fd = int(environment["NITROPIE_READY_FD"])
read_fd, write_fd = os.pipe()
environment["NITROPIE_READY_FD"] = str(write_fd)
child = subprocess.Popen(command, env=environment, pass_fds=(write_fd,))
os.close(write_fd)
line = b""
while not line.endswith(b"\\n") and len(line) < 256:
    chunk = os.read(read_fd, 1)
    if not chunk:
        break
    line += chunk
if line:
    os.write(ready_fd, line)
os.close(read_fd)

watch = os.path.join(environment.get("HOME", ""), CRASH["watch"])
deadline = time.time() + CRASH["timeout"]
while time.time() < deadline and not os.path.isfile(watch):
    time.sleep(0.05)
os.kill(child.pid, signal.SIGKILL)
child.wait()
os.kill(os.getpid(), signal.SIGKILL)
"""
    with open(wrapper, "w", encoding="utf-8") as handle:
        handle.write(body)
    os.chmod(wrapper, 0o755)
    return wrapper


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
        crash = {
            "profileId": resolve_profile_value(crash.get("profileId"), keys,
                                               "faults.crash profileId"),
            "attempt": crash.get("attempt", 1),
            "watch": crash.get("watch", "ES-DE/profile-state/snes.json"),
            "timeout": crash.get("timeout", 30),
        }
        if not isinstance(crash["attempt"], int) or crash["attempt"] < 1:
            fail("faults.crash attempt must be a positive integer")
        if not isinstance(crash["watch"], str) or not crash["watch"]:
            fail("faults.crash watch must be a relative path")
        if not isinstance(crash["timeout"], (int, float)) or crash["timeout"] <= 0:
            fail("faults.crash timeout must be a positive number")

    settings_flush_fail = supervised.get("settingsFlushFail")
    if settings_flush_fail is True:
        flush_fail_key = default_id
    elif settings_flush_fail:
        flush_fail_key = resolve_profile_value(settings_flush_fail, keys,
                                               "settingsFlushFail")
    else:
        flush_fail_key = None

    session_root = os.path.join(run_dir, "R")
    profiles_root = os.path.join(run_dir, "P")
    library_root = os.path.join(run_dir, "L")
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
                          os.path.join(home, ".config"),
                          os.path.join(home, ".local", "share"),
                          os.path.join(home, ".local", "state"),
                          os.path.join(home, ".cache")):
            os.makedirs(directory, exist_ok=True)
        settings_path = os.path.join(appdata, "settings", "es_settings.xml")
        shutil.copyfile(os.path.join(fixture_root, "settings", "es_settings.xml"),
                        settings_path)
        # The settings flush fails because pugixml cannot write over a directory at the settings
        # path. This is the same mechanism the direct-launch flush-failure scenario uses.
        if profile["id"] == flush_fail_key:
            os.remove(settings_path)
            os.makedirs(settings_path)
        shutil.copyfile(os.path.join(fixture_root, "custom_systems", "es_systems.xml"),
                        os.path.join(appdata, "custom_systems", "es_systems.xml"))
        rom_source = os.path.join(fixture_root, "roms", "snes")
        for name in sorted(os.listdir(rom_source)):
            shutil.copyfile(os.path.join(rom_source, name),
                            os.path.join(home, "ROMs", "snes", name))
        metadata_path = os.path.join(base, "profile.json")
        shutil.copyfile(os.path.join(fixture_root, profile["metadata"]), metadata_path)
        with open(metadata_path, encoding="utf-8") as handle:
            metadata = json.load(handle)
        if metadata.get("id") != profile["id"]:
            fail(f"{profile['metadata']} carries {metadata.get('id')!r}, the scenario declares "
                 f"{profile['id']!r}")
        entries.append({
            "id": profile["id"],
            "metadata": metadata_path,
            "home": home,
            "appdata": appdata,
            "saves": os.path.join(home, "saves"),
            "xdgConfigHome": os.path.join(home, ".config"),
            "xdgDataHome": os.path.join(home, ".local", "share"),
            "xdgStateHome": os.path.join(home, ".local", "state"),
            "xdgCacheHome": os.path.join(home, ".cache"),
        })
        homes[profile["key"]] = home

    shutil.copytree(os.path.join(fixture_root, "library", "gamelists"),
                    os.path.join(library_root, "gamelists"))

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

    layout = {
        "schema": SUPERVISED_LAYOUT_SCHEMA,
        "version": 1,
        "libraryRoot": library_root,
        "profilesRoot": profiles_root,
        "sessionRoot": session_root,
        "backupRoot": backup_root,
        "profiles": entries,
    }
    layout_path = os.path.join(run_dir, "layout.json")
    write_canonical(layout_path, layout)
    with open(layout_path, "rb") as handle:
        fingerprint = hashlib.sha256(handle.read()).hexdigest()

    catalog = {
        "version": 1,
        "default": default_id,
        "libraryRoot": library_root,
        "avatarManifest": os.path.join(avatars_dir, "avatars.json"),
        "profiles": entries,
    }
    catalog_path = os.path.join(run_dir, "catalog.json")
    write_canonical(catalog_path, catalog)

    inventory = {
        "schema": SUPERVISED_INVENTORY_SCHEMA,
        "version": 1,
        "profileId": default_id,
        "layoutFingerprint": fingerprint,
        "gamelists": {},
        "settings": {},
        "collections": {},
        "saves": {},
    }
    inventory_raw = canonical_json(inventory).encode("utf-8")
    digest = hashlib.sha256(inventory_raw).hexdigest()
    inventories = os.path.join(session_root, "migration-inventories")
    os.makedirs(inventories)
    with open(os.path.join(inventories, f"{digest}.json"), "wb") as handle:
        handle.write(inventory_raw)
    write_canonical(os.path.join(session_root, "migration.json"), {
        "schema": SUPERVISED_RECEIPT_SCHEMA,
        "version": 1,
        "status": "complete",
        "initialProfileId": default_id,
        "inventoryDigest": digest,
        "layoutFingerprint": fingerprint,
    })

    ledger_path = os.path.join(run_dir, "ledger.jsonl")
    counters_dir = os.path.join(run_dir, "counters")
    os.makedirs(counters_dir)
    wrapper = write_supervisor_wrapper(run_dir, binary, scenarios_dir, ledger_path, counters_dir,
                                      start_failures, crash)

    supervisor_home = os.path.join(run_dir, "supervisor-home")
    os.makedirs(supervisor_home)
    env = base_environment(supervisor_home, os.path.join(supervisor_home, "ES-DE"), run_dir)
    env["XDG_RUNTIME_DIR"] = runtime_dir
    # The children write into the per-profile cache home, and Mesa's shader cache there is a set
    # of content-addressed files that would make the per-profile path assertions depend on the
    # driver's internal cache state. Disabling it keeps every write the journey makes explicit.
    env["MESA_SHADER_CACHE_DISABLE"] = "1"

    # Prove the staged contract is accepted by the compiled supervisor before it starts a child:
    # a broken layout, catalog, receipt or inventory must fail here, not as a confusing refusal
    # in the middle of the journey.
    validate_command = [
        supervisor,
        "validate",
        "--session-root", session_root,
        "--layout-file", layout_path,
        "--catalog-file", catalog_path,
        "--expected-layout-fingerprint", fingerprint,
        "--expected-catalog-destination", catalog_path,
        "--shared-root", library_root,
    ]
    validation = subprocess.run(validate_command, env=env, cwd=run_dir, capture_output=True,
                                text=True, timeout=120)
    if validation.returncode != 0:
        print(validation.stdout, end="", file=sys.stderr)
        print(validation.stderr, end="", file=sys.stderr)
        fail(f"the staged session was refused by nitropie-session validate "
             f"(status {validation.returncode})")
    try:
        payload = json.loads(validation.stdout)
    except json.JSONDecodeError:
        fail(f"nitropie-session validate printed {validation.stdout!r}, not a JSON status")
    if payload.get("status") != "valid" or payload.get("default") != default_id:
        fail(f"nitropie-session validate reported {payload!r}")
    print(f"[ui-runner] staged session valid (default {default_id}, "
          f"fingerprint {fingerprint})")

    command = [
        supervisor,
        "--session-root", session_root,
        "--layout-file", layout_path,
        "--catalog-file", catalog_path,
        "--expected-layout-fingerprint", fingerprint,
        "--expected-catalog-destination", catalog_path,
        "--shared-root", library_root,
        "--ready-timeout-secs", "60",
        # A failing start is retried with this pause. The scenario forbids the notice events the
        # retries produce, so any retry fails the scenario instead of slowing it down.
        "--backoff-seconds", "0.05",
        "--cgroup-procs-file", os.path.join(run_dir, "cgroup-procs"),
        "--chooser-exec", wrapper,
        "--exec", wrapper,
    ]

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
    }


def parse_supervisor_events(path):
    """Parses the supervisor's event log from its stderr.

    The supervisor writes one JSON object per line. The children inherit the same stderr, so the
    frontend's own log lines are interleaved with the events; every line that looks like a JSON
    object must be a well-formed event, and everything else is child output.
    """
    events = []
    if not os.path.isfile(path):
        return events
    with open(path, encoding="utf-8", errors="replace") as handle:
        for number, line in enumerate(handle, start=1):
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
            # A refusal is a JSON diagnostic without an event name; its effect is the process
            # exit status, which the scenario asserts, so it is not part of the event order.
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


def run_supervised(staging, timeout, phase_index=0):
    """Runs the supervisor once and returns its exit status, events, ledger and frame captures.

    Each phase writes its own supervisor stdout/stderr files, so the evidence of an earlier
    supervisor start survives a later one.
    """
    run_dir = staging["runDir"]
    stdout_path = os.path.join(run_dir, f"supervisor-{phase_index}.out")
    stderr_path = os.path.join(run_dir, f"supervisor-{phase_index}.err")
    cgroup_path = os.path.join(run_dir, "cgroup-procs")
    lock_path = os.path.join(staging["sessionRoot"], "session.lock")

    started = time.time()
    with open(stdout_path, "wb") as stdout, open(stderr_path, "wb") as stderr:
        process = subprocess.Popen(staging["command"], env=staging["env"], cwd=run_dir,
                                   stdout=stdout, stderr=stderr)
        # The supervisor reads this file when it decides whether the service cgroup is quiet. The
        # harness runs the supervisor as an ordinary child of the test runner, whose own cgroup
        # contains processes that are not part of the session, so the file stands in for the
        # systemd cgroup and lists the supervisor alone.
        with open(cgroup_path, "w", encoding="utf-8") as handle:
            handle.write(f"{process.pid}\n")

        deadline = time.time() + timeout
        lock_held = None
        while process.poll() is None:
            if time.time() > deadline:
                # SIGTERM lets the supervisor drive its own child shutdown; SIGKILL would leave
                # an orphaned frontend behind.
                process.terminate()
                try:
                    process.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
                fail(f"the supervisor did not finish within {timeout} seconds")
            if lock_held is None:
                if any(event["event"] == "child-started"
                       for event in parse_supervisor_events(stderr_path)):
                    lock_held = session_lock_held(lock_path)
            time.sleep(0.05)
        status = process.wait()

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
            captures[name] = {"hashes": match.groups()[1:], "text": []}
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
    """Checks the favourite flag of the named games in one system state file per profile.

    The personal store only records games it has seen state for, so an expectation of `true`
    requires an entry and an expectation of `false` requires the flag not to be set, whether the
    entry is absent or present.
    """
    observed = {}
    for key, games in expected.items():
        profile_id = staging["keys"].get(key)
        if profile_id is None:
            fail(f"supervised.profileState names an undeclared profile {key!r}")
        path = os.path.join(staging["profilesRoot"], profile_id, "home", "ES-DE",
                            "profile-state", "snes.json")
        document = read_json_file(path, f"{key}'s profile state")
        if document.get("schema") != SUPERVISED_PROFILE_STATE_SCHEMA or document.get("version") != 1:
            fail(f"{key}'s profile state has the wrong schema or version")
        if document.get("system") != "snes":
            fail(f"{key}'s profile state is for system {document.get('system')!r}")
        fields = {}
        for record in document.get("entries", []):
            if record.get("type") != "game":
                fail(f"{key}'s profile state carries a non-game record")
            if record.get("path") in fields:
                fail(f"{key}'s profile state carries {record.get('path')} twice")
            fields[record.get("path")] = record.get("fields", {})
        for game, favourite in games.items():
            if favourite is True:
                if game not in fields:
                    fail(f"{key}'s profile state has no entry for {game}")
                if fields[game].get("favorite") is not True:
                    fail(f"{key}'s profile state does not mark {game} as favourite")
            elif favourite is False:
                if fields.get(game, {}).get("favorite") is True:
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
        for field in ("mode", "profileId", "source", "target", "kind"):
            if field in entry:
                value = entry[field]
                if field == "profileId":
                    value = resolve_profile_value(value, keys, "expect.events profileId")
                elif field in ("source", "target") and value != "chooser":
                    value = resolve_profile_value(value, keys, f"expect.events {field}")
                item[field] = value
        resolved.append(item)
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
        wanted_id = resolve_profile_value(wanted.get("profileId"), keys, "expect.starts")
        if start.get("mode") != wanted.get("mode") or start.get("profileId") != wanted_id or \
                start.get("script") != wanted.get("script"):
            fail(f"the wrapper start {start} does not match {wanted}")
        if wanted.get("fault") is not None and start.get("fault") != wanted.get("fault"):
            fail(f"the wrapper start {start} did not carry the injected "
                 f"{wanted.get('fault')!r} fault")
        if start.get("home") != (staging["chooserHome"] if wanted.get("mode") == "chooser"
                                 else os.path.join(staging["profilesRoot"], wanted_id, "home")):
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

    seen_nonces.extend(nonces)
    return {
        "events": lifecycle,
        "starts": [{"mode": start["mode"], "profileId": start["profileId"],
                    "script": start["script"], "fault": start.get("fault")}
                   for start in ledger],
        "lockHeld": result["lockHeld"],
    }


def check_final(staging, expect, before_manifest, after_manifest):
    """Checks the committed session state and the staged trees after the last phase."""
    keys = staging["keys"]

    state = read_json_file(os.path.join(staging["sessionRoot"], "session-state.json"),
                           "session-state.json")
    if state.get("schema") != SUPERVISED_STATE_SCHEMA or state.get("version") != 1:
        fail("session-state.json has the wrong schema or version")
    if state.get("phase") != expect.get("phase"):
        fail(f"session-state.json ended in phase {state.get('phase')!r}, expected "
             f"{expect.get('phase')!r}")
    last = read_json_file(os.path.join(staging["sessionRoot"], "last-profile.json"),
                          "last-profile.json")
    if last.get("schema") != SUPERVISED_LAST_SCHEMA or last.get("version") != 1:
        fail("last-profile.json has the wrong schema or version")
    last_id = resolve_profile_value(expect.get("lastProfile"), keys, "expect.lastProfile")
    if last.get("profileId") != last_id:
        fail(f"last-profile.json committed {last.get('profileId')!r}, expected {last_id!r}")

    profile_state = check_profile_state(staging, expect.get("profileState", {}))

    changes = manifest_changes(before_manifest, after_manifest)
    library_changes = [path for path in changes if path == "L" or path.startswith("L/")]
    if library_changes:
        fail(f"the shared library changed: {library_changes}")
    library_entries = [entry for entry in after_manifest if entry[0].startswith("L/")]
    digest = hashlib.sha256(repr(library_entries).encode("utf-8")).hexdigest()
    print(f"[ui-runner] shared library unchanged ({len(library_entries)} entries, "
          f"sha256 {digest})")

    changed_by_profile = {}
    for profile in staging["profiles"]:
        prefix = os.path.join("P", profile["id"])
        own = sorted(os.path.relpath(path, prefix) for path in changes
                     if path == prefix or path.startswith(prefix + os.sep))
        if "profile.json" in own:
            fail(f"profile metadata of {profile['key']} was written")
        outside = [path for path in own if not path.startswith("home" + os.sep)]
        if outside:
            fail(f"{profile['key']}'s tree changed outside its home: {outside}")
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
        "changedByProfile": changed_by_profile,
        "libraryChanges": library_changes,
        "phase": state.get("phase"),
        "lastProfile": last.get("profileId"),
        "requestAbsent": bool(expect.get("requestAbsent")),
    }


def start_wifi_server(binary, mock, config_path, rfkill_path=None):
    """Starts the fake wpa_supplicant service and waits until it owns the bus name."""
    if not os.access(binary, os.X_OK):
        fail(f"the Wi-Fi test server {binary} is not executable")
    if not os.path.isfile(mock):
        fail(f"missing Wi-Fi mock configuration {mock}")

    server_env = dict(os.environ)
    if rfkill_path:
        server_env["ES_DE_WIFI_RFKILL_PATH"] = rfkill_path

    process = subprocess.Popen([binary, "--config", mock, "--config-path", config_path],
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                               env=server_env)
    deadline = time.time() + 15
    while time.time() < deadline:
        if process.poll() is not None:
            output = process.stdout.read() if process.stdout else ""
            fail(f"the Wi-Fi test server exited before becoming ready: {output.strip()}")
        ready, _, _ = select.select([process.stdout], [], [], 0.2)
        if not ready:
            continue
        line = process.stdout.readline()
        if "es-wifi-test-server ready" in line:
            return process

    process.kill()
    process.wait()
    fail("the Wi-Fi test server did not become ready")


def stop_wifi_server(process):
    if process is None:
        return
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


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
    for line in completed.stdout.splitlines():
        match = CAPTURE_RE.match(line)
        if match:
            captures[match.group(1)] = {"hashes": match.groups()[1:], "text": []}
            continue
        match = TEXT_RE.match(line)
        if match:
            captures.setdefault(match.group(1), {"hashes": None, "text": []})["text"].append(
                match.group(2))

    if not captures:
        fail("the scenario captured no scene")

    return captures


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


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", required=True)
    parser.add_argument("--fixtures", required=True)
    parser.add_argument("--scenarios", required=True)
    parser.add_argument("--work-dir", required=True)
    parser.add_argument("--wifi-server")
    parser.add_argument("--scenario")
    parser.add_argument("--timeout", type=int, default=180)
    # The compiled session supervisor. Supervised scenarios never skip: without it they fail.
    # ctest owns the command line of the packaged check, so it supplies the path through the
    # environment instead.
    parser.add_argument("--supervisor", default=os.environ.get("NITROPIE_SESSION_BIN"))
    args = parser.parse_args()

    if not os.access(args.binary, os.X_OK):
        fail(f"the frontend binary {args.binary} is not executable")

    scenarios = ([args.scenario] if args.scenario
                 else sorted(os.path.splitext(name)[0]
                             for name in os.listdir(args.scenarios) if name.endswith(".json")))
    if not scenarios:
        fail(f"no scenarios found in {args.scenarios}")

    os.makedirs(args.work_dir, exist_ok=True)
    results = {}
    scenes = {}

    for name in scenarios:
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
        if wifi_backend == "required" and not args.wifi_server:
            print(f"[ui-runner] SKIP {name} (Wi-Fi backend absent)")
            continue
        if wifi_backend == "absent" and args.wifi_server:
            print(f"[ui-runner] SKIP {name} (Wi-Fi backend present)")
            continue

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
            for unsupported in ("files", "request", "unchanged", "persisted", "settings", "wifi"):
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
        runs = expectations.get("runs", 2)
        if runs < 2:
            fail("a scenario has to run at least twice to prove determinism")

        observed = []
        for index in range(runs):
            run_dir = os.path.join(args.work_dir, f"{name}-run-{index}")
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

            manifest_relative = []
            manifest_before = None
            if staging is not None:
                # The shared library and every profile tree must end the journey with only the
                # writes the journey itself is allowed to make.
                manifest_before = manifest_of_paths(run_dir, ["L", "P"])
            elif chooser is not None and expectations.get("unchanged", True):
                manifest_relative = chooser_manifest_paths(run_dir)
                manifest_before = manifest_of_paths(run_dir, manifest_relative)

            config_path = os.path.join(run_dir, wifi.get("config", "imperative.conf"))
            wifi_server = None
            if wifi_backend == "required":
                rfkill_path = os.path.join(run_dir, "rfkill")
                with open(rfkill_path, "w", encoding="utf-8"):
                    pass
                env["ES_DE_WIFI_DBUS_BUS"] = "session"
                env["ES_DE_WIFI_RFKILL_PATH"] = rfkill_path
                if wifi.get("ipv4"):
                    env["ES_DE_WIFI_IPV4_ADDRESS"] = wifi["ipv4"]
                wifi_server = start_wifi_server(
                    args.wifi_server,
                    os.path.join(fixture_root, wifi.get("mock", "wifi-mock.json")),
                    config_path,
                    rfkill_path)

            launch_captures = []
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
                    launch_captures.append(captures)
                    supervised_state = {
                        "phases": phase_states,
                        "final": check_final(staging, phases[-1], manifest_before,
                                             manifest_of_paths(run_dir, ["L", "P"])),
                    }
                else:
                    for script_name in script_names:
                        script = os.path.join(args.scenarios, script_name)
                        if not os.path.isfile(script):
                            fail(f"missing scenario {script}")
                        launch_captures.append(run_launch(args.binary, script, env, run_dir,
                                                          args.timeout, expected_exit,
                                                          ready_expected, nonce))
            finally:
                stop_wifi_server(wifi_server)

            unchanged_state = {}
            if chooser is not None and manifest_before is not None:
                identical = check_unchanged(run_dir, manifest_relative, manifest_before, name)
                digest = hashlib.sha256(repr(manifest_before).encode("utf-8")).hexdigest()
                unchanged_state = {"identical": identical, "entries": len(manifest_before)}
                print(f"[ui-runner] staged manifest unchanged ({len(manifest_before)} entries, "
                      f"sha256 {digest})")
            log_state = {} if staging is not None else check_log(appdata, expectations, name)
            for captures in launch_captures:
                check_same_frames(captures, expectations.get("sameFrames", []), name)
                check_control_free(captures, expectations.get("sceneControlFree", []), name)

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

                if os.path.isfile(config_path):
                    mode = stat.S_IMODE(os.stat(config_path).st_mode)
                    if mode != 0o600:
                        fail(f"{wifi.get('config', 'imperative.conf')} has mode {oct(mode)}")
                    with open(config_path, encoding="utf-8", errors="replace") as handle:
                        config_text = handle.read()
                    for forbidden in wifi.get("configForbid", []):
                        if forbidden in config_text:
                            fail(f"the persisted Wi-Fi configuration contains {forbidden!r}")
                    for required in wifi.get("configRequire", []):
                        if required not in config_text:
                            fail(f"the persisted Wi-Fi configuration does not contain {required!r}")
                    if wifi.get("configEmpty") and config_text.strip():
                        fail(f"{wifi.get('config', 'imperative.conf')} is not empty")
                    for ssid, expected in wifi.get("configBlocks", {}).items():
                        actual = count_network_blocks(config_text, ssid)
                        if actual != expected:
                            fail(
                                f"{wifi.get('config', 'imperative.conf')} has {actual} network "
                                f"blocks for {ssid!r}, expected {expected}")
                    wifi_state["config"] = config_text
                elif wifi.get("expectConfig") and not wifi.get("configEmpty"):
                    fail(f"{wifi.get('config', 'imperative.conf')} was not written")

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
                             "persisted": gamelist_checks, "wifi": wifi_state,
                             "settings": settings_state, "request": request_state,
                             "unchanged": unchanged_state, "log": log_state,
                             "supervised": supervised_state})
            print(f"[ui-runner] run {index + 1}/{runs} of {name} passed")

        first = observed[0]
        for index, run in enumerate(observed[1:], start=2):
            if len(run["captures"]) != len(first["captures"]):
                fail(f"{name}: run {index} launched a different number of times")
            for launch, (left, right) in enumerate(zip(first["captures"], run["captures"])):
                left_text = {scene: data["text"] for scene, data in left.items()}
                right_text = {scene: data["text"] for scene, data in right.items()}
                if left_text != right_text:
                    fail(f"{name}: run {index} launch {launch + 1} produced different scene text")
                if chooser is not None:
                    left_hashes = {scene: data["hashes"] for scene, data in left.items()}
                    right_hashes = {scene: data["hashes"] for scene, data in right.items()}
                    if left_hashes != right_hashes:
                        fail(f"{name}: run {index} launch {launch + 1} produced different frames")
            if run["files"] != first["files"]:
                fail(f"{name}: run {index} persisted different files than run 1")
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

        baseline = expectations.get("sceneBaseline")
        if baseline is not None:
            if not isinstance(baseline, dict) or "scenario" not in baseline:
                fail(f"{name}: sceneBaseline needs a scenario")
            baseline_name = baseline["scenario"]
            if baseline_name not in scenes:
                fail(f"{name}: the baseline scenario {baseline_name} has not run yet")
            check_scene_baseline(first["captures"][0], scenes[baseline_name][0], baseline, name)
        scenes[name] = first["captures"]

        results[name] = {
            "runs": runs,
            "launches": len(first["captures"]),
            "scenes": sorted({scene for launch in first["captures"] for scene in launch}),
            "files": sorted(first["files"]),
        }
        print(f"[ui-runner] PASS {name} ({runs} runs, identical scene text and persisted files)")

    with open(os.path.join(args.work_dir, "results.json"), "w", encoding="utf-8") as handle:
        json.dump(results, handle, indent=2, sort_keys=True)


if __name__ == "__main__":
    main()
