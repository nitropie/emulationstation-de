//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  OptionEditorMenu.cpp
//
//  Pure multi-level submenu tree model for the option editor.
//

#include "profiles/OptionEditorMenu.h"

#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"

#include <algorithm>
#include <utility>

namespace
{
    const LaunchPresets::MenuNode* findChild(const LaunchPresets::MenuNode& parent,
                                             const std::string& key)
    {
        const auto child {
            std::find_if(parent.submenus.cbegin(), parent.submenus.cend(),
                         [&key](const LaunchPresets::MenuNode& node) { return node.key == key; })};
        return child == parent.submenus.cend() ? nullptr : &*child;
    }

    std::size_t computeProblemCounts(LaunchPresets::MenuNode& node,
                                     const std::vector<LaunchPresets::EditorOption>& options)
    {
        std::size_t count {0};
        for (const std::size_t optionIndex : node.optionIndices)
            count += options[optionIndex].problems.size();
        for (LaunchPresets::MenuNode& child : node.submenus)
            count += computeProblemCounts(child, options);
        node.problemCount = count;
        return count;
    }
} // namespace

namespace LaunchPresets
{
    MenuNode buildOptionMenuTree(const std::vector<EditorOption>& options)
    {
        MenuNode root;
        for (std::size_t index {0}; index < options.size(); ++index) {
            MenuNode* current {&root};
            for (const std::string& segment : options[index].group) {
                if (segment.empty())
                    continue;
                const std::string key {Utils::String::toLower(segment)};
                const auto child {
                    std::find_if(current->submenus.begin(), current->submenus.end(),
                                 [&key](const MenuNode& node) { return node.key == key; })};
                if (child == current->submenus.end()) {
                    MenuNode created;
                    created.key = key;
                    created.label = segment;
                    current->submenus.push_back(std::move(created));
                    current = &current->submenus.back();
                }
                else {
                    current = &*child;
                }
            }
            current->optionIndices.push_back(index);
        }
        computeProblemCounts(root, options);
        return root;
    }

    std::vector<std::string> resolveActiveGroupPath(const MenuNode& root,
                                                    const std::vector<std::string>& activePath)
    {
        std::vector<std::string> resolved;
        const MenuNode* current {&root};
        for (const std::string& key : activePath) {
            const MenuNode* child {findChild(*current, key)};
            if (child == nullptr)
                break;
            resolved.push_back(child->key);
            current = child;
        }
        return resolved;
    }

    const MenuNode& nodeAtGroupPath(const MenuNode& root,
                                    const std::vector<std::string>& resolvedPath)
    {
        const MenuNode* current {&root};
        for (const std::string& key : resolvedPath) {
            const MenuNode* child {findChild(*current, key)};
            if (child == nullptr)
                break;
            current = child;
        }
        return *current;
    }

    std::string submenuTitle(const MenuNode& node, const bool repairMode)
    {
        const std::string label {Utils::String::toUpper(node.label)};
        if (repairMode)
            return _("REPAIR") + ": " + label;
        return label;
    }

    FooterMode footerModeFor(const bool repairMode, const bool atRoot)
    {
        if (!atRoot)
            return FooterMode::submenu;
        return repairMode ? FooterMode::rootRepair : FooterMode::rootNormal;
    }

    std::string submenuFocusKey(const std::vector<std::string>& parentPath,
                                const std::string& submenuKey)
    {
        std::string key {"submenu:"};
        for (const std::string& segment : parentPath)
            key += segment + "/";
        return key + submenuKey;
    }

    void pushGroupLevel(std::vector<std::string>& activePath,
                        std::vector<std::string>& returnFocusKeys,
                        const std::string& submenuKey)
    {
        returnFocusKeys.push_back(submenuFocusKey(activePath, submenuKey));
        activePath.push_back(submenuKey);
    }

    bool popGroupLevel(std::vector<std::string>& activePath,
                       std::vector<std::string>& returnFocusKeys,
                       std::string& focusKey)
    {
        if (activePath.empty()) {
            focusKey.clear();
            return false;
        }
        const std::size_t depthBeforePop {activePath.size()};
        activePath.pop_back();
        if (returnFocusKeys.size() >= depthBeforePop) {
            focusKey = std::move(returnFocusKeys[depthBeforePop - 1]);
            returnFocusKeys.resize(activePath.size());
        }
        else {
            focusKey.clear();
        }
        return true;
    }

    void reconcileGroupPath(const MenuNode& root,
                            std::vector<std::string>& activePath,
                            std::vector<std::string>& returnFocusKeys)
    {
        activePath = resolveActiveGroupPath(root, activePath);
        if (returnFocusKeys.size() > activePath.size())
            returnFocusKeys.resize(activePath.size());
    }

    std::string formatGroupPath(const std::vector<std::string>& activePath)
    {
        if (activePath.empty())
            return "root";
        std::string result;
        for (std::size_t index {0}; index < activePath.size(); ++index) {
            if (index > 0)
                result.push_back('/');
            result += activePath[index];
        }
        return result;
    }
} // namespace LaunchPresets
