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
#include "profiles/ProfileRbac.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"
#include "Window.h"

GuiKioskMenu::GuiKioskMenu()
    : GuiSettings(_("KIOSK"))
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

    ComponentListRow row;
    row.makeAcceptInputHandler([window, this] {
        if (!ProfileRbac::canExitKiosk(ProfileRbac::current())) {
            LOG(LogWarning) << "EXIT KIOSK is not available in this session";
            return;
        }
        ProfileRbac::exitKiosk();
        // Unwind to the gamelist; deleting the menu inside the input callback
        // would invalidate the stack.
        window->defer([window] {
            while (window->peekGui() != ViewController::getInstance())
                delete window->peekGui();
        });
    });
    auto exitText = std::make_shared<TextComponent>(_("EXIT KIOSK"), Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary);
    exitText->setSelectable(true);
    row.addElement(exitText, true);
    addRow(row);
}
