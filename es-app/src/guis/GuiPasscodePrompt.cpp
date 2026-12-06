//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiPasscodePrompt.cpp
//
//  The unified passcode modal: native menu frame, entry ring box, and control
//  bar prompts.
//

#include "guis/GuiPasscodePrompt.h"

#include "components/TextComponent.h"
#include "profiles/PasscodeHash.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"

#include <SDL2/SDL_keycode.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
    constexpr float sCardWidth {520.0f};
    constexpr float sCardHeight {228.0f};
    constexpr float sBoxInset {36.0f};
    constexpr float sTitleCenter {38.0f};
    constexpr float sStepCenter {80.0f};
    constexpr float sDividerTop {100.0f};
    constexpr float sBoxTop {120.0f};
    constexpr float sBoxHeight {58.0f};
    constexpr float sStatusCenter {200.0f};
    constexpr int sMinimumRings {6};
    constexpr int sMaximumDrawnRings {24};

    std::string statusText(const PasscodeEntry::Status status)
    {
        switch (status) {
            case PasscodeEntry::Status::TooShort:
                return _("AT LEAST 6 DIGITS");
            case PasscodeEntry::Status::SaveFailed:
                return _("THE PASSCODE COULD NOT BE SAVED");
            case PasscodeEntry::Status::Mismatch:
            case PasscodeEntry::Status::Wrong:
            case PasscodeEntry::Status::None:
                break;
        }
        return "";
    }
} // namespace

GuiPasscodePrompt::GuiPasscodePrompt(std::string storedHash,
                                     std::function<void()> onVerified,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {Mode::Verify}
    , mStoredHash {std::move(storedHash)}
    , mOnVerified {std::move(onVerified)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {false}
{
    buildUi();
}

GuiPasscodePrompt::GuiPasscodePrompt(SavedCallback onSaved,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {Mode::Set}
    , mOnSaved {std::move(onSaved)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {true}
{
    buildUi();
}

GuiPasscodePrompt::GuiPasscodePrompt(std::string storedHash,
                                     CollectedCallback onVerifiedDigits,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {Mode::VerifyDigits}
    , mStoredHash {std::move(storedHash)}
    , mOnCollected {std::move(onVerifiedDigits)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {false}
{
    buildUi();
}

GuiPasscodePrompt::GuiPasscodePrompt(Mode mode,
                                     CollectedCallback onCollected,
                                     std::function<void()> onCancelled,
                                     const bool cancelAllowed)
    : mRenderer {Renderer::getInstance()}
    , mMode {mode}
    , mOnCollected {std::move(onCollected)}
    , mOnCancelled {std::move(onCancelled)}
    , mCancelAllowed {cancelAllowed}
    , mEntry {mode == Mode::CollectNew}
{
    buildUi();
}

void GuiPasscodePrompt::buildUi()
{
    mTitle = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_LARGE), mMenuColorTitle,
                                             ALIGN_CENTER, ALIGN_CENTER);
    mStep = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_SMALL), mMenuColorSecondary,
                                            ALIGN_CENTER, ALIGN_CENTER);
    mStatus = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_SMALL), mMenuColorRed,
                                              ALIGN_CENTER, ALIGN_CENTER);

    mTitle->setText(_("SET PASSCODE"));
    mStep->setText(_("STEP 1 OF 2"));
    mStatus->setText(_("AT LEAST 6 DIGITS"));

    addChild(mTitle.get());
    addChild(mStep.get());
    addChild(mStatus.get());

    calculateSize();
    setPosition(std::round((mRenderer->getScreenWidth() - mSize.x) / 2.0f),
                std::round((mRenderer->getScreenHeight() * 0.94f - mSize.y) / 2.0f));
    refresh();
}

void GuiPasscodePrompt::calculateSize()
{
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    const float width {std::min(sCardWidth * scale, mRenderer->getScreenWidth() * 0.9f)};
    setSize(std::round(width), std::round(sCardHeight * scale));
    mBackground.fitTo(mSize);
}

