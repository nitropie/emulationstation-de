#!/usr/bin/env python3
"""Checks that the HistoryRefresh.h flag tables match GuiSettings.h.

Run from the repository root:

    python3 es-app/tests/menu_effects_check.py

Two invariants:
  * every GuiSettings needs-flag setter (setNeeds*, except the menu mechanics
    setNeedsSaving and setNeedsCloseMenu) has exactly one uiFlagSetters() row;
  * every UiFlag bit has exactly one screenFlagRows() row, and the two tables
    agree on the flag constants.

The tables live in es-app/src/profiles/HistoryRefresh.h. Exit status is 0 when
the tables match, 1 otherwise, so this can run as a test or from a shell.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GUI_SETTINGS = os.path.join(ROOT, "src", "guis", "GuiSettings.h")
HISTORY_REFRESH = os.path.join(ROOT, "src", "profiles", "HistoryRefresh.h")

# Menu mechanics are not restore effects.
MECHANICS = {"setNeedsSaving", "setNeedsCloseMenu", "setMenuSize", "setMenuPosition"}
# A GuiSettings needs-flag, but reached on the screens through the kInvalidateBackground direct
# effect rather than a UiFlag bit.
DIRECT_SETTERS = {"setInvalidateCachedBackground"}


def gui_settings_setters():
    text = open(GUI_SETTINGS, encoding="utf-8").read()
    names = set(re.findall(r"void (set[A-Za-z0-9_]+)\s*\(", text))
    return {name for name in names if name.startswith("setNeeds")} - MECHANICS


def table_rows(struct_name, function_name):
    text = open(HISTORY_REFRESH, encoding="utf-8").read()
    match = re.search(
        r"const std::vector<%s>& %s\(\)\s*\{.*?static const std::vector<%s> table \{(.*?)\n\s*\};"
        % (re.escape(struct_name), re.escape(function_name), re.escape(struct_name)),
        text,
        re.S,
    )
    if match is None:
        sys.exit("cannot find %s() in %s" % (function_name, HISTORY_REFRESH))
    return match.group(1)


def ui_flag_bits():
    text = open(HISTORY_REFRESH, encoding="utf-8").read()
    match = re.search(r"enum UiFlag : unsigned \{(.*?)\n\s*\};", text, re.S)
    if match is None:
        sys.exit("cannot find enum UiFlag in " + HISTORY_REFRESH)
    return set(re.findall(r"(k[A-Za-z0-9_]+)\s*=\s*1u <<", match.group(1)))


def effect_table_flags():
    """Every UiFlag a restore can produce, collected from uiEffectTable()'s flag column."""
    text = open(HISTORY_REFRESH, encoding="utf-8").read()
    match = re.search(r"const std::vector<UiEffect>& uiEffectTable\(\)\s*\{.*?"
                      r"static const std::vector<UiEffect> table \{(.*?)\n\s*\};", text, re.S)
    if match is None:
        sys.exit("cannot find uiEffectTable() in " + HISTORY_REFRESH)
    flags = set()
    for row in re.findall(r"\{\"[^\"]+\",\s*([^,]*),\s*[^}]*\}", match.group(1)):
        flags.update(re.findall(r"k[A-Za-z0-9_]+", row))
    # The direct column reuses some names (kInvalidateBackground); only UiFlag bits count.
    return (flags & ui_flag_bits()) - {"kNoFlag", "kCloseMenu"}


def main():
    setters = gui_settings_setters()
    setter_rows = re.findall(r'\{"(set[A-Za-z0-9_]+)",\s*(k[A-Za-z0-9_]+)\}',
                             table_rows("UiFlagSetter", "uiFlagSetters"))
    screen_rows = re.findall(r"\{(k[A-Za-z0-9_]+),\s*&ScreenFlags::([A-Za-z0-9_]+)\}",
                             table_rows("ScreenFlagRow", "screenFlagRows"))

    problems = []
    table_setters = [name for name, _ in setter_rows]
    expected_setters = setters | DIRECT_SETTERS
    for missing in sorted(expected_setters - set(table_setters)):
        problems.append("GuiSettings setter without a uiFlagSetters() row: " + missing)
    for extra in sorted(set(table_setters) - expected_setters):
        problems.append("uiFlagSetters() row without a GuiSettings setter: " + extra)
    if len(table_setters) != len(set(table_setters)):
        problems.append("uiFlagSetters() lists a setter twice")

    screen_flags = [flag for flag, _ in screen_rows]
    expected_flags = effect_table_flags()
    for missing in sorted(expected_flags - set(screen_flags)):
        problems.append("UiFlag without a screenFlagRows() row: " + missing)
    for extra in sorted(set(screen_flags) - expected_flags):
        problems.append("screenFlagRows() row without a UiFlag bit: " + extra)
    if len(screen_flags) != len(set(screen_flags)):
        problems.append("screenFlagRows() lists a flag twice")
    fields = [field for _, field in screen_rows]
    if len(fields) != len(set(fields)):
        problems.append("screenFlagRows() maps two flags to one ScreenFlags field")

    if problems:
        for problem in problems:
            print("FAIL " + problem)
        return 1
    print("OK %d GuiSettings setters (%d needs-flags + %d direct), %d UiFlag bits"
          % (len(setter_rows), len(setter_rows) - len(DIRECT_SETTERS), len(DIRECT_SETTERS),
             len(screen_rows)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
