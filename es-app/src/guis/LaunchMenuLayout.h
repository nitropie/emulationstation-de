//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchMenuLayout.h
//
//  Shared layout and row-key cursor restoration for the launch preset picker and option editor.
//

#ifndef ES_APP_GUIS_LAUNCH_MENU_LAYOUT_H
#define ES_APP_GUIS_LAUNCH_MENU_LAYOUT_H

#include "components/ComponentList.h"

#include <string>
#include <vector>

class GuiComponent;
class MenuComponent;

namespace LaunchMenuLayout
{
    // The gap between a row's problem marker and the element that follows it.
    inline constexpr float sMarkerGap {8.0f};

    // Positions a modal menu centered on the screen, reserving enough width for option reasons.
    void applyLayout(GuiComponent& owner, MenuComponent& menu);

    // Tracks row keys across rebuilds and restores the cursor to the same logical row.
    class RowCursor
    {
    public:
        explicit RowCursor(MenuComponent& menu);

        void beginRebuild(const std::string& focusKey = "");
        void addRow(const ComponentListRow& row, const std::string& key);
        void finishRebuild(GuiComponent& owner);

    private:
        MenuComponent& mMenu;
        std::vector<std::string> mRowKeys;
        std::string mFocusKey;
    };
} // namespace LaunchMenuLayout

#endif // ES_APP_GUIS_LAUNCH_MENU_LAYOUT_H
