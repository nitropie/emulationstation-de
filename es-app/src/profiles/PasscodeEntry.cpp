//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PasscodeEntry.cpp
//
//  The ten-button-to-digit mapping and the passcode entry state machine.
//

#include "profiles/PasscodeEntry.h"

#include <SDL2/SDL_keycode.h>

namespace
{
    // UTF-8 for U+2022 BULLET, the masked digit.
    constexpr const char* sBullet {"\xE2\x80\xA2"};

    constexpr std::array<const char*, PasscodeInput::sDigitCount> sActions {
        "leftshoulder", "up", "down", "left", "right", "a", "b", "x", "y", "rightshoulder"};

    constexpr std::array<const char*, PasscodeInput::sDigitCount> sLabels {
        "L1", "UP", "DOWN", "LEFT", "RIGHT", "A", "B", "X", "Y", "R1"};
} // namespace

namespace PasscodeInput
{
    const std::array<const char*, sDigitCount>& actionsInDigitOrder()
    {
        return sActions;
    }

    const char* actionLabel(const std::size_t digit)
    {
        return digit < sLabels.size() ? sLabels[digit] : "";
    }

    std::optional<char> digitForAction(const std::string& action)
    {
        for (std::size_t digit {0}; digit < sActions.size(); ++digit) {
            if (action == sActions[digit])
                return static_cast<char>('0' + digit);
        }
        return std::nullopt;
    }

    std::optional<char> digitForKey(const int keycode)
    {
        // SDL's keypad keycodes are not contiguous in digit order, so the
        // twenty digit keys are listed explicitly.
        switch (keycode) {
            case SDLK_0:
                return '0';
            case SDLK_1:
                return '1';
            case SDLK_2:
                return '2';
            case SDLK_3:
                return '3';
            case SDLK_4:
                return '4';
            case SDLK_5:
                return '5';
            case SDLK_6:
                return '6';
            case SDLK_7:
                return '7';
            case SDLK_8:
                return '8';
            case SDLK_9:
                return '9';
            case SDLK_KP_0:
                return '0';
            case SDLK_KP_1:
                return '1';
            case SDLK_KP_2:
                return '2';
            case SDLK_KP_3:
                return '3';
            case SDLK_KP_4:
                return '4';
            case SDLK_KP_5:
                return '5';
            case SDLK_KP_6:
                return '6';
            case SDLK_KP_7:
                return '7';
            case SDLK_KP_8:
                return '8';
            case SDLK_KP_9:
                return '9';
            default:
                return std::nullopt;
        }
    }

    std::string legendLine(const std::size_t line)
    {
        std::string text;
        const std::size_t first {line == 0 ? 0 : 5};
        const std::size_t last {line == 0 ? 5 : 10};
        for (std::size_t digit {first}; digit < last; ++digit) {
            if (!text.empty())
                text += "    ";
            text += static_cast<char>('0' + digit);
            text += ' ';
            text += sLabels[digit];
        }
        return text;
    }

    std::string masked(const std::size_t digits)
    {
        std::string text;
        text.reserve(digits * 3);
        for (std::size_t index {0}; index < digits; ++index)
            text += sBullet;
        return text;
    }
} // namespace PasscodeInput

PasscodeEntry::PasscodeEntry(const bool confirmRequired)
    : mConfirmRequired {confirmRequired}
{
}

bool PasscodeEntry::appendDigit(const char digit)
{
    if (digit < '0' || digit > '9')
        return false;
    if (mDigits.size() >= PasscodeInput::sMaxDigits)
        return false;
    mDigits.push_back(digit);
    mStatus = Status::None;
    return true;
}

bool PasscodeEntry::eraseDigit()
{
    if (mDigits.empty())
        return false;
    mDigits.pop_back();
    mStatus = Status::None;
    return true;
}

void PasscodeEntry::clearEntry()
{
    mDigits.clear();
}

PasscodeEntry::Submit PasscodeEntry::submit()
{
    if (mDigits.size() < PasscodeInput::sMinDigits) {
        mStatus = Status::TooShort;
        return Submit::TooShort;
    }

    if (!mConfirmRequired) {
        mStatus = Status::None;
        return Submit::Complete;
    }

    if (mPhase == Phase::Enter) {
        mFirstDigits = mDigits;
        mDigits.clear();
        mPhase = Phase::Confirm;
        mStatus = Status::None;
        return Submit::Continue;
    }

    if (mDigits != mFirstDigits) {
        mDigits.clear();
        mStatus = Status::Mismatch;
        return Submit::Mismatch;
    }

    mStatus = Status::None;
    return Submit::Complete;
}
