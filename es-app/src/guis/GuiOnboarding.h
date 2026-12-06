//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOnboarding.h
//
//  The first-boot and chooser self-signup wizard. Uses the native menu dialog
//  for the name step, then opens the shared avatar picker and the unified
//  passcode flow before submitting `nitropie.session-request`.
//

#ifndef ES_APP_GUIS_GUI_ONBOARDING_H
#define ES_APP_GUIS_GUI_ONBOARDING_H

#include "guis/GuiSettings.h"

#include <memory>
#include <string>

class TextComponent;

class GuiOnboarding : public GuiSettings
{
public:
    enum class Purpose {
        // NITROPIE_ONBOARDING=1: the device has no profile and must get its first admin.
        Onboarding,
        // The chooser's `+ New Profile` entry: AllowSelfSignup is enabled.
        Signup
    };

    explicit GuiOnboarding(Purpose purpose);

    std::string sceneState() const;

private:
    void openNameEditor();
    void applyName(const std::string& value);
    void openAvatarPicker();
    void openPasscodeStep();
    void openPasscodePrompt();
    void publish(const std::string& passcode);
    void refreshNameRow();

    Purpose mPurpose {Purpose::Onboarding};
    bool mSubmitted {false};
    std::string mName;
    std::string mSelectedAvatar;
    std::shared_ptr<TextComponent> mNameValue;
};

#endif // ES_APP_GUIS_GUI_ONBOARDING_H