void GuiPasscodePrompt::layout()
{
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    const float inset {sBoxInset * scale};

    mTitle->setPosition(std::round((mSize.x - mTitle->getSize().x) / 2.0f),
                        std::round(sTitleCenter * scale - mTitle->getSize().y / 2.0f));
    mStep->setPosition(std::round((mSize.x - mStep->getSize().x) / 2.0f),
                       std::round(sStepCenter * scale - mStep->getSize().y / 2.0f));
    mDividerY = std::round(sDividerTop * scale);

    mRingBoxX = std::round(inset);
    mRingBoxY = std::round(sBoxTop * scale);
    mRingBoxWidth = std::round(mSize.x - inset * 2.0f);
    mRingBoxHeight = std::round(sBoxHeight * scale);

    mStatus->setPosition(std::round((mSize.x - mStatus->getSize().x) / 2.0f),
                         std::round(sStatusCenter * scale - mStatus->getSize().y / 2.0f));
}

void GuiPasscodePrompt::refresh()
{
    if (mMode == Mode::Verify || mMode == Mode::Collect || mMode == Mode::VerifyDigits) {
        mTitle->setText(_("ENTER PASSCODE"));
        mStep->setText(" ");
        mStep->setVisible(false);
    }
    else if (mEntry.phase() == PasscodeEntry::Phase::Confirm) {
        mTitle->setText(_("CONFIRM PASSCODE"));
        mStep->setText(_("STEP 2 OF 2"));
        mStep->setVisible(true);
    }
    else {
        mTitle->setText(_("SET PASSCODE"));
        mStep->setText(_("STEP 1 OF 2"));
        mStep->setVisible(true);
    }

    mStatus->setText(statusText(mEntry.status()));
    mStatus->setVisible(!mStatus->getValue().empty());
    layout();
    updateHelpPrompts();
}

void GuiPasscodePrompt::appendDigit(const char digit)
{
    if (mEntry.appendDigit(digit))
        refresh();
}

void GuiPasscodePrompt::eraseDigit()
{
    if (mEntry.eraseDigit())
        refresh();
}

void GuiPasscodePrompt::submit()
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

    if (mMode == Mode::Collect || mMode == Mode::CollectNew) {
        CollectedCallback callback {mOnCollected};
        const std::string digits {mEntry.digits()};
        finish([callback, digits] {
            if (callback)
                callback(digits);
        });
        return;
    }

    if (mMode == Mode::VerifyDigits) {
        if (!PasscodeHash::verify(mStoredHash, mEntry.digits())) {
            mEntry.clearEntry();
            mEntry.setStatus(PasscodeEntry::Status::Wrong);
            refresh();
            return;
        }
        CollectedCallback callback {mOnCollected};
        const std::string digits {mEntry.digits()};
        finish([callback, digits] {
            if (callback)
                callback(digits);
        });
        return;
    }

    if (mMode == Mode::Verify) {
        if (!PasscodeHash::verify(mStoredHash, mEntry.digits())) {
            mEntry.clearEntry();
            mEntry.setStatus(PasscodeEntry::Status::Wrong);
            refresh();
            return;
        }
        finish(mOnVerified);
        return;
    }

    std::string stored;
    std::string error;
    if (!PasscodeHash::hash(mEntry.digits(), stored, error)) {
        mEntry.clearEntry();
        mEntry.setStatus(PasscodeEntry::Status::SaveFailed);
        refresh();
        return;
    }
    SavedCallback callback {mOnSaved};
    finish([callback, stored] {
        if (callback)
            callback(stored);
    });
}

void GuiPasscodePrompt::back()
{
    if (mEntry.stepBack()) {
        refresh();
        return;
    }
    cancel();
}

void GuiPasscodePrompt::cancel()
{
    if (!mCancelAllowed)
        return;
    finish(mOnCancelled);
}

void GuiPasscodePrompt::finish(std::function<void()> action)
{
    std::function<void()> callback {std::move(action)};
    delete this;
    if (callback)
        callback();
}

