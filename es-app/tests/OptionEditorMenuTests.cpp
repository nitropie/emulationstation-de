//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  OptionEditorMenuTests.cpp
//
//  Unit tests for the pure option-editor submenu tree model: grouping depth, slash preservation,
//  first-appearance ordering, case-insensitive merging, recursive problem counts, active path
//  resolution, and submenu title formatting.
//

#include "TestHarness.h"

#include "profiles/OptionEditorMenu.h"

#include <string>
#include <vector>

namespace
{
    LaunchPresets::EditorOption makeOption(const std::string& id,
                                           const std::vector<std::string>& group,
                                           const std::size_t problemCount = 0)
    {
        LaunchPresets::EditorOption option;
        option.id = id;
        option.label = id;
        option.group = group;
        for (std::size_t index {0}; index < problemCount; ++index) {
            Configurator::RowProblem problem;
            problem.kind = Configurator::ProblemKind::ValueNotAllowed;
            problem.message = "bad value";
            option.problems.push_back(problem);
        }
        return option;
    }
} // namespace

TEST_CASE(optionEditorMenuBuildsEmptyAndFlatTrees)
{
    const LaunchPresets::MenuNode empty {LaunchPresets::buildOptionMenuTree({})};
    EXPECT(empty.optionIndices.empty());
    EXPECT(empty.submenus.empty());
    EXPECT(empty.problemCount == 0);

    const std::vector<LaunchPresets::EditorOption> flatOptions {
        makeOption("distribution", {}),
        makeOption("core", {}, 2),
    };
    const LaunchPresets::MenuNode flat {LaunchPresets::buildOptionMenuTree(flatOptions)};
    EXPECT(flat.optionIndices == (std::vector<std::size_t> {0, 1}));
    EXPECT(flat.submenus.empty());
    EXPECT(flat.problemCount == 2);
}

TEST_CASE(optionEditorMenuBuildsMultiLevelTreePreservingOrderSlashesAndEmptySegments)
{
    const std::vector<LaunchPresets::EditorOption> options {
        makeOption("core", {}),
        makeOption("config.video_threaded", {"Video"}),
        makeOption("coreOptions.mupen.uncat", {"Core Options"}),
        makeOption("coreOptions.mupen.pak", {"Core Options", "Pak/Controller Options"}),
        makeOption("coreOptions.mupen.deep", {"Core Options", "Advanced", "Timing"}),
        makeOption("systemFiles.bios", {"System Files"}),
        makeOption("config.empty_segment", {"", "Audio"}),
    };
    const LaunchPresets::MenuNode root {LaunchPresets::buildOptionMenuTree(options)};

    EXPECT(root.optionIndices == (std::vector<std::size_t> {0}));
    EXPECT(root.submenus.size() == 4);
    if (root.submenus.size() != 4)
        return;

    EXPECT(root.submenus[0].key == "video");
    EXPECT(root.submenus[0].label == "Video");
    EXPECT(root.submenus[0].optionIndices == (std::vector<std::size_t> {1}));
    EXPECT(root.submenus[0].submenus.empty());

    const LaunchPresets::MenuNode& coreOptions {root.submenus[1]};
    EXPECT(coreOptions.key == "core options");
    EXPECT(coreOptions.label == "Core Options");
    EXPECT(coreOptions.optionIndices == (std::vector<std::size_t> {2}));
    EXPECT(coreOptions.submenus.size() == 2);
    if (coreOptions.submenus.size() == 2) {
        EXPECT(coreOptions.submenus[0].key == "pak/controller options");
        EXPECT(coreOptions.submenus[0].label == "Pak/Controller Options");
        EXPECT(coreOptions.submenus[0].optionIndices == (std::vector<std::size_t> {3}));
        EXPECT(coreOptions.submenus[0].submenus.empty());

        EXPECT(coreOptions.submenus[1].key == "advanced");
        EXPECT(coreOptions.submenus[1].label == "Advanced");
        EXPECT(coreOptions.submenus[1].optionIndices.empty());
        EXPECT(coreOptions.submenus[1].submenus.size() == 1);
        if (coreOptions.submenus[1].submenus.size() == 1) {
            EXPECT(coreOptions.submenus[1].submenus[0].key == "timing");
            EXPECT(coreOptions.submenus[1].submenus[0].label == "Timing");
            EXPECT(coreOptions.submenus[1].submenus[0].optionIndices ==
                   (std::vector<std::size_t> {4}));
        }
    }

    EXPECT(root.submenus[2].key == "system files");
    EXPECT(root.submenus[2].label == "System Files");
    EXPECT(root.submenus[2].optionIndices == (std::vector<std::size_t> {5}));

    EXPECT(root.submenus[3].key == "audio");
    EXPECT(root.submenus[3].label == "Audio");
    EXPECT(root.submenus[3].optionIndices == (std::vector<std::size_t> {6}));
}

