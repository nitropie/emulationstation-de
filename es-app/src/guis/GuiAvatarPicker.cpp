//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiAvatarPicker.cpp
//

#include "guis/GuiAvatarPicker.h"

#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>

GuiAvatarPicker::GuiAvatarPicker(ProfileAvatars::Manifest manifest,
                                 std::string selectedId,
                                 std::function<void(const std::string&)> onChosen,
                                 std::function<void()> onBack)
    : mManifest {std::move(manifest)}
    , mSelectedId {std::move(selectedId)}
    , mOnChosen {std::move(onChosen)}
    , mOnBack {std::move(onBack)}
{
    Renderer* renderer {Renderer::getInstance()};
    const float s {scale()};
    const float padding {24.0f * s};
    const float titleHeight {Font::get(FONT_SIZE_LARGE)->getLetterHeight() +
                             renderer->getScreenHeight() * 0.055f};
    mTileSize = std::round(96.0f * s);
    mTileGap = std::round(14.0f * s);

    const float gridWidth {columns() * mTileSize + (columns() - 1) * mTileGap};
    const float gridHeight {visibleRows() * mTileSize + (visibleRows() - 1) * mTileGap};
    const int totalRows {(static_cast<int>(mManifest.avatars().size()) + columns() - 1) /
                         columns()};
    const float scrollbarExtra {totalRows > visibleRows() ? 18.0f * s : 0.0f};

    setSize(std::round(gridWidth + padding * 2.0f + scrollbarExtra),
            std::round(titleHeight + padding + gridHeight + padding));
    mBackground.fitTo(mSize);
    setPosition(std::round((renderer->getScreenWidth() - mSize.x) / 2.0f),
                std::round((renderer->getScreenHeight() * 0.94f - mSize.y) / 2.0f));

    mTitleDividerY = std::round(titleHeight);
    mGridLeft = padding;
    mGridTop = std::round(titleHeight + padding);

    mHeading = std::make_shared<TextComponent>(
        _("CHOOSE AN AVATAR"), Font::get(FONT_SIZE_LARGE), mMenuColorTitle, ALIGN_CENTER,
        ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f},
        glm::vec2 {mSize.x, titleHeight});
    addChild(mHeading.get());

    const std::vector<ProfileAvatars::AvatarEntry>& avatars {mManifest.avatars()};
    for (std::size_t index {0}; index < avatars.size(); ++index) {
        std::shared_ptr<ImageComponent> tile {std::make_shared<ImageComponent>()};
        tile->setImage(mManifest.pathFor(avatars[index]));
        tile->setResize(mTileSize, mTileSize);
        addChild(tile.get());
        mTiles.push_back(tile);
        if (avatars[index].id == mSelectedId)
            mFocus = static_cast<int>(index);
    }
    ensureFocusVisible();
    refreshFocus();
}

float GuiAvatarPicker::scale() const
{
    return Renderer::getInstance()->getScreenHeight() / 720.0f;
}

int GuiAvatarPicker::columns() const
{
    return 4;
}

int GuiAvatarPicker::visibleRows() const
{
    return 4;
}

glm::vec2 GuiAvatarPicker::tilePosition(const int index) const
{
    const int column {index % columns()};
    const int row {index / columns() - mScrollRow};
    return {mGridLeft + column * (mTileSize + mTileGap),
            mGridTop + row * (mTileSize + mTileGap)};
}

void GuiAvatarPicker::ensureFocusVisible()
{
    const int row {mFocus / columns()};
    if (row < mScrollRow)
        mScrollRow = row;
    else if (row >= mScrollRow + visibleRows())
        mScrollRow = row - visibleRows() + 1;
    mScrollRow = std::max(0, mScrollRow);
}

