//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileChooser.cpp
//
//  The Linear-style boot chooser carousel.
//

#include "guis/GuiProfileChooser.h"

#include "SystemStatus.h"
#include "UiTestDriver.h"
#include "Window.h"
#include "guis/GuiChooserSystemMenu.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiOnboarding.h"
#include "guis/GuiPasscodePrompt.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"
#include "utils/TimeUtil.h"
#include "views/ViewController.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
    constexpr unsigned int sCanvasColor {0x373737FF};
    constexpr float sFocusedSize {252.0f};
    constexpr float sSideSize {108.0f};
    constexpr float sFocusedTop {180.0f};
    constexpr float sSideTop {292.0f};
    constexpr float sFocusedHalfGap {324.0f};
    constexpr float sSidePitch {184.0f};
    constexpr float sLineTop {258.0f};
    constexpr float sLineBottom {452.0f};
    constexpr float sLineGapLeft {415.0f};
    constexpr float sLineGapRight {865.0f};
    constexpr float sNameFocusedTop {458.0f};
    constexpr float sNameSideTop {410.0f};
    constexpr unsigned int sTileColor {0x2E2E32FF};
    constexpr unsigned int sTileFocusedFill {0x3E3E44FF};
    constexpr unsigned int sBorderColor {0x8A8A90FF};
    constexpr unsigned int sFrameLineColor {0x9A9AA0FF};
    constexpr unsigned int sTextColor {0xFAFAFAFF};
    constexpr unsigned int sDimTextColor {0xA8A8AEFF};

    std::string entryName(const ProfileChooser::Entry& entry)
    {
        return entry.resolved ? entry.displayName : _(ProfileChooser::PLACEHOLDER_NAME);
    }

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
{
    mWidth = Renderer::getInstance()->getScreenWidth();
    mHeight = Renderer::getInstance()->getScreenHeight();
    setPosition(0.0f, 0.0f);
    setSize(mWidth, mHeight);

    const float s {scale()};

    mMessage = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_MEDIUM), mMenuColorRed,
                                               ALIGN_CENTER, ALIGN_CENTER, glm::ivec2 {0, 0},
                                               glm::vec3 {mWidth * 0.1f, 96.0f * s, 0.0f},
                                               glm::vec2 {mWidth * 0.8f, 60.0f * s});
    addChild(mMessage.get());

    mNoticeDetail = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {mWidth * 0.05f, 64.0f * s, 0.0f},
        glm::vec2 {mWidth * 0.9f, 24.0f * s});
    addChild(mNoticeDetail.get());

    mAdminBadge = std::make_shared<TextComponent>(
        std::string {_("ADMIN")} + "  " + ViewController::SHIELD_CHAR, Font::get(FONT_SIZE_SMALL),
        sTextColor,
        ALIGN_CENTER, ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {0.0f, 508.0f * s, 0.0f},
        glm::vec2 {108.0f * s, 26.0f * s});
    addChild(mAdminBadge.get());

    mClock = std::make_shared<TextComponent>(
        UiTest::isActive() ?
            std::string {"00:00"} :
            Utils::Time::timeToString(Utils::Time::now(), "%H:%M"),
        Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0},
        glm::vec3 {24.0f * s, 14.0f * s, 0.0f}, glm::vec2 {160.0f * s, 22.0f * s});
    addChild(mClock.get());

    mWifi.setImage(":/graphics/systemstatus/wifi.svg");
    mWifi.setResize(0.0f, 18.0f * s);
    mWifi.setPosition(mWidth - 58.0f * s, 16.0f * s);
    mWifi.setVisible(false);
    addChild(&mWifi);
    mBluetooth.setImage(":/graphics/systemstatus/bluetooth.svg");
    mBluetooth.setResize(0.0f, 18.0f * s);
    mBluetooth.setPosition(mWidth - 30.0f * s, 16.0f * s);
    mBluetooth.setVisible(false);
    addChild(&mBluetooth);

    if (!mModel.isUsable()) {
        mMessage->setText(std::string {_("THE PROFILE CHOOSER IS NOT USABLE")} + "\n" +
                          mModel.error());
        return;
    }

    mFocus = std::max(0, mModel.highlight());
    mAnimatedFocus = static_cast<float>(mFocus);
    buildTiles();
    updateCarouselLayout();
    if (mModel.notice().present)
        showNotice();

    const SystemStatus::Status status {SystemStatus::getInstance().getStatus(false)};
    mWifi.setVisible(status.hasWifi);
    mBluetooth.setVisible(status.hasBluetooth);
}