TEST_CASE(optionEditorMenuMergesCaseInsensitivelyKeepingFirstSeenSpelling)
{
    const std::vector<LaunchPresets::EditorOption> options {
        makeOption("config.a", {"video"}),
        makeOption("config.b", {"Video"}),
        makeOption("coreOptions.c.one", {"Core Options", "Hacks"}),
        makeOption("coreOptions.c.two", {"core options", "hacks"}),
    };
    const LaunchPresets::MenuNode root {LaunchPresets::buildOptionMenuTree(options)};

    EXPECT(root.submenus.size() == 2);
    if (root.submenus.size() != 2)
        return;

    EXPECT(root.submenus[0].key == "video");
    EXPECT(root.submenus[0].label == "video");
    EXPECT(root.submenus[0].optionIndices == (std::vector<std::size_t> {0, 1}));

    EXPECT(root.submenus[1].key == "core options");
    EXPECT(root.submenus[1].label == "Core Options");
    EXPECT(root.submenus[1].submenus.size() == 1);
    if (root.submenus[1].submenus.size() == 1) {
        EXPECT(root.submenus[1].submenus[0].key == "hacks");
        EXPECT(root.submenus[1].submenus[0].label == "Hacks");
        EXPECT(root.submenus[1].submenus[0].optionIndices == (std::vector<std::size_t> {2, 3}));
    }
}

TEST_CASE(optionEditorMenuAggregatesProblemCountsRecursivelyExcludingRootFromSubmenus)
{
    const std::vector<LaunchPresets::EditorOption> options {
        makeOption("core", {}, 3),
        makeOption("config.video", {"Video"}, 1),
        makeOption("coreOptions.c.uncat", {"Core Options"}, 1),
        makeOption("coreOptions.c.nested", {"Core Options", "Advanced"}, 2),
        makeOption("coreOptions.c.deep", {"Core Options", "Advanced", "Timing"}, 4),
        makeOption("systemFiles.bios", {"System Files"}, 0),
    };
    const LaunchPresets::MenuNode root {LaunchPresets::buildOptionMenuTree(options)};

    EXPECT(root.problemCount == 11);
    EXPECT(root.submenus.size() == 3);
    if (root.submenus.size() != 3)
        return;

    EXPECT(root.submenus[0].problemCount == 1);
    EXPECT(root.submenus[1].problemCount == 7);
    if (root.submenus[1].submenus.size() == 1) {
        EXPECT(root.submenus[1].submenus[0].problemCount == 6);
        if (root.submenus[1].submenus[0].submenus.size() == 1)
            EXPECT(root.submenus[1].submenus[0].submenus[0].problemCount == 4);
    }
    EXPECT(root.submenus[2].problemCount == 0);
}

