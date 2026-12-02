//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOnboarding.cpp
//
//  The first-boot wizard and the chooser's self-signup.
//

#include "guis/GuiOnboarding.h"

#include "Settings.h"
#include "Window.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/AvatarManifest.h"
#include "profiles/ProfileStateFile.h"
#include "profiles/SessionAction.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"
#include "utils/PlatformUtil.h"
#include "utils/StringUtil.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

namespace
{
    constexpr int sColumns {4};
    constexpr float sTileSize {76.0f};
    constexpr float sTileGap {14.0f};
    constexpr float sGridTop {160.0f};
    constexpr float sWelcomeTop {300.0f};
    constexpr float sWelcomeStep {64.0f};
    constexpr float sWelcomeWidth {420.0f};
    constexpr float sWelcomeHeight {48.0f};
    constexpr unsigned int sBackgroundColor {0x14141EFF};
    constexpr unsigned int sTileColor {0x2A2A38FF};
    constexpr unsigned int sRowColor {0x22222EFF};
    constexpr unsigned int sHighlightColor {0xF2C14EFF};
    constexpr unsigned int sTextColor {0xF5F5F5FF};
    constexpr unsigned int sDimTextColor {0x9A9AA8FF};
    constexpr unsigned int sErrorColor {0xFF8A80FF};
    constexpr unsigned int sMutedColor {0xB0B0B8FF};
    constexpr unsigned int sHintColor {0x8A8A92FF};

    const char* envOrEmpty(const char* name)
    {
        const char* value {std::getenv(name)};
        return value != nullptr ? value : "";
    }

    // A four-sided border around a focus row or tile.
    void drawFocusBorder(Renderer* renderer,
                         const glm::mat4& trans,
                         const float x,
                         const float y,
                         const float width,
                         const float height,
                         const unsigned int color,
                         const float border)
    {
        renderer->setMatrix(trans);
        renderer->drawRect(x, y, width, border, color, color);
        renderer->drawRect(x, y + height - border, width, border, color, color);
        renderer->drawRect(x, y, border, height, color, color);
        renderer->drawRect(x + width - border, y, border, height, color, color);
    }

    std::string statusText(const PasscodeEntry::Status status)
    {
        switch (status) {
            case PasscodeEntry::Status::TooShort:
                return _("AT LEAST 6 DIGITS");
            case PasscodeEntry::Status::Mismatch:
                return _("PASSCODES DO NOT MATCH");
            case PasscodeEntry::Status::Wrong:
                return _("WRONG PASSCODE");
            case PasscodeEntry::Status::SaveFailed:
                return _("THE PASSCODE COULD NOT BE SAVED");
            case PasscodeEntry::Status::None:
                break;
        }
        return "";
    }
} // namespace

