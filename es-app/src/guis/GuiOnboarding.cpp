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
#include "components/TextComponent.h"
#include "guis/GuiAvatarPicker.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/AvatarManifest.h"
#include "profiles/ProfileStateFile.h"
#include "profiles/SessionAction.h"
#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"

#include <cstdlib>

namespace
{
    const char* envOrEmpty(const char* name)
    {
        const char* value {std::getenv(name)};
        return value != nullptr ? value : "";
    }
} // namespace

GuiOnboarding::GuiOnboarding(const Purpose purpose)
    : GuiSettings(_("YOUR NAME"))
    , mPurpose {purpose}
{
    ComponentListRow row;
    row.makeAcceptInputHandler([this] { openNameEditor(); });
    auto label = std::make_shared<TextComponent>(_("NAME"), Font::get(FONT_SIZE_MEDIUM),
                                                 mMenuColorPrimary);
    label->setSelectable(true);
    row.addElement(label, true);
    mNameValue = std::make_shared<TextComponent>("-  ", Font::get(FONT_SIZE_MEDIUM),
                                                 mMenuColorSecondary);
    row.addElement(mNameValue, false);
    row.addElement(getMenu().makeArrow(), false);
    addRow(row);

    centerMenu(560.0f);
}

void GuiOnboarding::refreshNameRow()
{
    if (mNameValue != nullptr)
        mNameValue->setText((mName.empty() ? std::string {"-"} : mName) + "  ");
    getMenu().onSizeChanged();
}

void GuiOnboarding::openNameEditor()
{
    if (mSubmitted)
        return;

    auto ok = [this](const std::string& value) { applyName(value); };
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(0.0f, _("YOUR NAME"), mName, ok, false,
                                                      _("SAVE"), _("SAVE CHANGES?")));
    else
        mWindow->pushGui(new GuiTextEditPopup(_("YOUR NAME"), mName, ok, false, _("SAVE"),
                                              _("SAVE CHANGES?")));
}

void GuiOnboarding::applyName(const std::string& value)
{
    const std::string trimmed {Utils::String::trim(value)};
    if (trimmed.empty()) {
        mWindow->pushGui(new GuiMsgBox(_("A NAME IS REQUIRED")));
        return;
    }
    mName = trimmed;
    refreshNameRow();
    openAvatarPicker();
}

void GuiOnboarding::openAvatarPicker()
{
    std::string error;
    const std::optional<ProfileAvatars::Manifest> manifest {ProfileAvatars::Manifest::load(
        ProfileAvatars::resolveManifestPath(envOrEmpty("NITROPIE_AVATAR_MANIFEST")),
        ProfileState::systemFileOperations(), error)};
    if (!manifest.has_value()) {
        mWindow->pushGui(
            new GuiMsgBox(error.empty() ? _("NO AVATARS ARE AVAILABLE") : error));
        return;
    }
    if (mSelectedAvatar.empty())
        mSelectedAvatar = manifest->defaultId();
    mWindow->pushGui(new GuiAvatarPicker(
        manifest.value(), mSelectedAvatar,
        [this](const std::string& id) {
            mSelectedAvatar = id;
            openPasscodeStep();
        },
        [] {}));
}

void GuiOnboarding::openPasscodeStep()
{
    // Self-signup chooses first; the first admin has no skip and goes straight
    // to the unified prompt in its set-and-confirm mode.
    if (mPurpose == Purpose::Signup) {
        const std::string prompt {
            std::string {_("PROTECT YOUR PROFILE?")} + "\n\n" +
            _("Set a button passcode to require at login or kiosk exit.") + "\n" +
            _("You can add or change this later in Security settings.")};
        // B closes the dialog and returns to the wizard without creating a profile;
        // only SKIP FOR NOW creates the profile without a passcode.
        mWindow->pushGui(new GuiMsgBox(
            prompt, _("SET PASSCODE"), [this] { openPasscodePrompt(); }, _("SKIP FOR NOW"),
            [this] { publish(std::string()); }, "", nullptr, "", nullptr, [] {}));
        return;
    }
    openPasscodePrompt();
}

void GuiOnboarding::openPasscodePrompt()
{
    if (mSubmitted)
        return;
    mWindow->pushGui(new GuiPasscodePrompt(
        GuiPasscodePrompt::Mode::CollectNew,
        [this](const std::string& digits) { publish(digits); },
        [this] { openAvatarPicker(); },
        true));
}

void GuiOnboarding::publish(const std::string& passcode)
{
    if (mSubmitted)
        return;

    if (mName.empty()) {
        mWindow->pushGui(new GuiMsgBox(_("A NAME IS REQUIRED")));
        return;
    }
    if (mSelectedAvatar.empty()) {
        mWindow->pushGui(new GuiMsgBox(_("AN AVATAR IS REQUIRED")));
        return;
    }

    SessionAction::Request request;
    request.kind = mPurpose == Purpose::Onboarding ? SessionAction::Kind::CreateAdmin :
                                                     SessionAction::Kind::CreateUser;
    request.displayName = mName;
    request.avatar = mSelectedAvatar;
    request.passcode = passcode;

    std::string error;
    if (!SessionAction::publish(request, error)) {
        mWindow->pushGui(new GuiMsgBox(error));
        return;
    }
    mSubmitted = true;
    // Close the name dialog immediately so it does not flash before ES-DE exits.
    delete this;
}

std::string GuiOnboarding::sceneState() const
{
    return "onboarding purpose=" +
           std::string {mPurpose == Purpose::Onboarding ? "onboarding" : "signup"} +
           " step=name name=" + (mName.empty() ? "-" : mName) + " avatar=" +
           (mSelectedAvatar.empty() ? "-" : mSelectedAvatar) + " submitted=" +
           (mSubmitted ? "true" : "false");
}
