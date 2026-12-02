//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOnboarding.h
//
//  The first-boot wizard and the chooser's self-signup. Both walk the same
//  steps (welcome, name, avatar, passcode) and submit `nitropie.session-request`:
//  create-admin from onboarding (a mandatory six-digit passcode) and create-user
//  from the chooser (an optional passcode the user may skip). The supervisor
//  owns validation, hashing and the new profile; the wizard only collects.
//

#ifndef ES_APP_GUIS_GUI_ONBOARDING_H
#define ES_APP_GUIS_GUI_ONBOARDING_H

#include "GuiComponent.h"
#include "components/ImageComponent.h"
#include "components/TextComponent.h"
#include "profiles/PasscodeEntry.h"

#include <memory>
#include <string>
#include <vector>

class GuiOnboarding : public GuiComponent
{
public:
    enum class Purpose {
        // NITROPIE_ONBOARDING=1: the device has no profile and must get its first admin.
        Onboarding,
        // The chooser's `+ New Profile` entry: AllowSelfSignup is enabled.
        Signup
    };

    explicit GuiOnboarding(Purpose purpose);

    void render(const glm::mat4& parentTrans) override;
    bool input(InputConfig* config, Input input) override;
    void textInput(const std::string& text, bool pasting = false) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

    // The step and focus state as one line, for the native UI test driver.
    std::string sceneState() const;

private:
    enum class Step { Welcome, Name, Avatar, Passcode };

    void loadManifest();
    void buildTiles();
    void layoutRows();
    void refresh();
    void openNameEditor();
    void applyName(const std::string& value);
    void advance();
    void back();
    void activateWelcome();
    void submitPasscode();
    void skipPasscode();
    void publish(const std::string& passcode);
    void confirmPower(bool shutdown);
    void executePowerAction(bool shutdown);
    void setMessage(const std::string& text);
    int welcomeItemCount() const;
    int avatarCount() const;
    float scale() const;
    float tileSize() const;
    float tileGap() const;
    glm::vec2 tilePosition(int index) const;
    float welcomeItemTop(int index) const;
    std::string avatarId() const;

    Purpose mPurpose {Purpose::Onboarding};
    Step mStep {Step::Welcome};
    bool mPowerActionsEnabled {false};
    bool mSubmitted {false};
    std::string mName;
    std::string mSelectedAvatar;
    int mWelcomeFocus {0};
    int mAvatarFocus {0};
    std::string mManifestError;

    // Manifest data, copied from NITROPIE_AVATAR_MANIFEST at construction.
    std::string mManifestDirectory;
    std::string mManifestDefault;
    std::vector<std::string> mAvatarIds;
    std::vector<std::string> mAvatarFiles;
    std::vector<std::string> mAvatarLabels;

    PasscodeEntry mEntry {true};

    float mWidth {1280.0f};
    float mHeight {720.0f};

    std::shared_ptr<TextComponent> mTitle;
    std::shared_ptr<TextComponent> mBody;
    std::shared_ptr<TextComponent> mNameRow;
    std::shared_ptr<TextComponent> mAvatarLabel;
    std::shared_ptr<TextComponent> mAvatarName;
    std::shared_ptr<TextComponent> mMask;
    std::shared_ptr<TextComponent> mStatus;
    std::shared_ptr<TextComponent> mLegendFirst;
    std::shared_ptr<TextComponent> mLegendSecond;
    std::shared_ptr<TextComponent> mMessage;
    std::shared_ptr<TextComponent> mHint;
    std::shared_ptr<TextComponent> mWelcomeStart;
    std::shared_ptr<TextComponent> mWelcomeShutdown;
    std::shared_ptr<TextComponent> mWelcomeReboot;
    std::vector<std::shared_ptr<ImageComponent>> mTiles;
};

#endif // ES_APP_GUIS_GUI_ONBOARDING_H
