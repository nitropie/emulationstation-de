//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiPasscodePrompt.h
//
//  The unified passcode modal. Verify mode checks a passcode against a stored
//  hash; set mode asks for the passcode twice and hands the formatted hash to
//  the caller. The two collection modes never verify or hash locally: the login
//  entry (Collect) hands the digits to the supervisor's login authority, and the
//  first-login entry (CollectNew) sets and confirms them so the supervisor can
//  commit them.
//
//  Digits are entered with the ten gamepad buttons in digit order (L1, Up,
//  Down, Left, Right, A, B, X, Y, R1) or the keyboard digits. L2/Backspace
//  deletes, START/Enter submits and SELECT/Escape goes back: on the
//  confirmation it returns to the first entry, otherwise it cancels. Input
//  hints are shown in the native control bar.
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
    using CollectedCallback = std::function<void(const std::string& passcode)>;

    enum class Mode {
        Verify,
        Set,
        Collect,
        CollectNew,
        VerifyDigits
    };

    GuiPasscodePrompt(std::string storedHash,
                      std::function<void()> onVerified,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    GuiPasscodePrompt(std::string storedHash,
                      CollectedCallback onVerifiedDigits,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    GuiPasscodePrompt(SavedCallback onSaved,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    GuiPasscodePrompt(Mode mode,
                      CollectedCallback onCollected,
                      std::function<void()> onCancelled,
                      bool cancelAllowed = true);

    bool input(InputConfig* config, Input input) override;
    void textInput(const std::string& text, bool pasting = false) override;
    void render(const glm::mat4& parentTrans) override;
    void onSizeChanged() override;
    std::vector<HelpPrompt> getHelpPrompts() override;

    std::string sceneState() const;

private:
    void buildUi();
    void calculateSize();
    void layout();
    void refresh();
    void appendDigit(char digit);
    void eraseDigit();
    void submit();
    void back();
    void cancel();
    void finish(std::function<void()> action);
    void drawRings(const glm::mat4& trans, unsigned int boxFill);

    Renderer* mRenderer;
    BackgroundComponent mBackground;
    Mode mMode {Mode::Verify};
    std::string mStoredHash;
    std::function<void()> mOnVerified;
    CollectedCallback mOnCollected;
    SavedCallback mOnSaved;
    std::function<void()> mOnCancelled;
    bool mCancelAllowed {true};

    PasscodeEntry mEntry {false};

    std::shared_ptr<TextComponent> mTitle;
    std::shared_ptr<TextComponent> mStep;
    std::shared_ptr<TextComponent> mStatus;

    float mDividerY {0.0f};
    float mRingBoxX {0.0f};
    float mRingBoxY {0.0f};
    float mRingBoxWidth {0.0f};
    float mRingBoxHeight {0.0f};
};

#endif // ES_APP_GUIS_GUI_PASSCODE_PROMPT_H