TEST_CASE(optionEditorMenuResolvesActivePathLooksUpNodesAndFormatsTitles)
{
    const std::vector<LaunchPresets::EditorOption> options {
        makeOption("coreOptions.c.deep", {"Core Options", "Advanced", "Timing"}),
        makeOption("systemFiles.bios", {"System Files"}),
    };
    const LaunchPresets::MenuNode root {LaunchPresets::buildOptionMenuTree(options)};

    EXPECT(LaunchPresets::resolveActiveGroupPath(root, {}).empty());
    EXPECT(LaunchPresets::resolveActiveGroupPath(root, {"core options", "advanced", "timing"}) ==
           (std::vector<std::string> {"core options", "advanced", "timing"}));
    EXPECT(LaunchPresets::resolveActiveGroupPath(root, {"core options", "advanced", "removed"}) ==
           (std::vector<std::string> {"core options", "advanced"}));
    EXPECT(LaunchPresets::resolveActiveGroupPath(root, {"core options", "missing", "timing"}) ==
           (std::vector<std::string> {"core options"}));
    EXPECT(LaunchPresets::resolveActiveGroupPath(root, {"gone", "timing"}).empty());

    const LaunchPresets::MenuNode& rootLookup {LaunchPresets::nodeAtGroupPath(root, {})};
    EXPECT(&rootLookup == &root);
    const LaunchPresets::MenuNode& deepNode {
        LaunchPresets::nodeAtGroupPath(root, {"core options", "advanced", "timing"})};
    EXPECT(deepNode.key == "timing");
    EXPECT(deepNode.label == "Timing");
    EXPECT(deepNode.optionIndices == (std::vector<std::size_t> {0}));

    const LaunchPresets::MenuNode& systemFilesNode {
        LaunchPresets::nodeAtGroupPath(root, {"system files"})};
    EXPECT(LaunchPresets::submenuTitle(systemFilesNode, false) == "SYSTEM FILES");
    EXPECT(LaunchPresets::submenuTitle(systemFilesNode, true) == "REPAIR: SYSTEM FILES");
    EXPECT(LaunchPresets::submenuTitle(deepNode, false) == "TIMING");
    EXPECT(LaunchPresets::submenuTitle(deepNode, true) == "REPAIR: TIMING");
}

TEST_CASE(optionEditorMenuFooterModesAndFocusKeys)
{
    EXPECT(LaunchPresets::footerModeFor(false, true) == LaunchPresets::FooterMode::rootNormal);
    EXPECT(LaunchPresets::footerModeFor(true, true) == LaunchPresets::FooterMode::rootRepair);
    EXPECT(LaunchPresets::footerModeFor(false, false) == LaunchPresets::FooterMode::submenu);
    EXPECT(LaunchPresets::footerModeFor(true, false) == LaunchPresets::FooterMode::submenu);
    EXPECT(LaunchPresets::submenuFocusKey({}, "core options") == "submenu:core options");
    EXPECT(LaunchPresets::submenuFocusKey({"core options", "advanced"}, "timing") ==
           "submenu:core options/advanced/timing");
    EXPECT(LaunchPresets::formatGroupPath({}).compare("root") == 0);
    EXPECT(LaunchPresets::formatGroupPath({"core options"}) == "core options");
    EXPECT(LaunchPresets::formatGroupPath({"core options", "advanced", "timing"}) ==
           "core options/advanced/timing");
}

