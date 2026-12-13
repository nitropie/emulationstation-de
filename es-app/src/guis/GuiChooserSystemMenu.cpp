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
#include "profiles/SessionAction.h"
#include "utils/LocalizationUtil.h"
#include "utils/PlatformUtil.h"

namespace
{
    // A connectivity row; the arrow shows that it opens a screen.
    void addActionRow(GuiSettings& menu,
                      const std::string& label,
                      std::function<void()> action,
                      const unsigned int color)
    {
        ComponentListRow row;
        row.makeAcceptInputHandler(std::move(action));
        auto text = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM), color);
        text->setSelectable(true);
        row.addElement(text, true);
        row.addElement(menu.getMenu().makeArrow(), false);
        menu.addRow(row);
    }

    void addPowerRow(GuiSettings& menu,
                     const std::string& label,
                     const std::string& question,
                     std::function<void()> action,
                     const unsigned int color)
    {
        Window* window {Window::getInstance()};
        ComponentListRow row;
        row.makeAcceptInputHandler([window, question, action] {
            window->pushGui(new GuiMsgBox(question, _("YES"), action, _("NO"), nullptr));
        });
        auto text = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM), color);
        text->setSelectable(true);
        row.addElement(text, true);
        menu.addRow(row);
    }
} // namespace

GuiChooserSystemMenu::GuiChooserSystemMenu()
    : GuiSettings(_("SYSTEM MENU"))
{
    Window* window {Window::getInstance()};

    addActionRow(*this, _("WI-FI"), [window] { window->pushGui(new GuiWifiSettings()); },
                 mMenuColorPrimary);
    addActionRow(*this, _("BLUETOOTH"),
                 [window] { window->pushGui(new GuiBluetoothSettings()); }, mMenuColorPrimary);
    addActionRow(*this, _("SOUND SETTINGS"),
                 [window] { window->pushGui(new GuiSoundSettings()); }, mMenuColorPrimary);

    // The list's own row separators keep the connectivity and power groups apart; an empty row
    // between them only wastes space.

    addPowerRow(*this, _("REBOOT SYSTEM"), _("REALLY REBOOT?"), [window] {
        if (SessionAction::isAvailable()) {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::Power;
            request.powerAction = "reboot";
            std::string error;
            if (!SessionAction::publish(request, error))
                window->pushGui(new GuiMsgBox(
                    error.empty() ? _("COULDN'T REBOOT SYSTEM") : error));
            return;
        }
        if (Utils::Platform::quitES(Utils::Platform::QuitMode::REBOOT) != 0) {
            LOG(LogWarning) << "Couldn't reboot system";
        }
    }, mMenuColorPrimary);
    addPowerRow(*this, _("POWER OFF"), _("REALLY POWER OFF?"), [window] {
        if (SessionAction::isAvailable()) {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::Power;
            request.powerAction = "poweroff";
            std::string error;
            if (!SessionAction::publish(request, error))
                window->pushGui(new GuiMsgBox(
                    error.empty() ? _("COULDN'T POWER OFF SYSTEM") : error));
            return;
        }
        if (Utils::Platform::quitES(Utils::Platform::QuitMode::POWEROFF) != 0) {
            LOG(LogWarning) << "Couldn't power off system";
        }
    }, mMenuColorPrimary);
#if !defined(__HAIKU__)
    addPowerRow(*this, _("SUSPEND"), _("REALLY SUSPEND?"), [window] {
        Scripting::fireEvent("suspend");
        if (SessionAction::isAvailable()) {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::Power;
            request.powerAction = "suspend";
            std::string error;
            if (!SessionAction::publish(request, error))
                window->pushGui(new GuiMsgBox(
                    error.empty() ? _("COULDN'T SUSPEND SYSTEM") : error));
            return;
        }
        if (Utils::Platform::runSuspendCommand() != 0) {
            LOG(LogWarning) << "Couldn't suspend system";
        }
    }, mMenuColorPrimary);
#endif
}
