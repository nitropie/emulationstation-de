#!/usr/bin/env python3
#  SPDX-License-Identifier: CC0-1.0
#
#  Validates the committed avatar set against its manifest.
#
#  Run from anywhere: `python3 tools/avatars/check_avatars.py`. The defaults
#  point at the baked-in resources, not the current directory.

import argparse
import json
import os
import re
import sys

from PIL import Image

SIZE = 512
MAX_BYTES = 256 * 1024
ID_RE = re.compile(r"^[a-z0-9-]{1,32}$")


def fail(problems, message):
    problems.append(message)


def main():
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    assets = os.path.join(root, "resources", "avatars")
    parser = argparse.ArgumentParser()
    parser.add_argument("--dir", default=assets)
    parser.add_argument("--manifest", default=os.path.join(assets, "avatars.json"))
    args = parser.parse_args()

    problems = []

    with open(args.manifest, encoding="utf-8") as handle:
        manifest = json.load(handle)

    if manifest.get("version") != 1:
        fail(problems, "the manifest version is not 1")

    default = manifest.get("default")
    avatars = manifest.get("avatars")
    if not isinstance(avatars, list) or not avatars:
        fail(problems, "the manifest has no avatars")
        avatars = []

    ids = set()
    files = set()
    for entry in avatars:
        avatar_id = entry.get("id")
        file_name = entry.get("file")
        if not isinstance(avatar_id, str) or not ID_RE.match(avatar_id):
            fail(problems, f"invalid avatar id {avatar_id!r}")
            continue
        if avatar_id in ids:
            fail(problems, f"duplicate avatar id {avatar_id!r}")
        ids.add(avatar_id)
        if not isinstance(file_name, str) or not file_name or "/" in file_name:
            fail(problems, f"invalid file name {file_name!r} for {avatar_id!r}")
            continue
        if file_name in files:
            fail(problems, f"duplicate file {file_name!r}")
        files.add(file_name)

    if default not in ids:
        fail(problems, f"the default {default!r} is not in the manifest")

    present = sorted(name for name in os.listdir(args.dir) if name.endswith(".png"))
    for name in present:
        if name not in files:
            fail(problems, f"file {name!r} has no manifest entry")
    for name in files:
        if name not in present:
            fail(problems, f"manifest entry {name!r} has no file")

    for name in present:
        path = os.path.join(args.dir, name)
        size = os.path.getsize(path)
        if size > MAX_BYTES:
            fail(problems, f"{name} is {size} bytes, over {MAX_BYTES}")
        try:
            with Image.open(path) as image:
                image.load()
                if image.size != (SIZE, SIZE):
                    fail(problems, f"{name} is {image.size}, not {SIZE}x{SIZE}")
                if image.mode != "RGB":
                    fail(problems, f"{name} is {image.mode}, not RGB")
        except Exception as error:  # noqa: BLE001 - report any decoder failure
            fail(problems, f"{name} is not a readable PNG: {error}")

    for problem in problems:
        print(f"avatars: {problem}")

    if problems:
        print(f"avatars: {len(problems)} problem(s)", file=sys.stderr)
        return 1

    print(f"avatars: {len(present)} avatars, default {default}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
