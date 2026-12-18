//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiAccountsMenu.cpp
//

#include "guis/GuiAccountsMenu.h"

#include "Window.h"
#include "components/SwitchComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiDeviceSettings.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "profiles/AccountSwitch.h"
#include "profiles/DeviceSettingsStore.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/SessionAction.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"

#include <functional>
#include <map>
#include <memory>

namespace
{
    constexpr const char* sDefaultGuestPasscode {"1122343465"};

    std::string valueFor(const std::map<std::string, std::string>& values,
                         const std::string& key,
                         const std::string& fallback)
    {
        const auto found {values.find(key)};
        return found == values.end() ? fallback : found->second;
    }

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
        menu.addRow(row);
    }
} // namespace

GuiAccountsMenu::GuiAccountsMenu()
    : GuiSettings(std::string {_("ACCOUNTS")} + "  " + ViewController::SHIELD_CHAR)
    , mWindow {Window::getInstance()}
{
    const ProfileRbac::State rbac {ProfileRbac::current()};
    if (!ProfileRbac::canManageUsers(rbac)) {
        addWithLabel(_("ONLY AN ADMIN CAN MANAGE ACCOUNTS"),
                     std::make_shared<TextComponent>(_("NOT AVAILABLE"),
                                                     Font::get(FONT_SIZE_SMALL),
                                                     mMenuColorSecondary));
        return;
    }

    ComponentListRow users;
    users.makeAcceptInputHandler([this] { mWindow->pushGui(new GuiDeviceUsers()); });
    users.addElement(std::make_shared<TextComponent>(
                         _("MANAGE USERS"), Font::get(FONT_SIZE_MEDIUM), mMenuColorPrimary),
                     true);
    users.addElement(std::make_shared<TextComponent>(
                         std::to_string(ProfileMode::session().catalog().profiles.size()) + "  ",
                         Font::get(FONT_SIZE_SMALL), mMenuColorSecondary),
                     false);
    users.addElement(getMenu().makeArrow(), false);
    addRow(users);

    std::map<std::string, std::string> values;
    std::vector<DeviceSettings::Setting> rows;
    std::string error;
    if (DeviceSettings::readScope("global_privileged", rows, error)) {
        for (const DeviceSettings::Setting& row : rows)
            values[row.name] = row.value;
    }

    const std::pair<const char*, const char*> toggles[] = {
        {"EnableGuestProfile", "ENABLE GUEST PROFILE"},
        {"AllowSelfSignup", "ALLOW SELF-SIGNUP"},
        {"GuestRequirePasscode", "REQUIRE PASSCODE TO EXIT GUEST"},
    };
    for (const auto& toggle : toggles) {
        ComponentListRow row;
        auto label = std::make_shared<TextComponent>(_(toggle.second),
                                                     Font::get(FONT_SIZE_MEDIUM),
                                                     mMenuColorPrimary);
        label->setSelectable(true);
        row.addElement(label, true);
        const bool value {valueFor(values, toggle.first, "true") == "true"};
        auto control = std::make_shared<SwitchComponent>(value);
        control->setState(value);
        // The requested state is the switch's current state, never a value captured when the
        // menu was built: a second toggle in the same menu must send the opposite request.
        // The callback is stored on the switch itself, so it must not own the switch: a weak
        // reference breaks the switch -> callback -> switch cycle and cannot dangle after the
        // menu (and its switches) is destroyed.
        std::weak_ptr<SwitchComponent> weakControl {control};
        control->setCallback([this, key = std::string {toggle.first}, weakControl] {
            const std::shared_ptr<SwitchComponent> current {weakControl.lock()};
            if (current == nullptr)
                return;
            const bool requested {current->getState()};
            const bool published {submitBool(key, requested)};
            current->setState(AccountSwitch::settled(requested, published, !requested));
        });
        row.addElement(control, false);
        addRow(row);
    }

    addActionRow(*this, _("CHANGE GUEST PASSCODE"), [this] { changeGuestPasscode(); },
                 mMenuColorPrimary);
    addActionRow(*this, _("RESET GUEST PASSCODE TO DEFAULT"),
                 [this] { resetGuestPasscode(); }, mMenuColorPrimary);
    addActionRow(*this, _("HISTORY"), [this] {
        // The unified HISTORY screen opens on the scope this menu owns.
        mWindow->pushGui(new GuiUnifiedHistory("global_privileged"));
    }, mMenuColorPrimary);
    centerMenu(580.0f);
}

bool GuiAccountsMenu::submitBool(const std::string& key, const bool value)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::UpdateDeviceSettings;
    request.scope = "global_privileged";
    request.summary = "Change " + key;
    request.settings.push_back(SessionAction::Request::Setting {key, "bool",
                                                                value ? "true" : "false"});
    std::string error;
    if (!SessionAction::publish(request, error)) {
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE ACCOUNT SETTING WAS NOT CHANGED")
                                                     : error));
        return false;
    }
    return true;
}

void GuiAccountsMenu::changeGuestPasscode()
{
    mWindow->pushGui(new GuiPasscodePrompt(
        GuiPasscodePrompt::Mode::CollectNew,
        [this](const std::string& digits) {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::UpdateDeviceSettings;
            request.scope = "global_privileged";
            request.summary = "Change Guest passcode";
            request.guestPasscode = digits;
            std::string error;
            if (!SessionAction::publish(request, error))
                mWindow->pushGui(new GuiMsgBox(
                    error.empty() ? _("THE GUEST PASSCODE WAS NOT CHANGED") : error));
        },
        [] {}, true));
}

void GuiAccountsMenu::resetGuestPasscode()
{
    mWindow->pushGui(new GuiMsgBox(
        _("RESET THE GUEST PASSCODE TO THE FACTORY DEFAULT?"), _("RESET"),
        [this] {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::UpdateDeviceSettings;
            request.scope = "global_privileged";
            request.summary = "Reset Guest passcode";
            request.guestPasscode = sDefaultGuestPasscode;
            std::string error;
            if (!SessionAction::publish(request, error))
                mWindow->pushGui(new GuiMsgBox(
                    error.empty() ? _("THE GUEST PASSCODE WAS NOT RESET") : error));
        },
        _("CANCEL"), nullptr));
}
