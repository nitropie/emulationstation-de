//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileChooser.cpp
//
//  The Linear-style boot chooser carousel.
//

#include "guis/GuiProfileChooser.h"

#include "Settings.h"
#include "SystemStatus.h"
#include "Window.h"
#include "guis/CardDraw.h"
#include "guis/GuiChooserSystemMenu.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiOnboarding.h"
#include "guis/GuiPasscodePrompt.h"
#include "renderers/Renderer.h"
#include "views/ViewController.h"
#include "utils/LocalizationUtil.h"
#include "utils/TimeUtil.h"

#include <cstdlib>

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
    constexpr unsigned int sErrorColor {0xFF8A80FF};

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

    mMessage = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_MEDIUM), sErrorColor,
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
        std::string {_("ADMIN")} + "  \uf132", Font::get(14.0f * s), sTextColor,
        ALIGN_CENTER, ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {0.0f, 508.0f * s, 0.0f},
        glm::vec2 {96.0f * s, 24.0f * s});
    addChild(mAdminBadge.get());

    // Chrome: clock top-left, connectivity top-right, using the same status flags and
    // resources as SystemStatusComponent (which needs a loaded theme).
    mClock = std::make_shared<TextComponent>(
        std::getenv("ES_DE_UI_TEST_SCRIPT") != nullptr ?
            std::string {"00:00"} :
            Utils::Time::timeToString(Utils::Time::now(), "%H:%M"),
        Font::get(FONT_SIZE_SMALL),
        sDimTextColor, ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0},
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
    buildTiles();
    refreshFocus();
    if (mModel.notice().present)
        showNotice();

    // First chrome sample without waiting for the poll interval.
    const SystemStatus::Status status {SystemStatus::getInstance().getStatus(false)};
    mWifi.setVisible(status.hasWifi);
    mBluetooth.setVisible(status.hasBluetooth);
}

