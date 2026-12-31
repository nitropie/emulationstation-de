//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiGuestMenu.cpp
//
//  The minimal Start menu of an ephemeral Guest session.
//

#include "guis/GuiGuestMenu.h"

#include "Log.h"
#include "VolumeControl.h"
#include "Window.h"
#include "components/SliderComponent.h"
#include "components/TextComponent.h"
#include "display/DisplayManager.h"
#include "guis/GuiGraphicsSettings.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "guis/MainMenuFooter.h"
#include "guis/ProfileHeaderStrip.h"
#include "profiles/GuestExit.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileSwitch.h"
#include "profiles/ProfileSwitchUi.h"
#include "utils/LocalizationUtil.h"

#include <cmath>
#include <utility>

GuiGuestMenu::GuiGuestMenu()
    : GuiSettings(_("MAIN MENU"), false)
{
    Window* window {Window::getInstance()};

// TODO: Implement system volume support for macOS and Android.
#if !defined(__APPLE__) && !defined(__ANDROID__) && !defined(__FreeBSD__) && !defined(__HAIKU__)
    VolumeControl volumeControl;
    const int currentVolume {volumeControl.getVolume()};
    auto systemVolume = std::make_shared<SliderComponent>(0.0f, 100.0f, 1.0f, "%");
    systemVolume->setValue(static_cast<float>(currentVolume));
    addWithLabel(_("SYSTEM VOLUME"), systemVolume);
    addSaveFunc([systemVolume, currentVolume] {
        if (static_cast<int>(systemVolume->getValue()) != currentVolume) {
            VolumeControl control;
            control.setVolume(static_cast<int>(std::round(systemVolume->getValue())));
        }
    });
#endif

    if (DisplayManager::hasBackend()) {
        ComponentListRow graphicsRow;
        graphicsRow.makeAcceptInputHandler([this] { mWindow->pushGui(new GuiGraphicsSettings()); });
        auto graphicsText = std::make_shared<TextComponent>(
            _("GRAPHICS SETTINGS"), Font::get(FONT_SIZE_MEDIUM), mMenuColorPrimary);
        graphicsText->setSelectable(true);
        graphicsRow.addElement(graphicsText, true);
        addRow(graphicsRow);
    }

    ComponentListRow row;
    row.makeAcceptInputHandler([this] { requestLogout(); });
    auto logoutText = std::make_shared<TextComponent>(_("LOGOUT"), Font::get(FONT_SIZE_MEDIUM),
                                                      mMenuColorPrimary);
    logoutText->setSelectable(true);
    row.addElement(logoutText, true);
    addRow(row);

    getMenu().setHeader(ProfileHeaderStrip::guest(getMenu().getSize().x));
    MainMenuFooter::apply(mVersion, mMenuColorTertiary);
    getMenu().addChild(&mVersion);
    mVersion.setSize(getMenuSize().x, 0.0f);
    mVersion.setPosition(0.0f, getMenuSize().y - mVersion.getSize().y);

    (void)window;
}

GuiGuestMenu::~GuiGuestMenu()
{
    // The version is a child of the menu; detach it before this member dies.
    getMenu().removeChild(&mVersion);
}

void GuiGuestMenu::requestLogout()
{
    if (!ProfileRbac::canLogout(ProfileRbac::current())) {
        LOG(LogWarning) << "Guest LOGOUT is not available in this session";
        return;
    }

    if (!GuestExit::required()) {
        warnAndSubmit(std::string());
        return;
    }

    if (!GuestExit::available()) {
        // Fail closed: without the authoritative hash the exit gate cannot be
        // satisfied, so the Guest session stays.
        mWindow->pushGui(
            new GuiMsgBox(_("GUEST LOGOUT IS NOT AVAILABLE: THE PASSCODE IS NOT CONFIGURED")));
        return;
    }

    mWindow->pushGui(new GuiPasscodePrompt(
        GuestExit::hash(), [this](const std::string& digits) { warnAndSubmit(digits); }, [] {},
        true));
}

void GuiGuestMenu::warnAndSubmit(const std::string& passcode)
{
    // The digits are held only until the warning is confirmed; they are never
    // written anywhere else and are cleared as soon as the request is written.
    std::string pending {passcode};
    Window* window {mWindow};
    mWindow->pushGui(new GuiMsgBox(
        _("ALL GUEST PROGRESS AND SAVES WILL BE WIPED"), _("CONTINUE"),
        [window, pending]() mutable {
            // The logout refuses while a dialog is open, and deleting the dialog
            // and the menu inside the input callback would invalidate the stack.
            // Unwind first, then request the guarded logout.
            window->defer([window, pending]() mutable {
                while (window->peekGui() != ViewController::getInstance())
                    delete window->peekGui();
                std::string error;
                const bool sent {ProfileSwitch::requestLogout(pending, error)};
                pending.assign(pending.size(), '\0');
                pending.clear();
                if (!sent)
                    window->pushGui(new GuiMsgBox(ProfileSwitchUi::failureText(error)));
            });
        },
        _("CANCEL"), nullptr));
}

std::vector<HelpPrompt> GuiGuestMenu::getHelpPrompts()
{
    return {HelpPrompt("up/down", _("choose")), HelpPrompt("a", _("select")),
            HelpPrompt("b", _("close menu")), HelpPrompt("start", _("close menu"))};
}
