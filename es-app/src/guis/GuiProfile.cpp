//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfile.cpp
//
//  The PROFILE main-menu screen.
//

#include "guis/GuiProfile.h"

#include "guis/GuiHistory.h"

#include "Window.h"
#include "Settings.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/ProfileLayout.h"
#include "profiles/ProfileMode.h"
#include "profiles/SessionAction.h"
#include "renderers/Renderer.h"

namespace
{
    constexpr int sColumns {4};
    constexpr float sTileSize {76.0f};
    constexpr float sGap {14.0f};
    constexpr float sGridTop {144.0f};
    constexpr unsigned int sBackgroundColor {0x14141EFF};
    constexpr unsigned int sTileColor {0x2A2A38FF};
    constexpr unsigned int sHighlightColor {0xF2C14EFF};
    constexpr unsigned int sTextColor {0xF5F5F5FF};
    constexpr unsigned int sDimTextColor {0x9A9AA8FF};
    constexpr unsigned int sErrorColor {0xFF8A80FF};
} // namespace

GuiProfile::GuiProfile()
{
    mWidth = Renderer::getInstance()->getScreenWidth();
    mHeight = Renderer::getInstance()->getScreenHeight();
    setPosition(0.0f, 0.0f);
    setSize(mWidth, mHeight);

    mReadOnly = !ProfileMode::isResolved();

    const float s {scale()};

    mTitle = std::make_shared<TextComponent>(
        _("PROFILE"), Font::get(FONT_SIZE_LARGE), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 24.0f * s, 0.0f}, glm::vec2 {mWidth, 48.0f * s});
    addChild(mTitle.get());

    const glm::vec2 namePosition {nameRowPosition()};
    const glm::vec2 nameSize {nameRowSize()};
    mName = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {namePosition.x, namePosition.y, 0.0f}, nameSize);
    addChild(mName.get());

    mAvatarLabel = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f}, glm::vec2 {mWidth, 32.0f * s});
    addChild(mAvatarLabel.get());

    mMessage = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f}, glm::vec2 {mWidth, 32.0f * s});
    addChild(mMessage.get());

    mHint = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0},
        glm::vec3 {0.0f, ProfileLayout::sHintTop * s, 0.0f},
        glm::vec2 {mWidth, ProfileLayout::sHintHeight * s});
    addChild(mHint.get());

    // The avatar tiles come first: the rows below the grid are positioned from the tile count,
    // and the history row has to render above the tiles rather than behind them. The row is
    // the last focusable item, so navigation is unchanged.
    rebuild();

    if (GuiHistory::visible()) {
        mHistoryRow = std::make_shared<TextComponent>(
            _("CONFIGURATION HISTORY"), Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER,
            ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f},
            glm::vec2 {1.0f, 1.0f});
        addChild(mHistoryRow.get());
        layoutRows();
    }

    refresh();

    if (mReadOnly)
        setMessage(ProfileMode::error().empty() ? _("PROFILE IS NOT USABLE")
                                                : ProfileMode::error(),
                   true);
}

float GuiProfile::scale() const
{
    return mHeight / 720.0f;
}

float GuiProfile::tileSize() const
{
    return sTileSize * scale();
}

float GuiProfile::tileGap() const
{
    return sGap * scale();
}

float GuiProfile::gridTop() const
{
    return sGridTop * scale();
}

glm::vec2 GuiProfile::nameRowSize() const
{
    const float s {scale()};
    return {std::min(600.0f * s, mWidth * 0.85f), 44.0f * s};
}

glm::vec2 GuiProfile::nameRowPosition() const
{
    const glm::vec2 size {nameRowSize()};
    return {(mWidth - size.x) / 2.0f, 84.0f * scale()};
}

glm::vec2 GuiProfile::tilePosition(const int index) const
{
    const int column {index % sColumns};
    const int row {index / sColumns};
    const float size {tileSize()};
    const float gap {tileGap()};
    const float gridWidth {sColumns * size + (sColumns - 1) * gap};
    const float x {(mWidth - gridWidth) / 2.0f + column * (size + gap)};
    const float y {gridTop() + row * (size + gap)};
    return {x, y};
}