GuiOnboarding::GuiOnboarding(const Purpose purpose)
    : mPurpose {purpose}
    , mWidth {Renderer::getInstance()->getScreenWidth()}
    , mHeight {Renderer::getInstance()->getScreenHeight()}
{
    setPosition(0.0f, 0.0f);
    setSize(mWidth, mHeight);

    // The welcome screen offers the same power actions as the chooser. They are
    // pointless where ES-DE cannot reboot or power off the machine.
#if !defined(__APPLE__) && !defined(__ANDROID__)
    mPowerActionsEnabled = Settings::getInstance()->getBool("ShowChooserPowerMenu");
#endif

    loadManifest();
    mSelectedAvatar = mManifestDefault;

    mTitle = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_LARGE), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 48.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 56.0f * scale()});
    mBody = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {mWidth * 0.1f, 140.0f * scale(), 0.0f},
        glm::vec2 {mWidth * 0.8f, 92.0f * scale()});
    mNameRow = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 300.0f * scale(), 0.0f},
        glm::vec2 {std::min(600.0f * scale(), mWidth * 0.85f), 48.0f * scale()});
    mAvatarLabel = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 110.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 32.0f * scale()});
    mAvatarName = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 500.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 24.0f * scale()});
    mMask = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_LARGE), sTextColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 300.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 56.0f * scale()});
    mStatus = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_SMALL), sErrorColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 352.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 24.0f * scale()});
    mLegendFirst = std::make_shared<TextComponent>(
        PasscodeInput::legendLine(0), Font::get(FONT_SIZE_SMALL), sMutedColor, ALIGN_CENTER,
        ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {0.0f, 400.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 24.0f * scale()});
    mLegendSecond = std::make_shared<TextComponent>(
        PasscodeInput::legendLine(1), Font::get(FONT_SIZE_SMALL), sMutedColor, ALIGN_CENTER,
        ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {0.0f, 428.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 24.0f * scale()});
    mMessage = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_MEDIUM), sErrorColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 560.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 40.0f * scale()});
    mHint = std::make_shared<TextComponent>(
        "", Font::get(FONT_SIZE_SMALL), sHintColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {0.0f, 668.0f * scale(), 0.0f},
        glm::vec2 {mWidth, 28.0f * scale()});

    mWelcomeStart = std::make_shared<TextComponent>(
        _("START"), Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER, ALIGN_CENTER);
    mWelcomeShutdown = std::make_shared<TextComponent>(
        _("SHUTDOWN SYSTEM"), Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER,
        ALIGN_CENTER);
    mWelcomeReboot = std::make_shared<TextComponent>(
        _("REBOOT SYSTEM"), Font::get(FONT_SIZE_MEDIUM), sTextColor, ALIGN_CENTER,
        ALIGN_CENTER);

    for (const std::shared_ptr<TextComponent>& row :
         {mTitle, mBody, mNameRow, mAvatarLabel, mAvatarName, mMask, mStatus, mLegendFirst,
          mLegendSecond, mMessage, mHint, mWelcomeStart, mWelcomeShutdown, mWelcomeReboot}) {
        addChild(row.get());
    }

    buildTiles();
    layoutRows();
    refresh();
}

void GuiOnboarding::loadManifest()
{
    const std::string path {envOrEmpty("NITROPIE_AVATAR_MANIFEST")};
    if (path.empty()) {
        mManifestError = "the avatar manifest path is not set";
        return;
    }
    std::string error;
    const std::optional<ProfileAvatars::Manifest> manifest {ProfileAvatars::Manifest::load(
        path, ProfileState::systemFileOperations(), error)};
    if (!manifest.has_value()) {
        mManifestError = error;
        return;
    }
    mManifestDirectory = manifest->directory();
    mManifestDefault = manifest->defaultId();
    for (const ProfileAvatars::AvatarEntry& entry : manifest->avatars()) {
        mAvatarIds.push_back(entry.id);
        mAvatarFiles.push_back(manifest->pathFor(entry));
        mAvatarLabels.push_back(entry.label);
    }
}

void GuiOnboarding::buildTiles()
{
    const float size {tileSize()};
    for (std::size_t index {0}; index < mAvatarFiles.size(); ++index) {
        std::shared_ptr<ImageComponent> tile {std::make_shared<ImageComponent>()};
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        tile->setPosition(position.x, position.y);
        tile->setResize(size, size);
        tile->setImage(mAvatarFiles[index]);
        addChild(tile.get());
        mTiles.push_back(tile);
    }
}

void GuiOnboarding::layoutRows()
{
    const float s {scale()};
    mWelcomeStart->setPosition((mWidth - sWelcomeWidth * s) / 2.0f, welcomeItemTop(0));
    mWelcomeStart->setSize(sWelcomeWidth * s, sWelcomeHeight * s);
    if (mPowerActionsEnabled) {
        mWelcomeShutdown->setPosition((mWidth - sWelcomeWidth * s) / 2.0f, welcomeItemTop(1));
        mWelcomeShutdown->setSize(sWelcomeWidth * s, sWelcomeHeight * s);
        mWelcomeReboot->setPosition((mWidth - sWelcomeWidth * s) / 2.0f, welcomeItemTop(2));
        mWelcomeReboot->setSize(sWelcomeWidth * s, sWelcomeHeight * s);
    }

    for (std::size_t index {0}; index < mTiles.size(); ++index) {
        const glm::vec2 position {tilePosition(static_cast<int>(index))};
        mTiles[index]->setPosition(position.x, position.y);
    }
}

