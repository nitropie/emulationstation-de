//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiDeviceSettings.cpp
//

#include "guis/GuiDeviceSettings.h"

#include "Log.h"
#include "Window.h"
#include "components/TextComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "profiles/ProfileRbac.h"
#include "utils/LocalizationUtil.h"

#include <functional>
#include <memory>
#include <utility>

namespace
{
    constexpr unsigned int sDimTextColor {0x9A9AA8FF};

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

    void addStatusRow(GuiSettings& menu, const std::string& label)
    {
        ComponentListRow row;
        auto text = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                    sDimTextColor);
        text->setSelectable(false);
        row.addElement(text, true);
        menu.addRow(row);
    }

    std::string displayValue(const DeviceSettings::Setting& setting)
    {
        if (setting.type == "bool")
            return setting.value == "true" ? _("ON") : _("OFF");
        return setting.value;
    }

    std::string updateSummary(const DeviceSettings::Setting& setting)
    {
        std::string summary {"Change " + setting.name};
        if (summary.size() > 120)
            summary.resize(120);
        return summary;
    }
} // namespace

GuiDeviceSettings::GuiDeviceSettings()
    : GuiSettings(_("DEVICE SETTINGS"))
    , mWindow {Window::getInstance()}
{
    const ProfileRbac::State rbac {ProfileRbac::current()};

    if (ProfileRbac::canManageGlobalUnprivileged(rbac)) {
        addActionRow(*this, _("GLOBAL SETTINGS"),
                     [this] {
                         mWindow->pushGui(new GuiDeviceSettingsScope(
                             "global_unprivileged", _("GLOBAL SETTINGS")));
                     },
                     mMenuColorPrimary);
    }

    if (ProfileRbac::canManageGlobalPrivileged(rbac)) {
        addActionRow(*this, _("PRIVILEGED SETTINGS"),
                     [this] {
                         mWindow->pushGui(new GuiDeviceSettingsScope(
                             "global_privileged", _("PRIVILEGED SETTINGS")));
                     },
                     mMenuColorPrimary);
        addActionRow(*this, _("DEFAULT PROFILE SEED"),
                     [this] {
                         mWindow->pushGui(new GuiDeviceSettingsScope(
                             "seed_defaults", _("DEFAULT PROFILE SEED")));
                     },
                     mMenuColorPrimary);
    }
}

GuiDeviceSettingsScope::GuiDeviceSettingsScope(std::string scope, std::string title)
    : GuiSettings(std::move(title))
    , mWindow {Window::getInstance()}
    , mScope {std::move(scope)}
{
    if (mScope == "global_privileged") {
        addActionRow(*this, _("CHANGE GUEST PASSCODE"),
                     [this] { changeGuestPasscode(); }, mMenuColorPrimary);
    }

    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    if (!DeviceSettings::readScope(mScope, settings, error)) {
        addStatusRow(*this, error.empty() ? _("THE DEVICE SETTINGS ARE NOT AVAILABLE") : error);
    }
    else if (settings.empty()) {
        addStatusRow(*this, _("NO SETTINGS YET"));
    }
    else {
        for (const DeviceSettings::Setting& setting : settings) {
            // The stored hash is never rendered; the only way to change it is
            // the digits entry, and the supervisor performs the hashing.
            if (setting.name == "GuestPasscodeHash")
                continue;
            const std::string label {setting.name + "   " + displayValue(setting)};
            addActionRow(*this, label,
                         [this, setting] {
                             if (setting.type == "bool")
                                 submitSetting(DeviceSettings::Setting {
                                     setting.name, setting.type,
                                     setting.value == "true" ? "false" : "true"});
                             else
                                 openValueEditor(setting);
                         },
                         mMenuColorPrimary);
        }
    }
    addHistoryRow();
}

void GuiDeviceSettingsScope::addHistoryRow()
{
    addActionRow(*this, _("HISTORY / ROLLBACK"),
                 [this] {
                     mWindow->pushGui(new GuiDeviceSettingsHistory(mScope, _("HISTORY")));
                 },
                 mMenuColorPrimary);
}

void GuiDeviceSettingsScope::openValueEditor(const DeviceSettings::Setting& setting)
{
    mWindow->pushGui(new GuiTextEditKeyboardPopup(
        0.5f, _("SETTING VALUE"), setting.value,
        [this, setting](const std::string& value) {
            submitSetting(DeviceSettings::Setting {setting.name, setting.type, value});
        },
        false));
}

void GuiDeviceSettingsScope::submitSetting(const DeviceSettings::Setting& setting)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::UpdateDeviceSettings;
    request.scope = mScope;
    request.summary = updateSummary(setting);
    request.settings.push_back(SessionAction::Request::Setting {
        setting.name, setting.type, setting.value});
    publish(request);
}

void GuiDeviceSettingsScope::changeGuestPasscode()
{
    mWindow->pushGui(new GuiPasscodePrompt(
        GuiPasscodePrompt::Mode::CollectNew,
        [this](const std::string& digits) {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::UpdateDeviceSettings;
            request.scope = "global_privileged";
            request.summary = "Change Guest passcode";
            request.guestPasscode = digits;
            publish(request);
        },
        [] {}, true));
}

void GuiDeviceSettingsScope::publish(SessionAction::Request& request)
{
    std::string error;
    if (!SessionAction::publish(request, error))
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE SETTING WAS NOT CHANGED") : error));
}

GuiDeviceSettingsHistory::GuiDeviceSettingsHistory(std::string scope, std::string title)
    : GuiSettings(std::move(title))
    , mWindow {Window::getInstance()}
    , mScope {std::move(scope)}
{
    std::vector<DeviceSettings::Revision> revisions;
    std::string error;
    if (!DeviceSettings::readRevisions(mScope, revisions, error)) {
        addStatusRow(*this, error.empty() ? _("THE HISTORY IS NOT AVAILABLE") : error);
        return;
    }
    if (revisions.empty()) {
        addStatusRow(*this, _("NO REVISIONS YET"));
        return;
    }

    DeviceSettings::Revision head;
    std::string headError;
    const bool haveHead {DeviceSettings::readHead(mScope, head, headError)};
    for (const DeviceSettings::Revision& revision : revisions) {
        std::string label {"#" + std::to_string(revision.id) + "  " + revision.summary};
        if (haveHead && revision.id == head.id)
            label += "  " + std::string {_("CURRENT")};
        addActionRow(*this, label, [this, revision] { rollback(revision.id); },
                     mMenuColorPrimary);
    }
}

void GuiDeviceSettingsHistory::rollback(long long revisionId)
{
    mWindow->pushGui(new GuiMsgBox(
        _("ROLL BACK THIS REVISION?"), _("YES"),
        [this, revisionId] { publish(revisionId); }, _("NO"), nullptr));
}

void GuiDeviceSettingsHistory::publish(long long revisionId)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::RollbackDeviceSettings;
    request.scope = mScope;
    request.targetRevisionId = revisionId;
    request.hasTargetRevision = true;
    std::string error;
    if (!SessionAction::publish(request, error))
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE REVISION WAS NOT RESTORED") : error));
}