void GuiAvatarPicker::refreshFocus()
{
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const int row {static_cast<int>(index) / columns()};
        const bool visible {row >= mScrollRow && row < mScrollRow + visibleRows()};
        mTiles[index]->setVisible(visible);
        if (!visible)
            continue;
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        mTiles[index]->setPosition(position.x, position.y);
        mTiles[index]->setOpacity(static_cast<int>(index) == mFocus ? 1.0f : 0.72f);
    }
}

bool GuiAvatarPicker::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return false;

    const int count {static_cast<int>(mTiles.size())};
    if (count == 0)
        return false;

    if (config->isMappedTo("b", input)) {
        std::function<void()> back {mOnBack};
        delete this;
        if (back)
            back();
        return true;
    }
    if (config->isMappedTo("a", input)) {
        const std::string id {mManifest.avatars()[static_cast<std::size_t>(mFocus)].id};
        std::function<void(const std::string&)> chosen {mOnChosen};
        delete this;
        if (chosen)
            chosen(id);
        return true;
    }
    if (config->isMappedLike("left", input)) {
        if (mFocus % columns() > 0)
            --mFocus;
    }
    else if (config->isMappedLike("right", input)) {
        if (mFocus % columns() < columns() - 1 && mFocus + 1 < count)
            ++mFocus;
    }
    else if (config->isMappedLike("up", input)) {
        if (mFocus >= columns())
            mFocus -= columns();
    }
    else if (config->isMappedLike("down", input)) {
        if (mFocus + columns() < count)
            mFocus += columns();
    }
    else if (config->isMappedTo("pageup", input)) {
        mFocus = std::max(0, mFocus - columns() * visibleRows());
    }
    else if (config->isMappedTo("pagedown", input)) {
        mFocus = std::min(count - 1, mFocus + columns() * visibleRows());
    }
    else {
        return false;
    }
    ensureFocusVisible();
    refreshFocus();
    return true;
}

std::vector<HelpPrompt> GuiAvatarPicker::getHelpPrompts()
{
    return {HelpPrompt("up/down/left/right", _("Choose")), HelpPrompt("a", _("Select")),
            HelpPrompt("b", _("Back"))};
}

std::string GuiAvatarPicker::sceneState() const
{
    return "avatar-picker focus=" + std::to_string(mFocus) + " selected=" +
           (mSelectedId.empty() ? "-" : mSelectedId);
}

void GuiAvatarPicker::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float border {std::max(1.0f, renderer->getScreenResolutionModifier())};
    const float focusRing {std::max(3.0f, std::round(3.0f * scale()))};

    mBackground.render(trans);
    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, mTitleDividerY, mSize.x, border, mMenuColorSeparators,
                       mMenuColorSeparators);

    if (mFocus >= 0 && static_cast<std::size_t>(mFocus) < mTiles.size() &&
        mTiles[static_cast<std::size_t>(mFocus)]->isVisible()) {
        const glm::vec2 pos {tilePosition(mFocus)};
        renderer->drawRect(pos.x - focusRing, pos.y - focusRing, mTileSize + focusRing * 2.0f,
                           mTileSize + focusRing * 2.0f, mMenuColorPopupText,
                           mMenuColorPopupText);
    }

    renderChildren(trans);

    const int totalRows {(static_cast<int>(mTiles.size()) + columns() - 1) / columns()};
    if (totalRows > visibleRows()) {
        const float s {scale()};
        const float trackX {mSize.x - 18.0f * s};
        const float gridHeight {visibleRows() * mTileSize + (visibleRows() - 1) * mTileGap};
        renderer->setMatrix(trans);
        renderer->drawRect(trackX, mGridTop, 4.0f * s, gridHeight, mMenuColorSeparators,
                           mMenuColorSeparators);
        const float thumbHeight {gridHeight * visibleRows() / totalRows};
        const float thumbTop {mGridTop + (gridHeight - thumbHeight) * mScrollRow /
                                             std::max(1, totalRows - visibleRows())};
        renderer->drawRect(trackX, thumbTop, 4.0f * s, thumbHeight, mMenuColorScrollIndicators,
                           mMenuColorScrollIndicators);
    }
}
