//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiPasscodePrompt.cpp
//
//  The unified ten-button passcode modal.
//

#include "guis/GuiPasscodePrompt.h"

#include "components/TextComponent.h"
#include "profiles/PasscodeHash.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
    constexpr float sPadding {20.0f};
    constexpr float sRowGap {6.0f};
    constexpr unsigned int sErrorColor {0xFF8A80FF};
    constexpr unsigned int sMutedColor {0xB0B0B8FF};
    constexpr unsigned int sHintColor {0x8A8A92FF};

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
    buildUi(_("ENTER PASSCODE"));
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
    buildUi(_("SET PASSCODE"));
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
    buildUi(_("ENTER PASSCODE"));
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
    buildUi(mode == Mode::CollectNew ? _("SET PASSCODE") : _("ENTER PASSCODE"));
}

void GuiPasscodePrompt::buildUi(const std::string& title)
{
    mTitle = std::make_shared<TextComponent>(title, Font::get(FONT_SIZE_LARGE),
                                             mMenuColorPrimary, ALIGN_CENTER, ALIGN_CENTER);
    mMask = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_LARGE), mMenuColorPrimary,
                                            ALIGN_CENTER, ALIGN_CENTER);
    mStatus = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_SMALL), sErrorColor,
                                              ALIGN_CENTER, ALIGN_CENTER);
    mLegendFirst = std::make_shared<TextComponent>(PasscodeInput::legendLine(0),
                                                   Font::get(FONT_SIZE_SMALL), sMutedColor,
                                                   ALIGN_CENTER, ALIGN_CENTER);
    mLegendSecond = std::make_shared<TextComponent>(PasscodeInput::legendLine(1),
                                                    Font::get(FONT_SIZE_SMALL), sMutedColor,
                                                    ALIGN_CENTER, ALIGN_CENTER);
    mHint = std::make_shared<TextComponent>(
        mCancelAllowed ? _("START/ENTER SUBMIT   SELECT/BACKSPACE DELETE   L2/ESCAPE CANCEL") :
                         _("START/ENTER SUBMIT   SELECT/BACKSPACE DELETE"),
        Font::get(FONT_SIZE_SMALL), sHintColor, ALIGN_CENTER, ALIGN_CENTER);

    addChild(&mBackground);
    addChild(mTitle.get());
    addChild(mMask.get());
    addChild(mStatus.get());
    addChild(mLegendFirst.get());
    addChild(mLegendSecond.get());
    addChild(mHint.get());

    calculateSize();
    setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                (mRenderer->getScreenHeight() - mSize.y) / 2.0f);
    refresh();
}

void GuiPasscodePrompt::calculateSize()
{
    const float padding {std::ceil(sPadding * mRenderer->getScreenWidthModifier())};
    float width {0.0f};
    float height {padding * 2.0f};
    for (const std::shared_ptr<TextComponent>& row :
         {mTitle, mMask, mStatus, mLegendFirst, mLegendSecond, mHint}) {
        width = std::max(width, row->getSize().x);
        height += row->getSize().y + sRowGap;
    }
    height -= sRowGap;

    const float maximum {mRenderer->getScreenWidth() * 0.92f};
    setSize(std::min(std::round(width + padding * 2.0f), std::round(maximum)),
            std::round(height));
}

void GuiPasscodePrompt::layoutRows()
{
    float y {std::ceil(sPadding * mRenderer->getScreenWidthModifier())};
    for (const std::shared_ptr<TextComponent>& row :
         {mTitle, mMask, mStatus, mLegendFirst, mLegendSecond, mHint}) {
        row->setPosition(std::round((mSize.x - row->getSize().x) / 2.0f), std::round(y));
        y += row->getSize().y + sRowGap;
    }
}

void GuiPasscodePrompt::refresh()
{
    if (mMode == Mode::Verify || mMode == Mode::Collect || mMode == Mode::VerifyDigits)
        mTitle->setText(_("ENTER PASSCODE"));
    else if (mEntry.phase() == PasscodeEntry::Phase::Confirm)
        mTitle->setText(_("CONFIRM PASSCODE"));
    else
        mTitle->setText(_("SET PASSCODE"));

    mMask->setText(mEntry.mask());
    mStatus->setText(statusText(mEntry.status()));
    layoutRows();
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
        // The authority owns both checks: it verifies a login and hashes a
        // first-login passcode. The modal only hands over the digits.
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
        const bool verified {PasscodeHash::verify(mStoredHash, mEntry.digits())};
        if (!verified) {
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
    // The modal owns the input while it is open: everything is consumed, so a
    // digit can never leak into the gamelist underneath.
    if (input.value == 0)
        return true;

    if (config->getDeviceId() == DEVICE_KEYBOARD) {
        if (input.type == TYPE_KEY) {
            if (const std::optional<char> digit {PasscodeInput::digitForKey(input.id)}) {
                appendDigit(*digit);
                return true;
            }
        }
        if (config->isMappedTo("a", input)) {
            submit();
            return true;
        }
        if (config->isMappedTo("b", input)) {
            eraseDigit();
            return true;
        }
        if (config->isMappedTo("start", input))
            cancel();
        return true;
    }

    if (config->isMappedTo("start", input)) {
        submit();
        return true;
    }
    if (config->isMappedTo("back", input)) {
        eraseDigit();
        return true;
    }
    if (config->isMappedTo("lefttrigger", input)) {
        cancel();
        return true;
    }
    for (std::size_t digit {0}; digit < PasscodeInput::sDigitCount; ++digit) {
        if (config->isMappedTo(PasscodeInput::actionsInDigitOrder()[digit], input)) {
            appendDigit(static_cast<char>('0' + digit));
            return true;
        }
    }
    return true;
}

void GuiPasscodePrompt::textInput(const std::string& text, const bool)
{
    // USB keyboards type digits as text. Only digits and the backspace sentinel
    // are accepted, so a paste cannot smuggle other characters into the code.
    for (const char character : text) {
        if (character == '\b')
            eraseDigit();
        else if (character >= '0' && character <= '9')
            appendDigit(character);
    }
}

void GuiPasscodePrompt::onSizeChanged()
{
    mBackground.fitTo(mSize);
    layoutRows();
}
