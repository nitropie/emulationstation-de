//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiAvatarPicker.cpp
//

#include "guis/GuiAvatarPicker.h"

#include "Window.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr unsigned int sCanvasColor {0x373737FF};
    constexpr unsigned int sTextColor {0xFAFAFAFF};
    constexpr unsigned int sDimTextColor {0xA8A8AEFF};
    constexpr unsigned int sBorderColor {0xFAFAFAFF};
    constexpr unsigned int sTrackColor {0x4A4A50FF};
    constexpr unsigned int sThumbColor {0xA8A8AEFF};
} // namespace

GuiAvatarPicker::GuiAvatarPicker(ProfileAvatars::Manifest manifest,
                                 std::string selectedId,
                                 std::function<void(const std::string&)> onChosen,
                                 std::function<void()> onBack)
    : mManifest {std::move(manifest)}
    , mSelectedId {std::move(selectedId)}
    , mOnChosen {std::move(onChosen)}
    , mOnBack {std::move(onBack)}
{
    mWidth = Renderer::getInstance()->getScreenWidth();
    mHeight = Renderer::getInstance()->getScreenHeight();
    setPosition(0.0f, 0.0f);
    setSize(mWidth, mHeight);

    const float s {scale()};
    mHeading = std::make_shared<TextComponent>(_("CHOOSE AN AVATAR"), Font::get(FONT_SIZE_LARGE),
                                               sTextColor, ALIGN_CENTER, ALIGN_CENTER,
                                               glm::ivec2 {0, 0},
                                               glm::vec3 {0.0f, 96.0f * s, 0.0f},
                                               glm::vec2 {mWidth, 40.0f * s});
    addChild(mHeading.get());

    const std::vector<ProfileAvatars::AvatarEntry>& avatars {mManifest.avatars()};
    for (std::size_t index {0}; index < avatars.size(); ++index) {
        std::shared_ptr<ImageComponent> tile {std::make_shared<ImageComponent>()};
        tile->setImage(mManifest.pathFor(avatars[index]));
        tile->setResize(104.0f * s, 104.0f * s);
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        tile->setPosition(position.x, position.y);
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
    return mHeight / 720.0f;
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
    const float s {scale()};
    const int column {index % columns()};
    const int row {index / columns() - mScrollRow};
    return {390.0f * s + column * 122.0f * s, 157.0f * s + row * 122.0f * s};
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
    const std::vector<ProfileAvatars::AvatarEntry>& avatars {mManifest.avatars()};
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        mTiles[index]->setPosition(position.x, position.y);
        const bool focused {static_cast<int>(index) == mFocus};
        mTiles[index]->setOpacity(focused ? 1.0f : 0.75f);
    }
    (void)avatars;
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
    const float s {scale()};
    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, 0.0f, mWidth, mHeight, sCanvasColor, sCanvasColor);

    GuiComponent::render(trans);

    // Thin focus border around the selected tile.
    if (mFocus >= 0 && mFocus < static_cast<int>(mTiles.size())) {
        const glm::vec2 position {tilePosition(mFocus)};
        const float size {104.0f * s};
        const float border {std::max(1.0f, 1.0f * s)};
        renderer->setMatrix(trans);
        renderer->drawRect(position.x - border, position.y - border, size + border * 2.0f, border,
                           sBorderColor, sBorderColor);
        renderer->drawRect(position.x - border, position.y + size, size + border * 2.0f, border,
                           sBorderColor, sBorderColor);
        renderer->drawRect(position.x - border, position.y, border, size, sBorderColor,
                           sBorderColor);
        renderer->drawRect(position.x + size, position.y, border, size, sBorderColor,
                           sBorderColor);
    }

    // The same solid black native help bar as the chooser and Welcome.
    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, mHeight - 44.0f * s, mWidth, 44.0f * s, 0x000000FF, 0x000000FF);
    Window::getInstance()->renderHelpPromptsEarly();

    // Scrollbar track and thumb.
    const int totalRows {(static_cast<int>(mTiles.size()) + columns() - 1) / columns()};
    if (totalRows > visibleRows()) {
        const float trackX {884.0f * s};
        const float top {160.0f * s};
        const float height {460.0f * s};
        renderer->drawRect(trackX, top, 4.0f * s, height, sTrackColor, sTrackColor);
        const float thumbHeight {height * visibleRows() / totalRows};
        const float thumbTop {top + (height - thumbHeight) * mScrollRow /
                                       std::max(1, totalRows - visibleRows())};
        renderer->drawRect(trackX, thumbTop, 6.0f * s, thumbHeight, sThumbColor, sThumbColor);
    }
}