glm::vec2 GuiProfile::historyRowSize() const
{
    const float s {scale()};
    return {std::min(600.0f * s, mWidth * 0.85f), ProfileLayout::sHistoryHeight * s};
}

float GuiProfile::gridBottom() const
{
    return ProfileLayout::gridBottom(avatarCount(), sColumns, gridTop(), tileSize(), tileGap());
}

ProfileLayout::Rows GuiProfile::rowLayout() const
{
    return ProfileLayout::rows(avatarCount(), sColumns, gridTop(), tileSize(), tileGap(), scale(),
                               mHistoryRow != nullptr);
}

void GuiProfile::layoutRows()
{
    const ProfileLayout::Rows layout {rowLayout()};

    mAvatarLabel->setPosition(0.0f, layout.avatarLabelTop);
    mAvatarLabel->setSize(mWidth, layout.avatarLabelHeight);

    if (mHistoryRow != nullptr) {
        const glm::vec2 size {historyRowSize()};
        mHistoryRow->setPosition((mWidth - size.x) / 2.0f, layout.historyTop);
        mHistoryRow->setSize(size);
    }

    mMessage->setPosition(0.0f, layout.messageTop);
    mMessage->setSize(mWidth, layout.messageHeight);

    mHint->setPosition(0.0f, layout.hintTop);
    mHint->setSize(mWidth, layout.hintHeight);
}

glm::vec2 GuiProfile::historyRowPosition() const
{
    const glm::vec2 size {historyRowSize()};
    return {(mWidth - size.x) / 2.0f, rowLayout().historyTop};
}

int GuiProfile::historyFocus() const
{
    return mHistoryRow == nullptr ? -1 : avatarCount() + 1;
}

int GuiProfile::avatarCount() const
{
    return static_cast<int>(mAvatarIds.size());
}

void GuiProfile::rebuild()
{
    for (const std::shared_ptr<ImageComponent>& tile : mTiles) {
        removeChild(tile.get());
    }
    mTiles.clear();
    mAvatarIds.clear();

    ProfileAvatars::Manifest* manifest {ProfileMode::manifest()};
    if (manifest == nullptr) {
        layoutRows();
        return;
    }

    const float size {tileSize()};
    for (const ProfileAvatars::AvatarEntry& entry : manifest->avatars()) {
        const glm::vec2 position {tilePosition(static_cast<int>(mTiles.size()))};
        std::shared_ptr<ImageComponent> tile {std::make_shared<ImageComponent>()};
        tile->setPosition(position.x, position.y);
        tile->setResize(size, size);
        tile->setImage(manifest->pathFor(entry));
        addChild(tile.get());
        mTiles.push_back(tile);
        mAvatarIds.push_back(entry.id);
    }

    layoutRows();
}

void GuiProfile::refresh()
{
    ProfileMetadata* metadata {ProfileMode::metadata()};
    ProfileAvatars::Manifest* manifest {ProfileMode::manifest()};

    if (metadata != nullptr) {
        mName->setText(std::string {_("NAME")} + "   " + metadata->displayName());
    }
    else {
        mName->setText(std::string {_("NAME")} + "   -");
    }

    if (metadata != nullptr && manifest != nullptr) {
        const ProfileAvatars::AvatarEntry& displayed {manifest->displayFor(metadata->avatarId())};
        mAvatarLabel->setText(displayed.label);
        for (std::size_t index {0}; index < mAvatarIds.size(); ++index) {
            const bool selected {mAvatarIds[index] == displayed.id};
            mTiles[index]->setOpacity(selected ? 1.0f : 0.65f);
        }
    }
    else {
        mAvatarLabel->setText("");
    }

    if (!mReadOnly) {
        mHint->setText(_("A: EDIT NAME OR PICK AVATAR     B: BACK"));
    }
    else {
        mHint->setText(_("READ ONLY"));
    }
}

