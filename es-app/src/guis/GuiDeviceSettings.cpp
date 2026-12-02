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
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileSession.h"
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
        addActionRow(*this, _("MANAGE USERS"),
                     [this] { mWindow->pushGui(new GuiDeviceUsers()); },
                     mMenuColorPrimary);
        addActionRow(*this, _("FACTORY RESET"),
                     [this] { mWindow->pushGui(new GuiFactoryReset()); },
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

namespace
{
    std::string roleLabel(const std::string& role)
    {
        return role == "admin" ? _("ADMIN") : _("USER");
    }

    std::string userName(const ProfileSession::CatalogEntry& entry)
    {
        return entry.displayName.empty() ? entry.id : entry.displayName;
    }

    int adminCount(const ProfileSession::Catalog& catalog)
    {
        int count {0};
        for (const ProfileSession::CatalogEntry& entry : catalog.profiles) {
            if (entry.role == "admin")
                ++count;
        }
        return count;
    }

    class GuiDeviceUserActions : public GuiSettings
    {
    public:
        GuiDeviceUserActions(ProfileSession::CatalogEntry entry, int admins)
            : GuiSettings(userName(entry) + "   " + roleLabel(entry.role))
            , mWindow {Window::getInstance()}
            , mEntry {std::move(entry)}
            , mAdmins {admins}
        {
            const bool lastAdmin {mEntry.role == "admin" && mAdmins <= 1};
            if (mEntry.role == "user") {
                addActionRow(*this, _("PROMOTE TO ADMIN"),
                             [this] { submitRole("admin"); }, mMenuColorPrimary);
            }
            else if (lastAdmin) {
                addStatusRow(*this, _("THE LAST ADMIN CANNOT BE DEMOTED"));
            }
            else {
                addActionRow(*this, _("DEMOTE TO USER"),
                             [this] { submitRole("user"); }, mMenuColorPrimary);
            }
            if (lastAdmin) {
                addStatusRow(*this, _("THE LAST ADMIN CANNOT BE DELETED"));
            }
            else {
                addActionRow(*this, _("DELETE USER"),
                             [this] { confirmDelete(); }, mMenuColorPrimary);
            }
        }

    private:
        void submitRole(const std::string& role)
        {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::UpdateUserRole;
            request.targetUserId = mEntry.id;
            request.role = role;
            std::string error;
            if (!SessionAction::publish(request, error))
                mWindow->pushGui(new GuiMsgBox(
                    error.empty() ? _("THE ROLE WAS NOT CHANGED") : error));
        }

        void confirmDelete()
        {
            mWindow->pushGui(new GuiMsgBox(
                _("DELETE THIS USER? THEIR PROFILE, SETTINGS AND SAVES WILL BE ERASED"),
                _("YES"), [this] { requestPasscode(); }, _("NO"), nullptr));
        }

        void requestPasscode()
        {
            // The supervisor verifies the admin passcode; the frontend only
            // collects the digits and never sees the stored hash.
            mWindow->pushGui(new GuiPasscodePrompt(
                GuiPasscodePrompt::Mode::Collect,
                [this](const std::string& digits) { submitDelete(digits); }, [] {}, true));
        }

        void submitDelete(const std::string& passcode)
        {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::DeleteUser;
            request.targetUserId = mEntry.id;
            request.passcode = passcode;
            std::string error;
            if (!SessionAction::publish(request, error))
                mWindow->pushGui(new GuiMsgBox(
                    error.empty() ? _("THE USER WAS NOT DELETED") : error));
        }

        Window* mWindow;
        ProfileSession::CatalogEntry mEntry;
        int mAdmins;
    };
} // namespace

GuiDeviceUsers::GuiDeviceUsers()
    : GuiSettings(_("MANAGE USERS"))
    , mWindow {Window::getInstance()}
{
    const ProfileRbac::State rbac {ProfileRbac::current()};
    if (!ProfileRbac::canManageGlobalPrivileged(rbac)) {
        addStatusRow(*this, _("ONLY AN ADMIN CAN MANAGE USERS"));
        return;
    }
    const ProfileSession::Catalog catalog {ProfileMode::session().catalog()};
    if (catalog.profiles.empty()) {
        addStatusRow(*this, _("NO USERS YET"));
        return;
    }
    const int admins {adminCount(catalog)};
    for (const ProfileSession::CatalogEntry& entry : catalog.profiles) {
        addActionRow(*this, userName(entry) + "   " + roleLabel(entry.role),
                     [this, entry, admins] {
                         mWindow->pushGui(new GuiDeviceUserActions(entry, admins));
                     },
                     mMenuColorPrimary);
    }
}

GuiFactoryReset::GuiFactoryReset()
    : GuiSettings(_("FACTORY RESET"))
    , mWindow {Window::getInstance()}
{
    const ProfileRbac::State rbac {ProfileRbac::current()};
    if (!ProfileRbac::canManageGlobalPrivileged(rbac)) {
        addStatusRow(*this, _("ONLY AN ADMIN CAN RESET THE DEVICE"));
        return;
    }
    addStatusRow(*this, _("EVERY PROFILE, SAVE, SETTING AND PAIRING IS ERASED"));
    addStatusRow(*this, _("THE SHARED ROM LIBRARY IS KEPT INTACT"));
    addActionRow(*this, _("RESET THE DEVICE"),
                 [this] { firstConfirm(); }, mMenuColorPrimary);
}

void GuiFactoryReset::firstConfirm()
{
    mWindow->pushGui(new GuiMsgBox(
        _("FACTORY RESET ERASES ALL PROFILES, SAVES, DEVICE SETTINGS AND WIRELESS "
          "PAIRINGS. THE SHARED ROM LIBRARY IS KEPT."),
        _("CONTINUE"), [this] { secondConfirm(); }, _("CANCEL"), nullptr));
}

void GuiFactoryReset::secondConfirm()
{
    mWindow->pushGui(new GuiMsgBox(
        _("THIS CANNOT BE UNDONE. RESET THE DEVICE?"), _("RESET"),
        [this] { requestPasscode(); }, _("CANCEL"), nullptr));
}

void GuiFactoryReset::requestPasscode()
{
    mWindow->pushGui(new GuiPasscodePrompt(
        GuiPasscodePrompt::Mode::Collect,
        [this](const std::string& digits) { submit(digits); }, [] {}, true));
}

void GuiFactoryReset::submit(const std::string& passcode)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::FactoryReset;
    request.passcode = passcode;
    std::string error;
    if (!SessionAction::publish(request, error))
        mWindow->pushGui(new GuiMsgBox(
            error.empty() ? _("THE DEVICE WAS NOT RESET") : error));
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
