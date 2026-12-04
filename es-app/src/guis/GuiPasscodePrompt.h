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
//  confirmation it returns to the first entry, otherwise it cancels. The card
//  has a fixed height and draws the entry as rings, so states never jump.
//

#ifndef ES_APP_GUIS_GUI_PASSCODE_PROMPT_H
#define ES_APP_GUIS_GUI_PASSCODE_PROMPT_H

#include "GuiComponent.h"
#include "components/ImageComponent.h"
#include "profiles/PasscodeEntry.h"

#include <array>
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
    void render(const glm::mat4& parentTrans) override;
    void onSizeChanged() override;
    std::vector<HelpPrompt> getHelpPrompts() override;

    // The UI test driver reads the state instead of the (drawn) rings.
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
    void drawRings(const glm::mat4& trans);
    void drawCircle(const glm::mat4& trans, float centerX, float centerY, float radius,
                    float thickness, bool filled, unsigned int color);
    void drawArc(const glm::mat4& trans, float centerX, float centerY, float radius, float from,
                 float to, float thickness, unsigned int color);
    void drawRounded(const glm::mat4& trans, float x, float y, float width, float height,
                     float radius, unsigned int fill, unsigned int border);

    Renderer* mRenderer;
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
    std::array<std::shared_ptr<ImageComponent>, PasscodeInput::sDigitCount> mGlyphs;

    // The ring box and the status row keep their height in every state.
    float mRingBoxX {0.0f};
    float mRingBoxY {0.0f};
    float mRingBoxWidth {0.0f};
    float mRingBoxHeight {0.0f};
    std::array<glm::vec2, PasscodeInput::sDigitCount> mGlyphCenters;
    float mHairlineY {0.0f};
};

#endif // ES_APP_GUIS_GUI_PASSCODE_PROMPT_H
