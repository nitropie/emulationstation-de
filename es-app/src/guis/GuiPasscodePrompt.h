//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiPasscodePrompt.h
//
//  The unified ten-button passcode modal. Verify mode checks a passcode
//  against a stored hash; set mode asks for the passcode twice and hands the
//  formatted hash to the caller. The two collection modes never verify or hash
//  locally: the login entry (Collect) hands the digits to the supervisor's
//  login authority, and the first-login entry (CollectNew) sets and confirms
//  them so the supervisor can commit them. The display is masked, the legend
//  shows the ten gamepad buttons, Start/Enter submits, Select/Backspace deletes
//  and L2/Escape cancels where the caller allows it.
//

#ifndef ES_APP_GUIS_GUI_PASSCODE_PROMPT_H
#define ES_APP_GUIS_GUI_PASSCODE_PROMPT_H

#include "GuiComponent.h"
#include "components/BackgroundComponent.h"
#include "profiles/PasscodeEntry.h"

#include <functional>
#include <memory>
#include <string>

class Renderer;
class TextComponent;

class GuiPasscodePrompt : public GuiComponent
{
public:
    using SavedCallback = std::function<void(const std::string& storedHash)>;
    // Collection modes hand the plain digits to the authority. The supervisor
    // owns verification and hashing; nothing is compared locally.
    using CollectedCallback = std::function<void(const std::string& passcode)>;

    enum class Mode {
        Verify,
        Set,
        // One entry, no verification: the chooser's login passcode.
        Collect,
        // Set and confirm, no hashing: the first-login passcode.
        CollectNew,
        // Verify against a stored hash and hand the verified digits to the
        // caller (the Guest exit needs them for the warning's confirm step).
        VerifyDigits
    };

    // Verifies the entry against an existing stored hash.
    GuiPasscodePrompt(std::string storedHash,
                      std::function<void()> onVerified,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    // Verifies the entry against an existing stored hash and then hands the
    // verified digits to the caller.
    GuiPasscodePrompt(std::string storedHash,
                      CollectedCallback onVerifiedDigits,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    // Set and confirm; the confirmed entry is hashed and passed to the caller.
    GuiPasscodePrompt(SavedCallback onSaved,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    // Collect and hand the plain digits to the caller. The mode has to be named
    // explicitly because both callbacks share one signature.
    GuiPasscodePrompt(Mode mode,
                      CollectedCallback onCollected,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    bool input(InputConfig* config, Input input) override;
    void textInput(const std::string& text, bool pasting = false) override;
    void onSizeChanged() override;

private:
    void buildUi(const std::string& title);
    void calculateSize();
    void layoutRows();
    void refresh();
    void appendDigit(char digit);
    void eraseDigit();
    void submit();
    void cancel();
    void finish(std::function<void()> action);

    Renderer* mRenderer;
    Mode mMode {Mode::Verify};
    std::string mStoredHash;
    std::function<void()> mOnVerified;
    CollectedCallback mOnCollected;
    SavedCallback mOnSaved;
    std::function<void()> mOnCancelled;
    bool mCancelAllowed {true};

    PasscodeEntry mEntry {false};

    BackgroundComponent mBackground;
    std::shared_ptr<TextComponent> mTitle;
    std::shared_ptr<TextComponent> mMask;
    std::shared_ptr<TextComponent> mStatus;
    std::shared_ptr<TextComponent> mLegendFirst;
    std::shared_ptr<TextComponent> mLegendSecond;
    std::shared_ptr<TextComponent> mHint;
};

#endif // ES_APP_GUIS_GUI_PASSCODE_PROMPT_H