TEST_CASE(optionEditorMenuStacksPushPopAndReconcileEdgeCases)
{
    std::vector<std::string> path;
    std::vector<std::string> focusKeys;
    std::string popped;

    EXPECT(!LaunchPresets::popGroupLevel(path, focusKeys, popped));
    EXPECT(popped.empty());
    EXPECT(path.empty());
    EXPECT(focusKeys.empty());

    LaunchPresets::pushGroupLevel(path, focusKeys, "core options");
    LaunchPresets::pushGroupLevel(path, focusKeys, "advanced");
    EXPECT(path == (std::vector<std::string> {"core options", "advanced"}));
    EXPECT(focusKeys ==
           (std::vector<std::string> {"submenu:core options", "submenu:core options/advanced"}));

    popped = "stale";
    EXPECT(LaunchPresets::popGroupLevel(path, focusKeys, popped));
    EXPECT(popped == "submenu:core options/advanced");
    EXPECT(path == (std::vector<std::string> {"core options"}));
    EXPECT(focusKeys == (std::vector<std::string> {"submenu:core options"}));

    // Focus stack shorter than active path: pops path safely and clears focus key.
    std::vector<std::string> deepPath {"core options", "advanced"};
    std::vector<std::string> shortFocus {"submenu:core options"};
    popped = "stale";
    EXPECT(LaunchPresets::popGroupLevel(deepPath, shortFocus, popped));
    EXPECT(popped.empty());
    EXPECT(deepPath == (std::vector<std::string> {"core options"}));
    EXPECT(shortFocus == (std::vector<std::string> {"submenu:core options"}));

    // Focus stack longer than active path: returns matching slot and trims extra entries.
    std::vector<std::string> onePath {"core options"};
    std::vector<std::string> longFocus {"submenu:core options", "submenu:stale", "submenu:extra"};
    EXPECT(LaunchPresets::popGroupLevel(onePath, longFocus, popped));
    EXPECT(popped == "submenu:core options");
    EXPECT(onePath.empty());
    EXPECT(longFocus.empty());

    // reconcileGroupPath trims both activePath and returnFocusKeys when a submenu vanishes.
    const std::vector<LaunchPresets::EditorOption> options {
        makeOption("coreOptions.c.uncat", {"Core Options"}),
    };
    const LaunchPresets::MenuNode root {LaunchPresets::buildOptionMenuTree(options)};
    std::vector<std::string> active {"core options", "removed"};
    std::vector<std::string> returns {"submenu:core options", "submenu:removed", "submenu:extra"};
    LaunchPresets::reconcileGroupPath(root, active, returns);
    EXPECT(active == (std::vector<std::string> {"core options"}));
    EXPECT(returns == (std::vector<std::string> {"submenu:core options"}));
}

TEST_CASE(optionEditorMenuDrillDownNeverPreservesASameNamedNestedSubmenuRow)
{
    // A nested submenu shares its canonical key with the submenu that contains it, twice over.
    const std::vector<LaunchPresets::EditorOption> options {
        makeOption("a", {"Video"}),
        makeOption("b", {"Video", "Video"}),
        makeOption("c", {"Video", "Video", "Video"}),
    };
    const LaunchPresets::MenuNode root {LaunchPresets::buildOptionMenuTree(options)};
    EXPECT(root.submenus.size() == 1);
    if (root.submenus.size() != 1)
        return;
    const LaunchPresets::MenuNode& level1 {root.submenus[0]};
    EXPECT(level1.submenus.size() == 1);
    if (level1.submenus.size() != 1)
        return;
    const LaunchPresets::MenuNode& level2 {level1.submenus[0]};
    EXPECT(level1.key == level2.key);

    std::vector<std::string> path;
    std::vector<std::string> returnKeys;

    // The row that opens the first level, and the cursor key the editor preserves across the
    // rebuild that follows the drill-down.
    const std::string rootRowKey {LaunchPresets::submenuFocusKey(path, level1.key)};
    LaunchPresets::pushGroupLevel(path, returnKeys, level1.key);

    // The preserved key must not name any row of the level that was just opened, so the cursor
    // lands on the first row.
    const std::string nestedRowKey {LaunchPresets::submenuFocusKey(path, level2.key)};
    EXPECT(nestedRowKey != rootRowKey);

    const std::string firstLevelPreserved {nestedRowKey};
    LaunchPresets::pushGroupLevel(path, returnKeys, level2.key);
    const std::string deepestRowKey {LaunchPresets::submenuFocusKey(path, level2.key)};
    EXPECT(deepestRowKey != firstLevelPreserved);
    EXPECT(deepestRowKey != rootRowKey);

    // Stepping back restores the row that opened each level.
    std::string focusKey;
    EXPECT(LaunchPresets::popGroupLevel(path, returnKeys, focusKey));
    EXPECT(focusKey == nestedRowKey);
    EXPECT(LaunchPresets::popGroupLevel(path, returnKeys, focusKey));
    EXPECT(focusKey == rootRowKey);
    EXPECT(path.empty());
    EXPECT(returnKeys.empty());
}