void GuiProfileChooser::buildTiles()
{
    for (std::size_t index {0}; index < mModel.entries().size(); ++index) {
        const ProfileChooser::Entry& entry {mModel.entries()[index]};

        std::shared_ptr<ImageComponent> tile {std::make_shared<ImageComponent>()};
        if (entry.kind != ProfileChooser::Kind::NewProfile && !entry.avatarImagePath.empty())
            tile->setImage(entry.avatarImagePath);
        tile->setResize(sSideSize * scale(), sSideSize * scale());
        tile->setCornerAntiAliasing(true);
        addChild(tile.get());
        mTiles.push_back(tile);

        std::shared_ptr<TextComponent> name {std::make_shared<TextComponent>(
            entryName(entry), Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER,
            ALIGN_CENTER)};
        addChild(name.get());
        mNames.push_back(name);
    }
}

void GuiProfileChooser::showNotice()
{
    mMessage->setColor(mMenuColorRed);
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
    if (notice.kind == "switch-aborted")
        return _("THE PROFILE SWITCH WAS CANCELLED BECAUSE ANOTHER PROCESS IS STILL RUNNING");
    if (notice.kind == "switch-interrupted")
        return _("THE LAST PROFILE SWITCH WAS INTERRUPTED");
    if (notice.kind == "last-profile-unknown")
        return _("THE LAST PROFILE IS NO LONGER AVAILABLE");
    if (notice.kind == "session-recovered")
        return _("THE SESSION WAS RESTARTED");
    if (notice.kind == "action-refused")
        return _("THE SELECTION WAS REFUSED");
    return _("THE PROFILE COULD NOT BE STARTED");
}

float GuiProfileChooser::scale() const
{
    return mHeight / 720.0f;
}

float GuiProfileChooser::focusedSize() const
{
    return sFocusedSize * scale();
}

float GuiProfileChooser::sideSize() const
{
    return sSideSize * scale();
}

float GuiProfileChooser::tileSizeFor(const int index) const
{
    const float absDist {std::abs(static_cast<float>(index) - mAnimatedFocus)};
    const float t {std::clamp(1.0f - absDist, 0.0f, 1.0f)};
    return sideSize() + (focusedSize() - sideSize()) * t;
}

glm::vec2 GuiProfileChooser::tilePosition(const int index) const
{
    const float distance {static_cast<float>(index) - mAnimatedFocus};
    const float absDist {std::abs(distance)};
    const float t {std::clamp(1.0f - absDist, 0.0f, 1.0f)};
    const float size {tileSizeFor(index)};
    float offsetX {0.0f};
    if (absDist <= 1.0f)
        offsetX = distance * sFocusedHalfGap;
    else if (distance > 0.0f)
        offsetX = sFocusedHalfGap + (distance - 1.0f) * sSidePitch;
    else
        offsetX = -sFocusedHalfGap + (distance + 1.0f) * sSidePitch;
    const float centerX {mWidth / 2.0f + offsetX * scale()};
    const float top {(sSideTop + (sFocusedTop - sSideTop) * t) * scale()};
    return {centerX - size / 2.0f, top};
}

glm::vec2 GuiProfileChooser::labelPosition(const int index) const
{
    const float absDist {std::abs(static_cast<float>(index) - mAnimatedFocus)};
    const float t {std::clamp(1.0f - absDist, 0.0f, 1.0f)};
    const glm::vec2 tile {tilePosition(index)};
    return {tile.x, (sNameSideTop + (sNameFocusedTop - sNameSideTop) * t) * scale()};
}

void GuiProfileChooser::updateCarouselLayout()
{
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const float absDist {std::abs(static_cast<float>(index) - mAnimatedFocus)};
        const bool visible {absDist <= 2.5f};
        const ProfileChooser::Entry& entry {mModel.entries()[index]};
        const bool hasImage {entry.kind != ProfileChooser::Kind::NewProfile &&
                             !entry.avatarImagePath.empty()};
        mTiles[index]->setVisible(visible && hasImage);
        mNames[index]->setVisible(visible);
        if (!visible)
            continue;
        const float size {tileSizeFor(static_cast<int>(index))};
        const float focusWeight {std::clamp(1.0f - absDist, 0.0f, 1.0f)};
        const glm::vec2 tile {tilePosition(static_cast<int>(index))};
        if (hasImage) {
            mTiles[index]->setResize(size, size);
            mTiles[index]->setCornerRadius((8.0f + 6.0f * focusWeight) * scale());
            mTiles[index]->setPosition(tile.x, tile.y);
            const float opacity {
                absDist <= 1.0f ? (1.0f - 0.25f * absDist) :
                                  std::clamp(0.75f - 0.25f * (absDist - 1.0f), 0.25f, 0.75f)};
            mTiles[index]->setOpacity(opacity);
        }

        const glm::vec2 label {labelPosition(static_cast<int>(index))};
        mNames[index]->setText(entryName(entry));
        mNames[index]->setColor(static_cast<int>(index) == mFocus ? sTextColor : sDimTextColor);
        mNames[index]->setPosition(
            std::round(label.x + (size - mNames[index]->getSize().x) / 2.0f), label.y);
    }

    const bool admin {mFocus >= 0 && mFocus < static_cast<int>(mModel.entries().size()) &&
                      mModel.entries()[mFocus].kind == ProfileChooser::Kind::Profile &&
                      mModel.entries()[mFocus].role == "admin"};
    mAdminBadge->setVisible(admin);
    if (admin) {
        const glm::vec2 focusedPos {tilePosition(mFocus)};
        const float focusedW {tileSizeFor(mFocus)};
        mAdminBadge->setPosition(
            std::round(focusedPos.x + (focusedW - mAdminBadge->getSize().x) / 2.0f),
            508.0f * scale());
    }
}