bool GuiPasscodePrompt::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return true;

    if (config->getDeviceId() == DEVICE_KEYBOARD) {
        if (input.type == TYPE_KEY) {
            if (const std::optional<char> digit {PasscodeInput::digitForKey(input.id)}) {
                appendDigit(*digit);
                return true;
            }
            if (input.id == SDLK_BACKSPACE) {
                eraseDigit();
                return true;
            }
            if (input.id == SDLK_RETURN || input.id == SDLK_KP_ENTER) {
                submit();
                return true;
            }
            if (input.id == SDLK_ESCAPE) {
                back();
                return true;
            }
        }
        return true;
    }

    for (const char* action : {"start", "lefttrigger", "back"}) {
        if (!config->isMappedLike(action, input))
            continue;
        switch (PasscodeInput::controlForAction(action)) {
            case PasscodeInput::Control::Submit:
                submit();
                return true;
            case PasscodeInput::Control::Delete:
                eraseDigit();
                return true;
            case PasscodeInput::Control::Back:
                back();
                return true;
            case PasscodeInput::Control::Digit:
            case PasscodeInput::Control::Ignore:
                break;
        }
    }
    for (std::size_t digit {0}; digit < PasscodeInput::sDigitCount; ++digit) {
        if (config->isMappedLike(PasscodeInput::actionsInDigitOrder()[digit], input)) {
            appendDigit(static_cast<char>('0' + digit));
            return true;
        }
    }
    return true;
}

void GuiPasscodePrompt::textInput(const std::string& text, const bool)
{
    for (const char character : text) {
        if (character == '\b')
            eraseDigit();
        else if (character >= '0' && character <= '9')
            appendDigit(character);
    }
}

void GuiPasscodePrompt::render(const glm::mat4& parentTrans)
{
    const glm::mat4 trans {parentTrans * getTransform()};
    const float border {std::max(1.0f, mRenderer->getScreenResolutionModifier())};
    const bool error {mEntry.status() == PasscodeEntry::Status::Mismatch ||
                      mEntry.status() == PasscodeEntry::Status::Wrong};
    const unsigned int boxBorder {error ? mMenuColorRed : mMenuColorSeparators};
    const unsigned int boxFill {mMenuColorButtonFlatUnfocused};

    mBackground.render(trans);
    mRenderer->setMatrix(trans);
    mRenderer->drawRect(0.0f, mDividerY, mSize.x, border, mMenuColorSeparators,
                        mMenuColorSeparators);

    // Entry field outline and fill using the active menu palette.
    mRenderer->drawRect(mRingBoxX, mRingBoxY, mRingBoxWidth, mRingBoxHeight, boxBorder, boxBorder);
    mRenderer->drawRect(mRingBoxX + border, mRingBoxY + border, mRingBoxWidth - border * 2.0f,
                        mRingBoxHeight - border * 2.0f, boxFill, boxFill);
    drawRings(trans, boxFill);

    mTitle->render(trans);
    if (mStep->isVisible())
        mStep->render(trans);
    if (mStatus->isVisible())
        mStatus->render(trans);
}