void GuiOnboarding::refresh()
{
    const bool onboarding {mPurpose == Purpose::Onboarding};
    const bool welcome {mStep == Step::Welcome};
    const bool name {mStep == Step::Name};
    const bool avatar {mStep == Step::Avatar};
    const bool passcode {mStep == Step::Passcode};

    mWelcomeStart->setVisible(welcome);
    mWelcomeShutdown->setVisible(welcome && mPowerActionsEnabled);
    mWelcomeReboot->setVisible(welcome && mPowerActionsEnabled);
    mBody->setVisible(welcome);
    mNameRow->setVisible(name);
    mAvatarLabel->setVisible(avatar);
    mAvatarName->setVisible(avatar);
    mMask->setVisible(passcode);
    mStatus->setVisible(passcode);
    mLegendFirst->setVisible(passcode);
    mLegendSecond->setVisible(passcode);
    for (const std::shared_ptr<ImageComponent>& tile : mTiles)
        tile->setVisible(avatar);
    mTitle->setVisible(true);
    mMessage->setVisible(!mMessage->getValue().empty());
    mHint->setVisible(!mSubmitted);

    switch (mStep) {
        case Step::Welcome:
            mTitle->setText(onboarding ? _("WELCOME") : _("NEW PROFILE"));
            mBody->setText(onboarding ? _("SET UP THE FIRST PROFILE ON THIS DEVICE") :
                                        _("CREATE A NEW PROFILE"));
            mHint->setText(mPowerActionsEnabled ? _("A: SELECT   B: BACK") : _("A: START"));
            break;
        case Step::Name:
            mTitle->setText(_("YOUR NAME"));
            mNameRow->setText(std::string {_("NAME")} + "   " +
                              (mName.empty() ? std::string {"-"} : mName));
            mHint->setText(_("A: EDIT NAME   B: BACK"));
            break;
        case Step::Avatar:
            mTitle->setText(_("PICK AN AVATAR"));
            mAvatarLabel->setText(mManifestError.empty() ? _("AVATAR") : mManifestError);
            mAvatarName->setText(avatarCount() == 0 ? "" :
                                                      mAvatarLabels[std::clamp(
                                                          mAvatarFocus, 0, avatarCount() - 1)]);
            mHint->setText(_("A: SELECT   B: BACK"));
            break;
        case Step::Passcode:
            mTitle->setText(mEntry.phase() == PasscodeEntry::Phase::Confirm ?
                                _("CONFIRM PASSCODE") :
                                _("SET PASSCODE"));
            mMask->setText(mEntry.mask());
            mStatus->setText(statusText(mEntry.status()));
            if (!onboarding)
                mHint->setText(_("START/ENTER SUBMIT   SELECT/BACKSPACE DELETE   X: SKIP   "
                                 "L2/ESCAPE BACK"));
            else
                mHint->setText(_("START/ENTER SUBMIT   SELECT/BACKSPACE DELETE   L2/ESCAPE "
                                 "BACK"));
            break;
    }

    if (mSubmitted)
        mHint->setText(_("CREATING PROFILE"));
}

void GuiOnboarding::openNameEditor()
{
    if (mSubmitted)
        return;

    auto ok = [this](const std::string& value) { applyName(value); };
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(0.5f, _("YOUR NAME"), mName, ok, false,
                                                      _("SAVE"), _("SAVE CHANGES?")));
    else
        mWindow->pushGui(
            new GuiTextEditPopup(_("YOUR NAME"), mName, ok, false, _("SAVE"),
                                 _("SAVE CHANGES?")));
}

void GuiOnboarding::applyName(const std::string& value)
{
    const std::string trimmed {Utils::String::trim(value)};
    if (trimmed.empty()) {
        setMessage(_("A NAME IS REQUIRED"));
        return;
    }
    mName = trimmed;
    setMessage("");
    advance();
}

