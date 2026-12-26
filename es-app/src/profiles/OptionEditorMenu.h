//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  OptionEditorMenu.h
//
//  Pure multi-level submenu tree model for the option editor: groups option rows by protocol
//  group paths, aggregates validation problem counts recursively, resolves surviving submenu
//  paths after refreshes, and formats submenu titles.
//

#ifndef ES_APP_PROFILES_OPTION_EDITOR_MENU_H
#define ES_APP_PROFILES_OPTION_EDITOR_MENU_H

#include "profiles/LaunchPresetEditor.h"

#include <cstddef>
#include <string>
#include <vector>

namespace LaunchPresets
{
    struct MenuNode {
        std::string key;
        std::string label;
        std::vector<std::size_t> optionIndices;
        std::vector<MenuNode> submenus;
        std::size_t problemCount {0};
    };

    MenuNode buildOptionMenuTree(const std::vector<EditorOption>& options);

    std::vector<std::string> resolveActiveGroupPath(const MenuNode& root,
                                                    const std::vector<std::string>& activePath);

    const MenuNode& nodeAtGroupPath(const MenuNode& root,
                                    const std::vector<std::string>& resolvedPath);

    std::string submenuTitle(const MenuNode& node, bool repairMode);
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_OPTION_EDITOR_MENU_H