void GuiProfileChooser::buildTiles()
{
    for (std::size_t index {0}; index < mModel.entries().size(); ++index) {
        const ProfileChooser::Entry& entry {mModel.entries()[index]};
        const int position {static_cast<int>(index)};

        std::shared_ptr<ImageComponent> tile {std::make_shared<ImageComponent>()};
        if (entry.kind == ProfileChooser::Kind::Profile ||
            entry.kind == ProfileChooser::Kind::Guest)
            tile->setImage(entry.avatarImagePath);
        tile->setResize(sSideSize * scale(), sSideSize * scale());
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

glm::vec2 GuiProfileChooser::tilePosition(const int index) const
{
    const int focus {mFocus};
    const int distance {index - focus};
    const float size {distance == 0 ? focusedSize() : sideSize()};
    const float centerX {
        mWidth / 2.0f +
        (distance == 0 ? 0.0f :
                         (distance > 0 ? sFocusedHalfGap + (distance - 1) * sSidePitch :
                                         -sFocusedHalfGap + (distance + 1) * sSidePitch) *
                             scale())};
    const float top {(distance == 0 ? sFocusedTop : sSideTop) * scale()};
    return {centerX - size / 2.0f, top};
}

glm::vec2 GuiProfileChooser::labelPosition(const int index) const
{
    const glm::vec2 tile {tilePosition(index)};
    const bool focused {index == mFocus};
    return {tile.x, (focused ? sNameFocusedTop : sNameSideTop) * scale()};
}

void GuiProfileChooser::refreshFocus()
{
    const int focus {mFocus};
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const int distance {static_cast<int>(index) - focus};
        const bool visible {std::abs(distance) <= 2};
        mTiles[index]->setVisible(visible);
        mNames[index]->setVisible(visible);
        if (!visible)
            continue;
        const bool isFocused {distance == 0};
        const float size {isFocused ? focusedSize() : sideSize()};
        mTiles[index]->setImage(mModel.entries()[index].avatarImagePath);
        mTiles[index]->setResize(size, size);
        const glm::vec2 tile {tilePosition(static_cast<int>(index))};
        mTiles[index]->setPosition(tile.x, tile.y);
        mTiles[index]->setOpacity(isFocused ? 1.0f : (std::abs(distance) == 1 ? 0.75f : 0.5f));

        const glm::vec2 label {labelPosition(static_cast<int>(index))};
        const float labelWidth {isFocused ? focusedSize() : sideSize()};
        mNames[index]->setText(entryName(mModel.entries()[index]));
        mNames[index]->setColor(isFocused ? sTextColor : sDimTextColor);
        mNames[index]->setPosition(
            std::round(label.x + (labelWidth - mNames[index]->getSize().x) / 2.0f), label.y);
    }

    const bool admin {focus >= 0 && focus < static_cast<int>(mModel.entries().size()) &&
                      mModel.entries()[focus].kind == ProfileChooser::Kind::Profile &&
                      mModel.entries()[focus].role == "admin"};
    mAdminBadge->setVisible(admin);
    if (admin) {
        mAdminBadge->setSize(96.0f * scale(), 24.0f * scale());
        mAdminBadge->setPosition(std::round((mWidth - 96.0f * scale()) / 2.0f),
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
        mMessage->setText(_("STARTING PROFILE"));
        return;
    }
    mWindow->pushGui(new GuiMsgBox(error));
}

void GuiProfileChooser::openSystemMenu()
{
    // The chooser runs without a theme; use the same menu colours the settings
    // screens use, with a dark selector so the white row text stays readable.
    ViewController::getInstance()->setMenuColors();
    mMenuColorSelector = 0x3E3E46FF;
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
            refreshFocus();
        }
        return true;
    }
    if (config->isMappedLike("right", input)) {
        if (mFocus + 1 < static_cast<int>(mTiles.size())) {
            ++mFocus;
            refreshFocus();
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
    mTestClock = std::getenv("ES_DE_UI_TEST_SCRIPT") != nullptr;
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
    const bool focused {index == mFocus};
    const float size {focused ? focusedSize() : sideSize()};
    const glm::vec2 position {tilePosition(index)};
    const float radius {(focused ? 14.0f : 8.0f) * scale()};
    const float border {std::max(1.0f, 1.0f * scale())};

    renderer->setMatrix(trans);
    CardDraw::rounded(renderer, position.x, position.y, size, size, radius, border,
                      focused ? sTileFocusedFill : sTileColor, sBorderColor);

    if (mModel.entries()[index].kind == ProfileChooser::Kind::NewProfile) {
        // A drawn plus, no extra asset.
        const float arm {(focused ? size : size * 0.8f) * 0.18f};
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

    if (!mModel.isUsable()) {
        GuiComponent::render(trans);
        return;
    }

    // Signature framing lines around the side tiles.
    const float line {std::max(1.0f, 1.0f * scale())};
    renderer->drawRect(0.0f, sLineTop * scale(), sLineGapLeft * scale(), line, sFrameLineColor,
                       sFrameLineColor);
    renderer->drawRect(sLineGapRight * scale(), sLineTop * scale(),
                       mWidth - sLineGapRight * scale(), line, sFrameLineColor,
                       sFrameLineColor);
    renderer->drawRect(0.0f, sLineBottom * scale(), sLineGapLeft * scale(), line,
                       sFrameLineColor, sFrameLineColor);
    renderer->drawRect(sLineGapRight * scale(), sLineBottom * scale(),
                       mWidth - sLineGapRight * scale(), line, sFrameLineColor,
                       sFrameLineColor);

    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        if (std::abs(static_cast<int>(index) - mFocus) > 2)
            continue;
        drawTile(trans, static_cast<int>(index));
    }

    // Admin pill under the focused label.
    if (mAdminBadge->isVisible()) {
        const std::string badge {mAdminBadge->getValue()};
        const float width {mAdminBadge->getSize().x};
        const float height {mAdminBadge->getSize().y};
        const float x {(mWidth - width) / 2.0f};
        const float y {mAdminBadge->getPosition().y};
        renderer->setMatrix(trans);
        CardDraw::roundedOutline(renderer, x, y, width, height, 4.0f * scale(), line, sBorderColor);
        (void)badge;
    }

    GuiComponent::render(trans);

    // The avatar images are square; round their corners over the solid canvas and draw the
    // light outline on the focused tile and on the New Profile tile.
    renderer->setMatrix(trans);
    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        if (std::abs(static_cast<int>(index) - mFocus) > 2)
            continue;
        const bool focused {static_cast<int>(index) == mFocus};
        const float size {focused ? focusedSize() : sideSize()};
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        const float radius {(focused ? 14.0f : 8.0f) * scale()};
        CardDraw::cornerMask(renderer, position.x, position.y, size, size, radius,
                             sCanvasColor);
        if (focused || mModel.entries()[index].kind == ProfileChooser::Kind::NewProfile)
            CardDraw::roundedOutline(renderer, position.x, position.y, size, size, radius, line,
                                     sBorderColor);
    }

    // The native help bar is drawn by the window before the top GUI, so a
    // full-screen canvas must draw it again on top of the solid black strip.
    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, mHeight - 44.0f * scale(), mWidth, 44.0f * scale(), 0x000000FF,
                       0x000000FF);
    Window::getInstance()->renderHelpPromptsEarly();
}
