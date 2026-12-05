//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiChooserSystemMenu.cpp
//

#include "guis/GuiChooserSystemMenu.h"

#include "Log.h"
#include "Scripting.h"
#include "Window.h"
#include "components/TextComponent.h"
#include "guis/GuiBluetoothSettings.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiSoundSettings.h"
#include "guis/GuiWifiSettings.h"
#include "utils/LocalizationUtil.h"
#include "utils/PlatformUtil.h"

namespace
{
    void addActionRow(GuiSettings& menu,
                      const std::string& label,
                      std::function<void()> action)
    {
        ComponentListRow row;
        row.makeAcceptInputHandler(std::move(action));
        auto text = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                    0xFAFAFAFF);
        text->setSelectable(true);
        row.addElement(text, true);
        menu.addRow(row);
    }

    void addDivider(GuiSettings& menu)
    {
        ComponentListRow row;
        auto text = std::make_shared<TextComponent>("", Font::get(FONT_SIZE_SMALL),
                                                    0xFAFAFAFF);
        text->setSelectable(false);
        row.addElement(text, false);
        menu.addRow(row);
    }

    void addPowerRow(GuiSettings& menu, const std::string& label, const std::string& question,
                     std::function<void()> action)
    {
        Window* window {Window::getInstance()};
        ComponentListRow row;
        row.makeAcceptInputHandler([window, question, action] {
            window->pushGui(new GuiMsgBox(question, _("YES"), action, _("NO"), nullptr));
        });
        auto text = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                    0xFAFAFAFF);
        text->setSelectable(true);
        row.addElement(text, true);
        menu.addRow(row);
    }
} // namespace

GuiChooserSystemMenu::GuiChooserSystemMenu()
    : GuiSettings(_("SYSTEM MENU"))
{
    Window* window {Window::getInstance()};

    addActionRow(*this, _("WI-FI"), [window] { window->pushGui(new GuiWifiSettings()); });
    addActionRow(*this, _("BLUETOOTH"),
                 [window] { window->pushGui(new GuiBluetoothSettings()); });
    addActionRow(*this, _("SOUND SETTINGS"),
                 [window] { window->pushGui(new GuiSoundSettings()); });

    addDivider(*this);

    addPowerRow(*this, _("REBOOT SYSTEM"), _("REALLY REBOOT?"), [] {
        if (Utils::Platform::quitES(Utils::Platform::QuitMode::REBOOT) != 0)
            LOG(LogWarning) << "Couldn't reboot system";
    });
    addPowerRow(*this, _("POWER OFF"), _("REALLY POWER OFF?"), [] {
        if (Utils::Platform::quitES(Utils::Platform::QuitMode::POWEROFF) != 0)
            LOG(LogWarning) << "Couldn't power off system";
    });
#if !defined(__HAIKU__)
    addPowerRow(*this, _("SUSPEND"), _("REALLY SUSPEND?"), [] {
        Scripting::fireEvent("suspend");
        if (Utils::Platform::runSuspendCommand() != 0)
            LOG(LogWarning) << "Couldn't suspend system";
    });
#endif
}
