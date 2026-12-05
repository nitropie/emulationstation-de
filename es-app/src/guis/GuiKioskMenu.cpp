//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiKioskMenu.cpp
//
//  The minimal menu shown by Start while a kiosk override is active: audio
//  volume and EXIT KIOSK only.
//

#include "guis/GuiKioskMenu.h"

#include "Log.h"
#include "VolumeControl.h"
#include "components/SliderComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "guis/MainMenuFooter.h"
#include "guis/ProfileHeaderStrip.h"
#include "profiles/KioskExit.h"
#include "profiles/ProfileRbac.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"
#include "Window.h"

GuiKioskMenu::GuiKioskMenu()
    : GuiSettings(_("MAIN MENU"), false)
{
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

    ComponentListRow row;
    row.makeAcceptInputHandler([this] { requestExit(); });
    auto exitText = std::make_shared<TextComponent>(_("EXIT KIOSK"), Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary);
    exitText->setSelectable(true);
    row.addElement(exitText, true);
    addRow(row);

    getMenu().setHeader(ProfileHeaderStrip::current(getMenu().getSize().x));
    MainMenuFooter::apply(mVersion, mMenuColorTertiary);
    getMenu().addChild(&mVersion);
    mVersion.setSize(getMenuSize().x, 0.0f);
    mVersion.setPosition(0.0f, getMenuSize().y - mVersion.getSize().y);
}

GuiKioskMenu::~GuiKioskMenu()
{
    // The version is a child of the menu; detach it before this member dies.
    getMenu().removeChild(&mVersion);
}

void GuiKioskMenu::requestExit()
{
    if (!ProfileRbac::canExitKiosk(ProfileRbac::current())) {
        LOG(LogWarning) << "EXIT KIOSK is not available in this session";
        return;
    }

    if (!KioskExit::required()) {
        ProfileRbac::exitKiosk();
        Window* window {mWindow};
        // Unwind to the gamelist; deleting the menu inside the input callback
        // would invalidate the stack.
        window->defer([window] {
            while (window->peekGui() != ViewController::getInstance())
                delete window->peekGui();
        });
        return;
    }

    if (!KioskExit::available()) {
        // Fail closed: without the authoritative hash the gate cannot be
        // satisfied, so kiosk mode stays active.
        mWindow->pushGui(new GuiMsgBox(
            _("KIOSK EXIT IS NOT AVAILABLE: THE PASSCODE IS NOT CONFIGURED")));
        return;
    }

    mWindow->pushGui(new GuiPasscodePrompt(
        KioskExit::hash(),
        [this] {
            ProfileRbac::exitKiosk();
            Window* window {mWindow};
            window->defer([window] {
                while (window->peekGui() != ViewController::getInstance())
                    delete window->peekGui();
            });
        },
        [] {}, true));
}

std::vector<HelpPrompt> GuiKioskMenu::getHelpPrompts()
{
    return {HelpPrompt("up/down", _("choose")), HelpPrompt("a", _("select")),
            HelpPrompt("b", _("close menu")), HelpPrompt("start", _("close menu"))};
}