void GuiPasscodePrompt::drawRings(const glm::mat4& trans, const unsigned int boxFill)
{
    mRenderer->setMatrix(trans);

    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    const bool error {mEntry.status() == PasscodeEntry::Status::Mismatch ||
                      mEntry.status() == PasscodeEntry::Status::Wrong};
    const int digits {static_cast<int>(mEntry.digitCount())};
    const int rings {std::max(sMinimumRings, digits)};
    const int shown {std::min(rings, sMaximumDrawnRings)};

    const float radius {std::round(9.0f * scale)};
    const float diameter {radius * 2.0f};
    float gap {std::round(22.0f * scale)};
    const float available {mRingBoxWidth - 36.0f * scale};
    if (shown > 1 && shown * diameter + (shown - 1) * gap > available)
        gap = std::max(2.0f * scale, (available - shown * diameter) / (shown - 1));
    const float total {shown * diameter + (shown - 1) * gap};
    float x {mRingBoxX + (mRingBoxWidth - total) / 2.0f};
    const float y {mRingBoxY + (mRingBoxHeight - diameter) / 2.0f};
    const float stroke {std::max(2.0f, std::round(2.0f * scale))};
    const unsigned int color {error ? mMenuColorRed : mMenuColorPopupText};

    for (int index {0}; index < shown; ++index) {
        const bool filled {!error && index < digits};
        const glm::mat4 outerTrans {
            glm::translate(trans, glm::vec3 {std::round(x), std::round(y), 0.0f})};
        mRenderer->setMatrix(outerTrans);
        mRenderer->drawRect(0.0f, 0.0f, diameter, diameter, color, color, false, 1.0f, 1.0f,
                            Renderer::BlendFactor::SRC_ALPHA,
                            Renderer::BlendFactor::ONE_MINUS_SRC_ALPHA, radius);
        if (!filled) {
            const float innerDiameter {std::max(2.0f, diameter - stroke * 2.0f)};
            const glm::mat4 innerTrans {glm::translate(
                trans, glm::vec3 {std::round(x + stroke), std::round(y + stroke), 0.0f})};
            mRenderer->setMatrix(innerTrans);
            mRenderer->drawRect(0.0f, 0.0f, innerDiameter, innerDiameter, boxFill, boxFill, false,
                                1.0f, 1.0f, Renderer::BlendFactor::SRC_ALPHA,
                                Renderer::BlendFactor::ONE_MINUS_SRC_ALPHA, innerDiameter / 2.0f);
        }
        x += diameter + gap;
    }
}

void GuiPasscodePrompt::onSizeChanged()
{
    mBackground.fitTo(mSize);
    layout();
}

std::vector<HelpPrompt> GuiPasscodePrompt::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    prompts.emplace_back("up/down/left/right", "");
    prompts.emplace_back("a", "");
    prompts.emplace_back("b", "");
    prompts.emplace_back("x", "");
    prompts.emplace_back("y", "");
    prompts.emplace_back("l", "");
    prompts.emplace_back("r", _("Digit"));
    prompts.emplace_back("start", _("Submit"));
    prompts.emplace_back("lt", _("Delete"));
    if (mCancelAllowed || mEntry.phase() == PasscodeEntry::Phase::Confirm)
        prompts.emplace_back("back", _("Back"));
    return prompts;
}

std::string GuiPasscodePrompt::sceneState() const
{
    const char* mode {"verify"};
    switch (mMode) {
        case Mode::Verify:
            mode = "verify";
            break;
        case Mode::Set:
            mode = "set";
            break;
        case Mode::Collect:
            mode = "collect";
            break;
        case Mode::CollectNew:
            mode = "collect-new";
            break;
        case Mode::VerifyDigits:
            mode = "verify-digits";
            break;
    }
    const char* status {"none"};
    switch (mEntry.status()) {
        case PasscodeEntry::Status::None:
            status = "none";
            break;
        case PasscodeEntry::Status::TooShort:
            status = "too-short";
            break;
        case PasscodeEntry::Status::Mismatch:
            status = "mismatch";
            break;
        case PasscodeEntry::Status::Wrong:
            status = "wrong";
            break;
        case PasscodeEntry::Status::SaveFailed:
            status = "save-failed";
            break;
    }
    const glm::vec2 origin {getOrigin()};
    const int x {static_cast<int>(std::lround(getPosition().x - mSize.x * origin.x))};
    const int y {static_cast<int>(std::lround(getPosition().y - mSize.y * origin.y))};
    const int width {static_cast<int>(std::lround(mSize.x))};
    const int height {static_cast<int>(std::lround(mSize.y))};
    return std::string {"passcode-state="} + mode +
           " phase=" + (mEntry.phase() == PasscodeEntry::Phase::Confirm ? "confirm" : "enter") +
           " count=" + std::to_string(mEntry.digitCount()) + " status=" + status + " card=" +
           std::to_string(x) + "," + std::to_string(y) + " " + std::to_string(width) + "x" +
           std::to_string(height);
}