void GuiProfileChooser::select(const int index)
{
    if (mSelectionSent || index < 0 || index >= static_cast<int>(mModel.entries().size()))
        return;

    const ProfileChooser::Entry entry {mModel.entries()[index]};
    switch (entry.kind) {
        case ProfileChooser::Kind::NewProfile:
            mWindow->pushGui(new GuiOnboarding(GuiOnboarding::Purpose::Signup));
            return;
        case ProfileChooser::Kind::Guest: {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::SelectGuest;
            publish(request);
            return;
        }
        case ProfileChooser::Kind::Profile:
            if (entry.passcodeRequired) {
                mWindow->pushGui(new GuiPasscodePrompt(
                    GuiPasscodePrompt::Mode::Collect,
                    [this, id = entry.id](const std::string& passcode) {
                        selectProfile(id, passcode);
                    },
                    [this] {}, true));
                return;
            }
            selectProfile(entry.id, "");
            return;
    }
}

void GuiProfileChooser::selectProfile(const std::string& targetId,
                                      const std::string& passcode)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::SelectProfile;
    request.targetUserId = targetId;
    request.passcode = passcode;
    publish(request);
}

void GuiProfileChooser::publish(const SessionAction::Request& request)
{
    std::string error;
    if (SessionAction::publish(request, error)) {
        mSelectionSent = true;
        return;
    }
    mWindow->pushGui(new GuiMsgBox(error));
}

void GuiProfileChooser::openSystemMenu()
{
    mWindow->pushGui(new GuiChooserSystemMenu());
}

bool GuiProfileChooser::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return false;

    if (config->isMappedTo("start", input)) {
        openSystemMenu();
        return true;
    }
    if (config->isMappedLike("left", input)) {
        if (mFocus > 0) {
            --mFocus;
            if (UiTest::isActive())
                mAnimatedFocus = static_cast<float>(mFocus);
            updateCarouselLayout();
        }
        return true;
    }
    if (config->isMappedLike("right", input)) {
        if (mFocus + 1 < static_cast<int>(mTiles.size())) {
            ++mFocus;
            if (UiTest::isActive())
                mAnimatedFocus = static_cast<float>(mFocus);
            updateCarouselLayout();
        }
        return true;
    }
    if (config->isMappedTo("a", input)) {
        select(mFocus);
        return true;
    }
    return false;
}

void GuiProfileChooser::update(const int deltaTime)
{
    mTestClock = UiTest::isActive();
    const float target {static_cast<float>(mFocus)};
    if (std::abs(mAnimatedFocus - target) > 0.001f) {
        const float step {1.0f - std::exp(-static_cast<float>(deltaTime) / 70.0f)};
        mAnimatedFocus += (target - mAnimatedFocus) * step;
        if (std::abs(mAnimatedFocus - target) <= 0.002f)
            mAnimatedFocus = target;
        updateCarouselLayout();
    }

    mClockAccumulator += deltaTime;
    if (mClockAccumulator >= 500) {
        mClockAccumulator = 0;
        if (!mTestClock)
            mClock->setText(Utils::Time::timeToString(Utils::Time::now(), "%H:%M"));
        const SystemStatus::Status status {SystemStatus::getInstance().getStatus(false)};
        mWifi.setVisible(status.hasWifi);
        mBluetooth.setVisible(status.hasBluetooth);
    }
    GuiComponent::update(deltaTime);
}

std::vector<HelpPrompt> GuiProfileChooser::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    if (!mModel.isUsable())
        return prompts;
    prompts.emplace_back("left/right", _("Navigate"));
    prompts.emplace_back("a", _("Select"));
    prompts.emplace_back("start", _("System menu"));
    return prompts;
}

std::string GuiProfileChooser::sceneState() const
{
    std::string state {"chooser focus=" + std::to_string(mFocus) + " entries="};
    for (std::size_t index {0}; index < mModel.entries().size(); ++index) {
        if (index > 0)
            state += "|";
        state += entryName(mModel.entries()[index]);
    }
    return state;
}