void GuiOnboarding::advance()
{
    switch (mStep) {
        case Step::Welcome:
            mStep = Step::Name;
            break;
        case Step::Name:
            mStep = Step::Avatar;
            break;
        case Step::Avatar:
            mStep = Step::Passcode;
            break;
        case Step::Passcode:
            return;
    }
    refresh();
}

void GuiOnboarding::back()
{
    switch (mStep) {
        case Step::Welcome:
            // Signup is a chooser entry, so leaving returns to the chooser.
            // Onboarding has nowhere to go until the first profile exists.
            if (mPurpose == Purpose::Signup)
                delete this;
            return;
        case Step::Name:
            mStep = Step::Welcome;
            break;
        case Step::Avatar:
            mStep = Step::Name;
            break;
        case Step::Passcode:
            mEntry.clearEntry();
            mStep = Step::Avatar;
            break;
    }
    setMessage("");
    refresh();
}

void GuiOnboarding::activateWelcome()
{
    if (mWelcomeFocus == 0) {
        advance();
        return;
    }
    if (mWelcomeFocus == 1)
        confirmPower(true);
    else if (mWelcomeFocus == 2)
        confirmPower(false);
}

void GuiOnboarding::submitPasscode()
{
    switch (mEntry.submit()) {
        case PasscodeEntry::Submit::TooShort:
        case PasscodeEntry::Submit::Mismatch:
        case PasscodeEntry::Submit::Continue:
            refresh();
            return;
        case PasscodeEntry::Submit::Complete:
            break;
    }
    publish(mEntry.digits());
}

void GuiOnboarding::skipPasscode()
{
    // Only the chooser's self-signup has an optional passcode. The supervisor
    // stores it with require_for_login = false and require_for_kiosk = false.
    if (mPurpose == Purpose::Onboarding)
        return;
    publish("");
}

void GuiOnboarding::publish(const std::string& passcode)
{
    if (mSubmitted)
        return;

    if (mName.empty()) {
        setMessage(_("A NAME IS REQUIRED"));
        return;
    }
    if (avatarId().empty()) {
        setMessage(mManifestError.empty() ? _("AN AVATAR IS REQUIRED") : mManifestError);
        return;
    }

    SessionAction::Request request;
    request.kind = mPurpose == Purpose::Onboarding ? SessionAction::Kind::CreateAdmin :
                                                     SessionAction::Kind::CreateUser;
    request.displayName = mName;
    request.avatar = avatarId();
    request.passcode = passcode;

    std::string error;
    if (!SessionAction::publish(request, error)) {
        // Nothing was written: stay on the wizard and let the user try again.
        mEntry.setStatus(PasscodeEntry::Status::SaveFailed);
        setMessage(error);
        refresh();
        return;
    }
    mSubmitted = true;
    refresh();
}

void GuiOnboarding::confirmPower(const bool shutdown)
{
    mWindow->pushGui(new GuiMsgBox(
        shutdown ? _("REALLY POWER OFF?") : _("REALLY REBOOT?"), _("YES"),
        [this, shutdown] { executePowerAction(shutdown); }, _("NO"), nullptr, "", nullptr, "",
        nullptr, [] {}));
}

void GuiOnboarding::executePowerAction(const bool shutdown)
{
    mSubmitted = true;
    Utils::Platform::quitES(shutdown ? Utils::Platform::QuitMode::POWEROFF :
                                       Utils::Platform::QuitMode::REBOOT);
}

