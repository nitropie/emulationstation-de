//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileChooser.cpp
//
//  The boot chooser screen.
//

#include "guis/GuiProfileChooser.h"

#include "Window.h"
#include "guis/GuiMsgBox.h"
#include "profiles/ProfileSwitch.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
    constexpr float sTileSize {96.0f};
    constexpr float sGap {24.0f};
    constexpr float sNameHeight {26.0f};
    constexpr float sGridTop {196.0f};
    constexpr unsigned int sBackgroundColor {0x14141EFF};
    constexpr unsigned int sTileColor {0x2A2A38FF};
    constexpr unsigned int sHighlightColor {0xF2C14EFF};
    constexpr unsigned int sTextColor {0xF5F5F5FF};
    constexpr unsigned int sDimTextColor {0x9A9AA8FF};
    constexpr unsigned int sErrorColor {0xFF8A80FF};

    std::string entryName(const ProfileChooser::Entry& entry)
    {
        return entry.resolved ? entry.displayName : _(ProfileChooser::PLACEHOLDER_NAME);
    }

    // The supervisor's message is English diagnostics. Never render control characters, and cap
    // the line at 160 characters of text plus an ellipsis, backing off UTF-8 continuation bytes.
    std::string noticeDetailText(const std::string& message)
    {
        std::string clean;
        for (const unsigned char character : message) {
            if (character < 0x20 || character == 0x7f)
                continue;
            clean.push_back(static_cast<char>(character));
        }
        if (clean.size() <= 160)
            return clean;
        std::size_t cut {160};
        while (cut > 0 && (static_cast<unsigned char>(clean[cut]) & 0xC0) == 0x80)
            --cut;
        return clean.substr(0, cut) + "...";
    }
} // namespace

GuiProfileChooser::GuiProfileChooser(ProfileChooser::Model model)
    : mModel {std::move(model)}
    , mController {ProfileChooser::Controller::fromModel(mModel)}
{
    mWidth = Renderer::getInstance()->getScreenWidth();
    mHeight = Renderer::getInstance()->getScreenHeight();
    setPosition(0.0f, 0.0f);
    setSize(mWidth, mHeight);

    const float s {scale()};

    mTitle = std::make_shared<TextComponent>(
        _("SELECT PROFILE"), Font::get(FONT_SIZE_LARGE), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 48.0f * s, 0.0f}, glm::vec2 {mWidth, 56.0f * s});
    addChild(mTitle.get());

    const float messageWidth {mWidth * 0.8f};
    mMessage = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sErrorColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {(mWidth - messageWidth) / 2.0f, 330.0f * s, 0.0f},
        glm::vec2 {messageWidth, 120.0f * s});
    addChild(mMessage.get());

    const float detailWidth {mWidth * 0.9f};
    mNoticeDetail = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {(mWidth - detailWidth) / 2.0f, 150.0f * s, 0.0f},
        glm::vec2 {detailWidth, 24.0f * s});
    addChild(mNoticeDetail.get());

    mHint = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 664.0f * s, 0.0f}, glm::vec2 {mWidth, 28.0f * s});
    addChild(mHint.get());

    if (!mModel.isUsable()) {
        // A broken catalog is not fixed by a restart, and the supervisor's retry would only
        // flicker the display. Stay here with the reason; there is nothing to select.
        mMessage->setText(std::string {_("THE PROFILE CHOOSER IS NOT USABLE")} + "\n" +
                          mModel.error());
        return;
    }

    buildTiles();
    refreshFocus();
    mHint->setText(_("A: SELECT PROFILE"));
    if (mModel.notice().present)
        showNotice();
}

void GuiProfileChooser::showNotice()
{
    const float s {scale()};
    const float width {mWidth * 0.9f};
    mMessage->setPosition((mWidth - width) / 2.0f, 110.0f * s);
    mMessage->setSize(width, 34.0f * s);
    mMessage->setColor(sErrorColor);
    mMessage->setText(noticeHeadline());
    mNoticeDetail->setText(noticeDetailText(mModel.notice().message));
}

std::string GuiProfileChooser::noticeHeadline() const
{
    const ProfileChooser::Notice& notice {mModel.notice()};
    if (notice.kind == "start-failed") {
        std::string headline {_("THE PROFILE COULD NOT BE STARTED")};
        if (!notice.profileId.empty()) {
            for (const ProfileChooser::Entry& entry : mModel.entries()) {
                if (entry.id == notice.profileId) {
                    headline += ": " + entryName(entry);
                    break;
                }
            }
        }
        return headline;
    }
    if (notice.kind == "switch-aborted") {
        return _("THE PROFILE SWITCH WAS CANCELLED BECAUSE ANOTHER PROCESS IS STILL RUNNING");
    }
    if (notice.kind == "switch-interrupted")
        return _("THE LAST PROFILE SWITCH WAS INTERRUPTED");
    if (notice.kind == "last-profile-unknown")
        return _("THE LAST PROFILE IS NO LONGER AVAILABLE");
    if (notice.kind == "session-recovered")
        return _("THE SESSION WAS RESTARTED");
    return _("THE PROFILE COULD NOT BE STARTED");
}

float GuiProfileChooser::scale() const
{
    return mHeight / 720.0f;
}

float GuiProfileChooser::tileSize() const
{
    return sTileSize * scale();
}

float GuiProfileChooser::tileGap() const
{
    return sGap * scale();
}

float GuiProfileChooser::nameHeight() const
{
    return sNameHeight * scale();
}

float GuiProfileChooser::gridTop() const
{
    return sGridTop * scale();
}

