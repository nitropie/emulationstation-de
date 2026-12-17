//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchMenuLayout.cpp
//
//  Shared layout and row-key cursor restoration for the launch preset picker and option editor.
//

#include "guis/LaunchMenuLayout.h"

#include "GuiComponent.h"
#include "components/MenuComponent.h"
#include "renderers/Renderer.h"

#include <algorithm>

namespace LaunchMenuLayout
{
    void applyLayout(GuiComponent& owner, MenuComponent& menu)
    {
        // Window owns this top-level component's position, origin and scale while the menu opening
        // effect runs; only the menu is laid out here.
        const float screenWidth {Renderer::getScreenWidth()};
        const float screenHeight {Renderer::getScreenHeight()};
        owner.setSize(screenWidth, screenHeight);

        // Unavailable options carry their reason in the label, so keep the menu wide enough for
        // the full reason to stay readable instead of being clipped by the control column.
        const glm::vec2 menuSize {menu.getSize()};
        const float wantedWidth {
            std::min(screenWidth * 0.90f, std::max(menuSize.x, screenHeight * 1.35f))};
        if (menuSize.x < wantedWidth)
            menu.setSize(wantedWidth, menuSize.y);

        menu.setPosition((screenWidth - menu.getSize().x) / 2.0f, screenHeight * 0.13f);
    }

    RowCursor::RowCursor(MenuComponent& menu)
        : mMenu {menu}
    {
    }

    void RowCursor::beginRebuild(const std::string& focusKey)
    {
        mFocusKey = focusKey;
        if (mFocusKey.empty() && !mRowKeys.empty()) {
            const int cursor {mMenu.getList()->getCursorId()};
            if (cursor >= 0 && static_cast<std::size_t>(cursor) < mRowKeys.size())
                mFocusKey = mRowKeys.at(static_cast<std::size_t>(cursor));
        }

        mMenu.clearRows();
        mRowKeys.clear();
    }

    void RowCursor::addRow(const ComponentListRow& row, const std::string& key)
    {
        mMenu.addRow(row, false, false);
        mRowKeys.push_back(key);
    }

    void RowCursor::finishRebuild(GuiComponent& owner)
    {
        mMenu.refreshSize();

        int targetIndex {0};
        for (std::size_t index {0}; index < mRowKeys.size(); ++index) {
            if (mRowKeys[index] == mFocusKey) {
                targetIndex = static_cast<int>(index);
                break;
            }
        }

        mMenu.getList()->refreshCursor();
        if (targetIndex > 0)
            mMenu.getList()->moveCursor(targetIndex);
        applyLayout(owner, mMenu);
    }
} // namespace LaunchMenuLayout