bool GuiOnboarding::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return true;
    if (mSubmitted)
        return true;

    switch (mStep) {
        case Step::Welcome:
            if (config->isMappedTo("left", input)) {
                mWelcomeFocus = std::max(0, mWelcomeFocus - 1);
                return true;
            }
            if (config->isMappedTo("right", input)) {
                mWelcomeFocus = std::min(welcomeItemCount() - 1, mWelcomeFocus + 1);
                return true;
            }
            if (config->isMappedTo("a", input)) {
                activateWelcome();
                return true;
            }
            if (config->isMappedTo("b", input) || config->isMappedTo("start", input)) {
                back();
                return true;
            }
            return true;
        case Step::Name:
            if (config->isMappedTo("a", input)) {
                openNameEditor();
                return true;
            }
            if (config->isMappedTo("b", input) || config->isMappedTo("start", input)) {
                back();
                return true;
            }
            return true;
        case Step::Avatar: {
            if (config->isMappedTo("left", input)) {
                if (mAvatarFocus % sColumns > 0)
                    --mAvatarFocus;
                return true;
            }
            if (config->isMappedTo("right", input)) {
                if (mAvatarFocus % sColumns < sColumns - 1 && mAvatarFocus + 1 < avatarCount())
                    ++mAvatarFocus;
                return true;
            }
            if (config->isMappedTo("up", input)) {
                if (mAvatarFocus >= sColumns)
                    mAvatarFocus -= sColumns;
                return true;
            }
            if (config->isMappedTo("down", input)) {
                if (mAvatarFocus + sColumns < avatarCount())
                    mAvatarFocus += sColumns;
                return true;
            }
            if (config->isMappedTo("a", input)) {
                if (avatarCount() == 0) {
                    setMessage(mManifestError.empty() ? _("NO AVATARS ARE AVAILABLE") :
                                                        mManifestError);
                    return true;
                }
                mSelectedAvatar = mAvatarIds[mAvatarFocus];
                advance();
                return true;
            }
            if (config->isMappedTo("b", input) || config->isMappedTo("start", input)) {
                back();
                return true;
            }
            return true;
        }
        case Step::Passcode: {
            if (config->getDeviceId() == DEVICE_KEYBOARD) {
                if (input.type == TYPE_KEY) {
                    if (const std::optional<char> digit {
                            PasscodeInput::digitForKey(input.id)}) {
                        if (mEntry.appendDigit(*digit))
                            refresh();
                        return true;
                    }
                }
                if (config->isMappedTo("a", input)) {
                    submitPasscode();
                    return true;
                }
                if (config->isMappedTo("b", input)) {
                    if (mEntry.eraseDigit())
                        refresh();
                    return true;
                }
                if (config->isMappedTo("x", input)) {
                    skipPasscode();
                    return true;
                }
                if (config->isMappedTo("start", input)) {
                    back();
                    return true;
                }
                return true;
            }

            if (config->isMappedTo("start", input)) {
                submitPasscode();
                return true;
            }
            if (config->isMappedTo("back", input)) {
                if (mEntry.eraseDigit())
                    refresh();
                return true;
            }
            if (config->isMappedTo("x", input)) {
                skipPasscode();
                return true;
            }
            if (config->isMappedTo("lefttrigger", input)) {
                back();
                return true;
            }
            for (std::size_t digit {0}; digit < PasscodeInput::sDigitCount; ++digit) {
                if (config->isMappedTo(PasscodeInput::actionsInDigitOrder()[digit], input)) {
                    if (mEntry.appendDigit(static_cast<char>('0' + digit)))
                        refresh();
                    return true;
                }
            }
            return true;
        }
    }
    return true;
}

void GuiOnboarding::textInput(const std::string& text, const bool)
{
    if (mStep != Step::Passcode || mSubmitted)
        return;
    for (const char character : text) {
        if (character == '\b') {
            if (mEntry.eraseDigit())
                refresh();
        }
        else if (character >= '0' && character <= '9') {
            if (mEntry.appendDigit(character))
                refresh();
        }
    }
}

void GuiOnboarding::setMessage(const std::string& text)
{
    mMessage->setText(text);
    mMessage->setVisible(!text.empty());
}

int GuiOnboarding::welcomeItemCount() const
{
    return mPowerActionsEnabled ? 3 : 1;
}

int GuiOnboarding::avatarCount() const
{
    return static_cast<int>(mAvatarIds.size());
}