void GuiProfile::setMessage(const std::string& text, const bool isError)
{
    mMessage->setColor(isError ? sErrorColor : sDimTextColor);
    mMessage->setText(text);
}

void GuiProfile::openNameEditor()
{
    ProfileMetadata* metadata {ProfileMode::metadata()};
    if (mReadOnly || metadata == nullptr)
        return;

    auto ok = [this](const std::string& value) { applyName(value); };
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(
            0.0f, _("PROFILE NAME"), metadata->displayName(), ok, false));
    else
        mWindow->pushGui(
            new GuiTextEditPopup(_("PROFILE NAME"), metadata->displayName(), ok, false));
}

void GuiProfile::applyName(const std::string& value)
{
    // In a supervised session the users row, the catalog and the metadata seed
    // belong to the supervisor. The screen submits the change and never writes
    // profile_meta locally, so a refusal leaves the committed projection intact.
    if (SessionAction::isAvailable()) {
        SessionAction::Request request;
        request.kind = SessionAction::Kind::UpdateProfile;
        request.displayName = value;
        std::string error;
        if (!SessionAction::publish(request, error))
            setMessage(error, true);
        return;
    }

    ProfileMetadata* metadata {ProfileMode::metadata()};
    if (metadata == nullptr)
        return;

    std::string error;
    if (!metadata->setDisplayName(value, error)) {
        setMessage(error, true);
        return;
    }

    if (!ProfileMode::save(error)) {
        setMessage(error, true);
        // Keep the screen consistent with the file after a failed write.
        ProfileMode::reloadMetadata();
        refresh();
        return;
    }

    refresh();
    setMessage(_("SAVED"), false);
}

void GuiProfile::selectAvatar(const int index)
{
    ProfileAvatars::Manifest* manifest {ProfileMode::manifest()};
    if (mReadOnly || manifest == nullptr || index < 0 || index >= avatarCount())
        return;

    if (SessionAction::isAvailable()) {
        SessionAction::Request request;
        request.kind = SessionAction::Kind::UpdateProfile;
        request.avatar = mAvatarIds[static_cast<std::size_t>(index)];
        std::string error;
        if (!SessionAction::publish(request, error))
            setMessage(error, true);
        return;
    }

    ProfileMetadata* metadata {ProfileMode::metadata()};
    if (metadata == nullptr)
        return;

    std::string error;
    if (!metadata->setAvatar(mAvatarIds[index], error)) {
        setMessage(error, true);
        return;
    }

    if (!ProfileMode::save(error)) {
        setMessage(error, true);
        ProfileMode::reloadMetadata();
        refresh();
        return;
    }

    refresh();
    setMessage(_("SAVED"), false);
}

bool GuiProfile::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return false;

    if (config->isMappedTo("b", input)) {
        delete this;
        return true;
    }

    if (mReadOnly)
        return true;

    const int count {avatarCount()};

    if (config->isMappedTo("up", input)) {
        if (mFocus == historyFocus())
            mFocus = count > 0 ? (count - 1) / sColumns * sColumns + 1 : 0;
        else if (mFocus > 0 && mFocus <= sColumns)
            mFocus = 0;
        else if (mFocus > sColumns)
            mFocus -= sColumns;
    }
    else if (config->isMappedTo("down", input)) {
        if (mFocus == 0)
            mFocus = count > 0 ? 1 : 0;
        else if (mFocus + sColumns <= count)
            mFocus += sColumns;
        else if (mFocus <= count && historyFocus() > 0)
            mFocus = historyFocus();
    }
    else if (config->isMappedTo("left", input)) {
        if (mFocus > 1)
            mFocus -= 1;
    }
    else if (config->isMappedTo("right", input)) {
        if (mFocus >= 1 && mFocus < count)
            mFocus += 1;
    }
    else if (config->isMappedTo("a", input)) {
        if (mFocus == 0)
            openNameEditor();
        else if (mFocus == historyFocus())
            mWindow->pushGui(new GuiConfigurationHistory());
        else
            selectAvatar(mFocus - 1);
    }
    else {
        return false;
    }

    return true;
}