void GuiProfileChooser::drawTile(const glm::mat4& trans, const int index)
{
    Renderer* renderer {Renderer::getInstance()};
    const float absDist {std::abs(static_cast<float>(index) - mAnimatedFocus)};
    const float focusWeight {std::clamp(1.0f - absDist, 0.0f, 1.0f)};
    const float size {tileSizeFor(index)};
    const glm::vec2 position {tilePosition(index)};
    const float radius {(8.0f + 6.0f * focusWeight) * scale()};
    const float border {std::max(1.0f, scale())};
    const bool showBorder {index == mFocus ||
                           mModel.entries()[index].kind == ProfileChooser::Kind::NewProfile};

    if (showBorder) {
        const glm::mat4 borderTrans {glm::translate(
            trans,
            glm::vec3 {std::round(position.x - border), std::round(position.y - border), 0.0f})};
        renderer->setMatrix(borderTrans);
        renderer->drawRect(0.0f, 0.0f, size + border * 2.0f, size + border * 2.0f, sBorderColor,
                           sBorderColor, false, 1.0f, 1.0f, Renderer::BlendFactor::SRC_ALPHA,
                           Renderer::BlendFactor::ONE_MINUS_SRC_ALPHA, radius + border);
    }
    const unsigned int fill {index == mFocus ? sTileFocusedFill : sTileColor};
    const glm::mat4 tileTrans {
        glm::translate(trans, glm::vec3 {std::round(position.x), std::round(position.y), 0.0f})};
    renderer->setMatrix(tileTrans);
    renderer->drawRect(0.0f, 0.0f, size, size, fill, fill, false, 1.0f, 1.0f,
                       Renderer::BlendFactor::SRC_ALPHA,
                       Renderer::BlendFactor::ONE_MINUS_SRC_ALPHA, radius);

    if (mModel.entries()[index].kind == ProfileChooser::Kind::NewProfile) {
        renderer->setMatrix(trans);
        const float arm {(index == mFocus ? size : size * 0.8f) * 0.18f};
        const float bar {std::max(2.0f, 2.0f * scale())};
        renderer->drawRect(position.x + size / 2.0f - arm, position.y + size / 2.0f - bar / 2.0f,
                           arm * 2.0f, bar, sTextColor, sTextColor);
        renderer->drawRect(position.x + size / 2.0f - bar / 2.0f, position.y + size / 2.0f - arm,
                           bar, arm * 2.0f, sTextColor, sTextColor);
    }
}

void GuiProfileChooser::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, 0.0f, mWidth, mHeight, sCanvasColor, sCanvasColor);

    // Bottom help bar panel matching Linear's helpsystemPanel.
    renderer->drawRect(0.0f, mHeight - 44.0f * scale(), mWidth, 44.0f * scale(), 0x000000FF,
                       0x000000FF);

    if (!mModel.isUsable()) {
        GuiComponent::render(trans);
        if (Window::getInstance()->peekGui() == this)
            Window::getInstance()->renderHelpPromptsEarly();
        return;
    }

    const float line {std::max(1.0f, scale())};
    renderer->drawRect(0.0f, sLineTop * scale(), sLineGapLeft * scale(), line, sFrameLineColor,
                       sFrameLineColor);
    renderer->drawRect(sLineGapRight * scale(), sLineTop * scale(),
                       mWidth - sLineGapRight * scale(), line, sFrameLineColor, sFrameLineColor);
    renderer->drawRect(0.0f, sLineBottom * scale(), sLineGapLeft * scale(), line, sFrameLineColor,
                       sFrameLineColor);
    renderer->drawRect(sLineGapRight * scale(), sLineBottom * scale(),
                       mWidth - sLineGapRight * scale(), line, sFrameLineColor, sFrameLineColor);

    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        if (std::abs(static_cast<float>(index) - mAnimatedFocus) > 2.5f)
            continue;
        drawTile(trans, static_cast<int>(index));
    }

    if (mAdminBadge->isVisible()) {
        const float width {mAdminBadge->getSize().x};
        const float height {mAdminBadge->getSize().y};
        const float x {mAdminBadge->getPosition().x};
        const float y {mAdminBadge->getPosition().y};
        renderer->setMatrix(trans);
        renderer->drawRect(x, y, width, line, sBorderColor, sBorderColor);
        renderer->drawRect(x, y + height - line, width, line, sBorderColor, sBorderColor);
        renderer->drawRect(x, y, line, height, sBorderColor, sBorderColor);
        renderer->drawRect(x + width - line, y, line, height, sBorderColor, sBorderColor);
    }

    GuiComponent::render(trans);

    // Only draw the chooser's own help bar when no menu/dialog is stacked above it,
    // matching ViewController::render() so stacked menus cleanly replace the help bar.
    if (Window::getInstance()->peekGui() == this)
        Window::getInstance()->renderHelpPromptsEarly();
}