glm::vec2 GuiProfileChooser::tilePosition(const int index) const
{
    const int column {index % ProfileChooser::Controller::COLUMNS};
    const int row {index / ProfileChooser::Controller::COLUMNS};
    const float size {tileSize()};
    const float gap {tileGap()};
    const float gridWidth {ProfileChooser::Controller::COLUMNS * size +
                           (ProfileChooser::Controller::COLUMNS - 1) * gap};
    return {(mWidth - gridWidth) / 2.0f + column * (size + gap),
            gridTop() + row * (size + nameHeight() + gap)};
}

glm::vec2 GuiProfileChooser::namePosition(const int index) const
{
    const glm::vec2 position {tilePosition(index)};
    return {position.x, position.y + tileSize() + 4.0f * scale()};
}

void GuiProfileChooser::buildTiles()
{
    const float size {tileSize()};
    for (std::size_t index {0}; index < mModel.entries().size(); ++index) {
        const ProfileChooser::Entry& entry {mModel.entries()[index]};
        const int position {static_cast<int>(index)};

        std::shared_ptr<ImageComponent> tile {std::make_shared<ImageComponent>()};
        const glm::vec2 tilePosition {this->tilePosition(position)};
        tile->setPosition(tilePosition.x, tilePosition.y);
        tile->setResize(size, size);
        tile->setImage(entry.avatarImagePath);
        addChild(tile.get());
        mTiles.push_back(tile);

        std::shared_ptr<TextComponent> name {std::make_shared<TextComponent>(
            entryName(entry), Font::get(FONT_SIZE_SMALL), sTextColor, ALIGN_CENTER,
            ALIGN_CENTER, glm::ivec2 {0, 0},
            glm::vec3 {namePosition(position).x, namePosition(position).y, 0.0f},
            glm::vec2 {size, nameHeight()})};
        addChild(name.get());
        mNames.push_back(name);
    }
}

void GuiProfileChooser::refreshFocus()
{
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const bool focused {static_cast<int>(index) == mController.focus()};
        mTiles[index]->setOpacity(focused ? 1.0f : 0.55f);
        mNames[index]->setColor(focused ? sHighlightColor : sDimTextColor);
    }
}

void GuiProfileChooser::select(const int index)
{
    if (mSelectionSent || index < 0 || index >= static_cast<int>(mModel.entries().size()))
        return;

    std::string error;
    if (ProfileSwitch::requestSelection(mModel.entries()[index].id, error)) {
        // The quit event is already queued; ignore everything until the loop ends.
        mSelectionSent = true;
        mHint->setText(_("STARTING PROFILE"));
        return;
    }

    // The selection was refused (unusable environment, unknown target, unwritable request).
    // Stay on the chooser and let the user pick again.
    mController.releaseAfterFailure();
    mWindow->pushGui(new GuiMsgBox(error));
}

bool GuiProfileChooser::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return false;

    ProfileChooser::Controller::Action action;
    if (config->isMappedTo("left", input))
        action = ProfileChooser::Controller::Action::Left;
    else if (config->isMappedTo("right", input))
        action = ProfileChooser::Controller::Action::Right;
    else if (config->isMappedTo("up", input))
        action = ProfileChooser::Controller::Action::Up;
    else if (config->isMappedTo("down", input))
        action = ProfileChooser::Controller::Action::Down;
    else if (config->isMappedTo("a", input))
        action = ProfileChooser::Controller::Action::Accept;
    else if (config->isMappedTo("b", input))
        action = ProfileChooser::Controller::Action::Cancel;
    else if (config->isMappedTo("start", input))
        action = ProfileChooser::Controller::Action::Start;
    else if (config->isMappedTo("select", input) || config->isMappedTo("back", input))
        action = ProfileChooser::Controller::Action::Select;
    else
        return false;

    const ProfileChooser::Controller::Result result {mController.handle(action)};
    if (result.handled)
        refreshFocus();
    if (result.activated >= 0)
        select(result.activated);
    return true;
}

std::vector<HelpPrompt> GuiProfileChooser::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    if (!mModel.isUsable())
        return prompts;
    // No back prompt: the chooser must always end with a selection.
    prompts.emplace_back("a", _("select"));
    return prompts;
}

std::string GuiProfileChooser::sceneState() const
{
    std::string state {"chooser focus=" + std::to_string(mController.focus()) + " entries="};
    for (std::size_t index {0}; index < mModel.entries().size(); ++index) {
        if (index > 0)
            state += "|";
        state += entryName(mModel.entries()[index]);
    }
    return state;
}

void GuiProfileChooser::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float border {std::max(1.0f, std::round(3.0f * scale()))};

    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, 0.0f, mWidth, mHeight, sBackgroundColor, sBackgroundColor);

    if (!mModel.isUsable()) {
        GuiComponent::render(trans);
        return;
    }

    // Tiles in catalog order, four per row.
    const float size {tileSize()};
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        renderer->drawRect(position.x, position.y, size, size, sTileColor, sTileColor);
    }

    GuiComponent::render(trans);

    // Focus border around the avatar and its name.
    const int focus {mController.focus()};
    if (focus >= 0) {
        const glm::vec2 position {tilePosition(focus)};
        const float height {size + nameHeight() + 8.0f * scale()};
        renderer->setMatrix(trans);
        renderer->drawRect(position.x - border, position.y - border, size + 2.0f * border, border,
                           sHighlightColor, sHighlightColor);
        renderer->drawRect(position.x - border, position.y + height, size + 2.0f * border, border,
                           sHighlightColor, sHighlightColor);
        renderer->drawRect(position.x - border, position.y, border, height, sHighlightColor,
                           sHighlightColor);
        renderer->drawRect(position.x + size, position.y, border, height, sHighlightColor,
                           sHighlightColor);
    }
}
