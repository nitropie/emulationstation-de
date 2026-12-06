#!/usr/bin/env python3
"""Source hygiene guard for the ES-DE fork.

Rejects internal ticket/epic IDs in production sources and CMake files, and
rejects test-only environment hooks outside their target-scoped hook files.
"""

import pathlib
import re
import sys

TICKET_PATTERNS = (
    re.compile(r"\bbad-penguin\b", re.IGNORECASE),
    re.compile(r"\b(?:zp2|3wc|9q0)\.[0-9a-z]+\b", re.IGNORECASE),
    re.compile(r"\b6[B-E]\b"),
)

TEST_ENV_HOOKS = (
    "ES_DE_UI_TEST_",
    "ES_DE_UI_PASSCODE_HASH",
    "ES_DE_WIFI_IPV4_ADDRESS",
    "ES_DE_WIFI_DBUS_BUS",
    "ES_DE_WIFI_RFKILL_PATH",
)

TEST_HOOK_ALLOWLIST = {
    "es-app/src/UiTestDriver.cpp",
    "es-app/src/UiTestDriver.h",
    "es-core/src/wifi/WifiTestHooks.cpp",
}

SCAN_DIRS = (
    "es-app/src",
    "es-core/src",
    "tools/migration/src",
)

SCAN_FILES = (
    "CMakeLists.txt",
    "es-app/CMakeLists.txt",
    "es-core/CMakeLists.txt",
    "tools/migration/CMakeLists.txt",
)

CODE_SUFFIXES = {".h", ".hpp", ".c", ".cc", ".cpp", ".txt"}


def iter_targets(root: pathlib.Path):
    for rel in SCAN_FILES:
        path = root / rel
        if path.is_file():
            yield rel, path
    for rel_dir in SCAN_DIRS:
        base = root / rel_dir
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*")):
            if path.is_file() and path.suffix in CODE_SUFFIXES:
                yield path.relative_to(root).as_posix(), path


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} <source-root>", file=sys.stderr)
        return 2
    root = pathlib.Path(sys.argv[1]).resolve()
    violations = []
    for rel, path in iter_targets(root):
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError as exc:
            violations.append(f"{rel}: unable to read: {exc}")
            continue
        for lineno, line in enumerate(text.splitlines(), start=1):
            for pat in TICKET_PATTERNS:
                if pat.search(line):
                    violations.append(f"{rel}:{lineno}: ticket/slice reference: {line.strip()}")
            if rel not in TEST_HOOK_ALLOWLIST:
                for hook in TEST_ENV_HOOKS:
                    if hook in line:
                        violations.append(
                            f"{rel}:{lineno}: test-only env hook outside allowlist ({hook}): {line.strip()}"
                        )
    if violations:
        print("es-hygiene-check failed:", file=sys.stderr)
        for item in violations:
            print(f"  {item}", file=sys.stderr)
        return 1
    print("es-hygiene-check passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