float GuiOnboarding::scale() const
{
    return mHeight / 720.0f;
}

float GuiOnboarding::tileSize() const
{
    return sTileSize * scale();
}

float GuiOnboarding::tileGap() const
{
    return sTileGap * scale();
}

glm::vec2 GuiOnboarding::tilePosition(const int index) const
{
    const int column {index % sColumns};
    const int row {index / sColumns};
    const float size {tileSize()};
    const float gap {tileGap()};
    const float gridWidth {sColumns * size + (sColumns - 1) * gap};
    return {(mWidth - gridWidth) / 2.0f + column * (size + gap),
            sGridTop * scale() + row * (size + gap)};
}

float GuiOnboarding::welcomeItemTop(const int index) const
{
    return (sWelcomeTop + index * sWelcomeStep) * scale();
}

std::string GuiOnboarding::avatarId() const
{
    if (!mSelectedAvatar.empty())
        return mSelectedAvatar;
    return mManifestDefault;
}

void GuiOnboarding::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float border {std::max(1.0f, std::round(3.0f * scale()))};
    const float s {scale()};

    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, 0.0f, mWidth, mHeight, sBackgroundColor, sBackgroundColor);

    if (mStep == Step::Welcome) {
        for (int index {0}; index < welcomeItemCount(); ++index) {
            renderer->drawRect((mWidth - sWelcomeWidth * s) / 2.0f, welcomeItemTop(index),
                               sWelcomeWidth * s, sWelcomeHeight * s, sRowColor, sRowColor);
        }
    }
    if (mStep == Step::Name) {
        const glm::vec2 size {mNameRow->getSize()};
        const glm::vec3 position {mNameRow->getPosition()};
        renderer->drawRect(position.x, position.y, size.x, size.y, sRowColor, sRowColor);
    }
    else if (mStep == Step::Avatar) {
        const float size {tileSize()};
        for (std::size_t index {0}; index < mTiles.size(); ++index) {
            const glm::vec2 position {tilePosition(static_cast<int>(index))};
            renderer->drawRect(position.x, position.y, size, size, sTileColor, sTileColor);
        }
    }

    if (mStep == Step::Welcome) {
        drawFocusBorder(renderer, trans, (mWidth - sWelcomeWidth * s) / 2.0f,
                        welcomeItemTop(mWelcomeFocus), sWelcomeWidth * s, sWelcomeHeight * s,
                        sHighlightColor, border);
    }
    else if (mStep == Step::Name) {
        const glm::vec2 size {mNameRow->getSize()};
        const glm::vec3 position {mNameRow->getPosition()};
        drawFocusBorder(renderer, trans, position.x, position.y, size.x, size.y,
                        sHighlightColor, border);
    }

    GuiComponent::render(trans);

    if (mStep == Step::Avatar && !mTiles.empty()) {
        const glm::vec2 position {tilePosition(mAvatarFocus)};
        const float size {tileSize()};
        drawFocusBorder(renderer, trans, position.x - border, position.y - border,
                        size + 2.0f * border, size + 2.0f * border, sHighlightColor, border);
    }
}

std::string GuiOnboarding::sceneState() const
{
    static const char* steps[] {"welcome", "name", "avatar", "passcode"};
    return "onboarding purpose=" +
           std::string {mPurpose == Purpose::Onboarding ? "onboarding" : "signup"} +
           " step=" + steps[static_cast<int>(mStep)] + " name=" +
           (mName.empty() ? "-" : mName) + " avatar=" + avatarId() + " avatars=" +
           std::to_string(avatarCount()) + " welcomeFocus=" +
           std::to_string(mWelcomeFocus) + " avatarFocus=" + std::to_string(mAvatarFocus) +
           " power=" + (mPowerActionsEnabled ? "true" : "false") + " submitted=" +
           (mSubmitted ? "true" : "false");
}

std::vector<HelpPrompt> GuiOnboarding::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    prompts.emplace_back("a", mStep == Step::Passcode ? _("submit") : _("select"));
    return prompts;
}