void GuiProfile::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float border {std::max(1.0f, std::round(3.0f * scale()))};

    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, 0.0f, mWidth, mHeight, sBackgroundColor, sBackgroundColor);

    // Name row.
    const glm::vec2 namePosition {nameRowPosition()};
    const glm::vec2 nameSize {nameRowSize()};
    renderer->drawRect(namePosition.x, namePosition.y, nameSize.x, nameSize.y, 0x22222EFF,
                       0x22222EFF);
    if (mFocus == 0 && !mReadOnly) {
        renderer->drawRect(namePosition.x, namePosition.y, nameSize.x, border, sHighlightColor,
                           sHighlightColor);
        renderer->drawRect(namePosition.x, namePosition.y + nameSize.y - border, nameSize.x,
                           border, sHighlightColor, sHighlightColor);
    }

    // Avatar tiles: a placeholder behind every image, then children, then the focus border.
    const float size {tileSize()};
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        renderer->drawRect(position.x, position.y, size, size, sTileColor, sTileColor);
    }

    // The history backdrop and its focus border belong below the text: drawing them after
    // GuiComponent::render() would paint over the label whenever the row is selected.
    if (mHistoryRow != nullptr) {
        const glm::vec2 position {historyRowPosition()};
        const glm::vec2 size {historyRowSize()};
        renderer->drawRect(position.x, position.y, size.x, size.y, 0x22222EFF, 0x22222EFF);
        if (mFocus == historyFocus() && !mReadOnly) {
            renderer->drawRect(position.x, position.y, size.x, border, sHighlightColor,
                               sHighlightColor);
            renderer->drawRect(position.x, position.y + size.y - border, size.x, border,
                               sHighlightColor, sHighlightColor);
        }
    }

    GuiComponent::render(trans);

    if (mFocus >= 1 && mFocus <= static_cast<int>(mTiles.size()) && !mReadOnly) {
        const glm::vec2 position {tilePosition(mFocus - 1)};
        renderer->setMatrix(trans);
        renderer->drawRect(position.x - border, position.y - border, size + 2.0f * border, border,
                           sHighlightColor, sHighlightColor);
        renderer->drawRect(position.x - border, position.y + size, size + 2.0f * border, border,
                           sHighlightColor, sHighlightColor);
        renderer->drawRect(position.x - border, position.y, border, size, sHighlightColor,
                           sHighlightColor);
        renderer->drawRect(position.x + size, position.y, border, size, sHighlightColor,
                           sHighlightColor);
    }
}

std::string GuiProfile::sceneState() const
{
    // Only the native UI test driver reads this. It exposes the layout rule that a capture
    // cannot assert: the history row has to sit below the last avatar tile, and the row is
    // selected only at its own focus index.
    const float bottom {gridBottom()};
    const float historyTop {historyRowPosition().y};
    const bool below {historyTop > bottom};

    return "profile avatars=" + std::to_string(avatarCount()) + " gridBottom=" +
           std::to_string(static_cast<int>(bottom)) + " historyTop=" +
           std::to_string(static_cast<int>(historyTop)) + " focus=" +
           std::to_string(mFocus) + " historyFocus=" + std::to_string(historyFocus()) +
           " historyBelowAvatars=" + (below ? "true" : "false") + " historySelected=" +
           (mFocus == historyFocus() ? "true" : "false");
}

std::vector<HelpPrompt> GuiProfile::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    if (mReadOnly) {
        prompts.emplace_back("b", _("back"));
        return prompts;
    }

    prompts.emplace_back("a", _("select"));
    prompts.emplace_back("b", _("back"));
    return prompts;
}
