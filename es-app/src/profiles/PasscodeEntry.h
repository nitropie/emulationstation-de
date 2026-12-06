//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PasscodeEntry.h
//
//  The ten-button-to-digit mapping and the entry state machine behind
//  GuiPasscodePrompt. Both are pure: the modal supplies the inputs and renders
//  the result, so the mapping and the minimum/mismatch rules can be verified
//  without a window while the headless UI scenarios drive the real modal.
//

#ifndef ES_APP_PROFILES_PASSCODE_ENTRY_H
#define ES_APP_PROFILES_PASSCODE_ENTRY_H

#include <array>
#include <cstddef>
#include <optional>
#include <string>

namespace PasscodeInput
{
    // 0 = L1, 1 = Up, 2 = Down, 3 = Left, 4 = Right, 5 = A, 6 = B, 7 = X,
    // 8 = Y, 9 = R1. The names are the InputConfig actions.
    constexpr std::size_t sDigitCount {10};
    constexpr std::size_t sMinDigits {6};
    constexpr std::size_t sMaxDigits {64};

    // The non-digit controls. ES-DE calls the controller's Select button
    // "back"; the face button "b" is only digit 6.
    enum class Control {
        Ignore,
        Digit,
        Delete,
        Back,
        Submit
    };

    Control controlForAction(const std::string& action);

    const std::array<const char*, sDigitCount>& actionsInDigitOrder();

    // The short gamepad label for the glyph grid: L1, UP, ... R1.
    const char* actionLabel(std::size_t digit);

    std::optional<char> digitForAction(const std::string& action);

    // Keyboard digits 0-9, including the numeric keypad.
    std::optional<char> digitForKey(int keycode);
} // namespace PasscodeInput

// The entry state machine. A set flow requires a second matching entry.
class PasscodeEntry
{
public:
    enum class Phase {
        Enter,
        Confirm
    };

    enum class Status {
        None,
        TooShort,
        Mismatch,
        Wrong,
        SaveFailed
    };

    enum class Submit {
        TooShort,
        Mismatch,
        Continue,
        Complete
    };

    explicit PasscodeEntry(bool confirmRequired);

    bool appendDigit(char digit);
    bool eraseDigit();
    void clearEntry();
    // Confirm -> Enter with both entries cleared. Returns false when there is
    // no confirmation step to step back from.
    bool stepBack();

    Submit submit();

    std::size_t digitCount() const { return mDigits.size(); }
    const std::string& digits() const { return mDigits; }
    Phase phase() const { return mPhase; }
    bool confirmRequired() const { return mConfirmRequired; }
    Status status() const { return mStatus; }
    void setStatus(Status status) { mStatus = status; }

private:
    bool mConfirmRequired {false};
    Phase mPhase {Phase::Enter};
    Status mStatus {Status::None};
    std::string mDigits;
    std::string mFirstDigits;
};

#endif // ES_APP_PROFILES_PASSCODE_ENTRY_H
