//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiDeviceSettings.cpp
//

#include "guis/GuiDeviceSettings.h"

#include "Log.h"
#include "Window.h"
#include "components/ImageComponent.h"
#include "CollectionSystemsManager.h"
#include "FileData.h"
#include "FileFilterIndex.h"
#include "SystemData.h"
#include "components/ComponentList.h"
#include "components/OptionListComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiHistory.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiPasscodePrompt.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "profiles/AvatarManifest.h"
#include "UIModeController.h"
#include "ThemeData.h"
#include "profiles/HistoryRefreshApply.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileRecordKey.h"
#include "profiles/ProfileSession.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/SessionAction.h"
#include "utils/FileSystemUtil.h"
#include "views/ViewController.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <ctime>
#include <functional>
#include <memory>
#include <set>
#include <utility>

namespace
{
    struct MenuPalette : GuiComponent {
        static unsigned int secondary() { return mMenuColorSecondary; }
        static unsigned int badgeBg() { return mMenuColorButtonFlatUnfocused; }
    };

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
                                                    MenuPalette::secondary());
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
                             "defaults", _("DEFAULT PROFILE SEED")));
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
                 [this] { mWindow->pushGui(new GuiUnifiedHistory(mScope)); },
                 mMenuColorPrimary);
}

void GuiDeviceSettingsScope::openValueEditor(const DeviceSettings::Setting& setting)
{
    mWindow->pushGui(new GuiTextEditKeyboardPopup(
        0.0f, _("SETTING VALUE"), setting.value,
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
    std::string relativeTime(const std::string& createdAt)
    {
        if (createdAt.size() < 16 || createdAt[10] != 'T')
            return createdAt;
        std::tm when {};
        if (sscanf(createdAt.c_str(), "%d-%d-%dT%d:%d", &when.tm_year, &when.tm_mon,
                   &when.tm_mday, &when.tm_hour, &when.tm_min) != 5)
            return createdAt;
        when.tm_year -= 1900;
        when.tm_mon -= 1;
        std::time_t stamp {timegm(&when)};
        std::time_t now {std::time(nullptr)};
        std::tm localNow {};
        localtime_r(&now, &localNow);
        std::tm localWhen {};
        localtime_r(&stamp, &localWhen);
        char clock[8];
        std::strftime(clock, sizeof(clock), "%H:%M", &localWhen);
        if (localWhen.tm_year == localNow.tm_year && localWhen.tm_yday == localNow.tm_yday)
            return std::string {_("Today")} + " " + clock;
        std::tm yesterday {localNow};
        yesterday.tm_mday -= 1;
        std::mktime(&yesterday);
        if (localWhen.tm_year == yesterday.tm_year && localWhen.tm_yday == yesterday.tm_yday)
            return std::string {_("Yesterday")} + " " + clock;
        char date[16];
        std::strftime(date, sizeof(date), "%Y-%m-%d", &localWhen);
        return std::string {date} + " " + clock;
    }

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
        GuiDeviceUserActions(ProfileSession::CatalogEntry entry,
                             int admins,
                             std::function<void()> onChanged)
            : GuiSettings(titleFor(entry))
            , mWindow {Window::getInstance()}
            , mEntry {std::move(entry)}
            , mAdmins {admins}
            , mOnChanged {std::move(onChanged)}
        {
            buildRows();
        }

    private:
        static std::string titleFor(const ProfileSession::CatalogEntry& entry)
        {
            return userName(entry) +
                   (entry.role == "admin" ? "  " + ViewController::SHIELD_CHAR : "");
        }

        void buildRows()
        {
            const bool lastAdmin {mEntry.role == "admin" && mAdmins <= 1};
            if (mEntry.role == "user") {
                addActionRow(*this, _("PROMOTE TO ADMIN"),
                             [this] { submitRole("admin"); }, mMenuColorPrimary);
            }
            else if (lastAdmin) {
                addStatusRow(*this, std::string {_("THE LAST ADMIN CANNOT BE DEMOTED")} +
                                        "  \uf023");
            }
            else {
                addActionRow(*this, _("DEMOTE TO USER"),
                             [this] { submitRole("user"); }, mMenuColorPrimary);
            }
            if (lastAdmin) {
                addStatusRow(*this, std::string {_("THE LAST ADMIN CANNOT BE DELETED")} +
                                        "  \uf023");
            }
            else {
                addActionRow(*this, _("DELETE USER"),
                             [this] { confirmDelete(); }, mMenuColorPrimary);
            }
            centerMenu(lastAdmin ? 530.0f : 460.0f);
        }

        void rebuild()
        {
            getMenu().setTitle(titleFor(mEntry), Font::get(FONT_SIZE_LARGE));
            getMenu().getList()->clearRows();
            buildRows();
            getMenu().getList()->refreshCursor();
        }

        void submitRole(const std::string& role)
        {
            SessionAction::Request request;
            request.kind = SessionAction::Kind::UpdateUserRole;
            request.targetUserId = mEntry.id;
            request.role = role;
            std::string error;
            if (!SessionAction::publish(request, error)) {
                mWindow->pushGui(new GuiMsgBox(
                    error.empty() ? _("THE ROLE WAS NOT CHANGED") : error));
                return;
            }
            if (ProfileMode::refreshCatalog()) {
                const ProfileSession::Catalog& catalog {ProfileMode::session().catalog()};
                mAdmins = adminCount(catalog);
                for (const ProfileSession::CatalogEntry& entry : catalog.profiles) {
                    if (entry.id == mEntry.id) {
                        mEntry = entry;
                        break;
                    }
                }
            }
            else {
                if (mEntry.role != role)
                    mAdmins += (role == "admin" ? 1 : -1);
                mEntry.role = role;
            }
            if (mOnChanged)
                mOnChanged();
            rebuild();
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
            if (!SessionAction::publish(request, error)) {
                mWindow->pushGui(new GuiMsgBox(
                    error.empty() ? _("THE USER WAS NOT DELETED") : error));
                return;
            }
            if (mEntry.id != ProfileMode::session().profileId()) {
                ProfileMode::refreshCatalog();
                if (mOnChanged)
                    mOnChanged();
                delete this;
            }
        }

        Window* mWindow;
        ProfileSession::CatalogEntry mEntry;
        int mAdmins;
        std::function<void()> mOnChanged;
    };
} // namespace

GuiDeviceUsers::GuiDeviceUsers()
    : GuiSettings(std::string {_("MANAGE USERS")} + "  " + ViewController::SHIELD_CHAR)
    , mWindow {Window::getInstance()}
{
    buildRows();
}

void GuiDeviceUsers::buildRows()
{
    const ProfileRbac::State rbac {ProfileRbac::current()};
    if (!ProfileRbac::canManageGlobalPrivileged(rbac)) {
        addStatusRow(*this, _("ONLY AN ADMIN CAN MANAGE USERS"));
        centerMenu(520.0f);
        return;
    }
    const ProfileSession::Catalog catalog {ProfileMode::session().catalog()};
    if (catalog.profiles.empty()) {
        addStatusRow(*this, _("NO USERS YET"));
        centerMenu(520.0f);
        return;
    }
    const int admins {adminCount(catalog)};
    for (const ProfileSession::CatalogEntry& entry : catalog.profiles) {
        ComponentListRow row;
        row.makeAcceptInputHandler([this, entry, admins] {
            mWindow->pushGui(new GuiDeviceUserActions(entry, admins, [this] { rebuild(); }));
        });
        if (const auto* manifest = ProfileMode::manifest()) {
            auto avatar = std::make_shared<ImageComponent>();
            const float size {Font::get(FONT_SIZE_MEDIUM)->getHeight() * 0.7f};
            avatar->setImage(manifest->pathFor(manifest->displayFor(entry.avatar)));
            avatar->setResize(size, size);
            row.addElement(avatar, false);
        }
        auto name = std::make_shared<TextComponent>(
            "  " + userName(entry) + (entry.role == "admin" ?
                                         "  " + roleLabel(entry.role) + "  " +
                                             ViewController::SHIELD_CHAR :
                                         ""),
            Font::get(FONT_SIZE_MEDIUM), mMenuColorPrimary);
        name->setSelectable(true);
        row.addElement(name, true);
        row.addElement(getMenu().makeArrow(), false);
        addRow(row);
    }
    centerMenu(520.0f);
}

void GuiDeviceUsers::rebuild()
{
    getMenu().getList()->clearRows();
    buildRows();
    getMenu().getList()->refreshCursor();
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
        ComponentListRow row;
        row.makeAcceptInputHandler([this, revision] { rollback(revision.id); });
        auto summary = std::make_shared<TextComponent>(revision.summary,
                                                       Font::get(FONT_SIZE_MEDIUM),
                                                       mMenuColorPrimary);
        summary->setSelectable(true);
        row.addElement(summary, true);
        if (haveHead && revision.id == head.id) {
            auto current = std::make_shared<TextComponent>(_("CURRENT"),
                                                           Font::get(FONT_SIZE_SMALL),
                                                           mMenuColorSecondary);
            current->setSelectable(false);
            row.addElement(current, false);
        }
        auto when = std::make_shared<TextComponent>(relativeTime(revision.createdAt),
                                                    Font::get(FONT_SIZE_SMALL),
                                                    mMenuColorSecondary);
        when->setSelectable(false);
        row.addElement(when, false);
        addRow(row);
    }
}

void GuiDeviceSettingsHistory::rollback(long long revisionId)
{
    const std::string prompt {
        std::string {_("RESTORE REVISION?")} + "\n\n" +
        _("Restore this scope from the selected revision?\nA new revision will be recorded in History.")};
    mWindow->pushGui(new GuiMsgBox(
        prompt, _("RESTORE"), [this, revisionId] { publish(revisionId); }, _("CANCEL"), nullptr));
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

GuiUnifiedHistory::GuiUnifiedHistory(std::string initialScope)
    : GuiSettings {_("HISTORY")}
    , mWindow {Window::getInstance()}
    , mScope {std::move(initialScope)}
{
    // Needed for GuiSettings::save() to run the carried needs-flags on close.
    addSaveFunc([] {});
    std::string error;
    if (!ProfileMode::flushForHistory(error) && !error.empty())
        addStatusRow(*this, error);
    buildRows();
    centerMenu(620.0f);
}

namespace
{
    void addHistoryTimestamp(ComponentListRow& row,
                             const std::string& time,
                             const bool isHead,
                             const unsigned int color)
    {
        auto when = std::make_shared<TextComponent>("  " + time, Font::get(FONT_SIZE_SMALL), color);
        when->setSelectable(false);
        row.addElement(when, false);
        if (!isHead)
            return;

        auto current = std::make_shared<TextComponent>(
            "  " + std::string {_("CURRENT")} + "  ", Font::get(FONT_SIZE_SMALL), color);
        current->setSelectable(false);
        current->setBackgroundColor(MenuPalette::badgeBg());
        current->setBackgroundCornerRadius(0.0f);
        current->setRenderBackground(true);
        auto gap = std::make_shared<TextComponent>("  ", Font::get(FONT_SIZE_SMALL), color);
        gap->setSelectable(false);
        row.addElement(gap, false);
        row.addElement(current, false, false);
    }
}

namespace
{
    std::string unifiedShortSummary(const std::string& text)
    {
        std::string result {text};
        std::replace(result.begin(), result.end(), '\n', ' ');
        return result;
    }

    FileData* unifiedFindGame(SystemData* system, const std::string& path)
    {
        for (FileData* file : system->getRootFolder()->getFilesRecursive(GAME)) {
            bool contains {false};
            const std::string relative {Utils::FileSystem::removeCommonPath(
                file->getPath(), system->getRootFolder()->getPath(), contains)};
            if (contains && relative == path)
                return file;
        }
        return nullptr;
    }
} // namespace

void GuiUnifiedHistory::buildProfileRows()
{
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr) {
        addStatusRow(*this, _("THE PROFILE IS NOT USABLE"));
        return;
    }
    auto filterRow = std::make_shared<OptionListComponent<std::string>>(_("FILTER"), false);
    filterRow->add(_("ALL"), "all", mFilter == Filter::all);
    filterRow->add(_("UI"), "ui", mFilter == Filter::ui);
    filterRow->add(_("PROFILE"), "profile", mFilter == Filter::profile);
    filterRow->add(_("SYSTEMS"), "systems", mFilter == Filter::systems);
    filterRow->add(_("GAMES"), "games", mFilter == Filter::games);
    filterRow->setCallback([this](const std::string& value) {
        Filter next {Filter::all};
        if (value == "ui")
            next = Filter::ui;
        else if (value == "profile")
            next = Filter::profile;
        else if (value == "systems")
            next = Filter::systems;
        else if (value == "games")
            next = Filter::games;
        mPendingFilter = next;
        mFilterPending = true;
    });
    addWithLabel(_("FILTER"), filterRow);

    const std::vector<RevisionRecord> rows {revisions->listRecent(
        profileFilter(), static_cast<std::size_t>(mPages) * 50, std::nullopt)};
    mHasOlder = static_cast<int>(rows.size()) == mPages * 50;
    for (const RevisionRecord& record : rows) {
        const RevisionRecord copy {record};
        const auto head {revisions->getActiveHead(record.scope, record.scopeKey)};
        const bool isHead {head && head->revId == record.revId};
        std::string text {unifiedShortSummary(record.summary) + "  " +
                          profileScopeLabel(record)};
        if (!record.label.empty())
            text += "  [" + record.label + "]";
        if (record.pinned)
            text += "  " + _("PINNED");
        text += "  " + GuiHistory::sourceLabel(record.source);
        ComponentListRow row;
        auto summary = std::make_shared<TextComponent>(text, Font::get(FONT_SIZE_MEDIUM),
                                                       mMenuColorPrimary);
        summary->setSelectable(true);
        row.addElement(summary, true);
        addHistoryTimestamp(row, GuiHistory::formatTime(record.createdAt), isHead,
                            mMenuColorSecondary);
        row.makeAcceptInputHandler([this, copy] { openProfileActions(copy); });
        addRow(row);
    }
    if (mHasOlder) {
        ComponentListRow row;
        auto older = std::make_shared<TextComponent>(_("SHOW OLDER"), Font::get(FONT_SIZE_MEDIUM),
                                                     mMenuColorPrimary);
        older->setSelectable(true);
        row.addElement(older, true);
        row.makeAcceptInputHandler([this] {
            ++mPages;
            rebuild();
        });
        addRow(row);
    }
}

std::set<RevisionScopeType> GuiUnifiedHistory::profileFilter() const
{
    switch (mFilter) {
        case Filter::ui:
            return {RevisionScopeType::uiSettings};
        case Filter::profile:
            return {RevisionScopeType::profileMeta};
        case Filter::systems:
            return {RevisionScopeType::systemPrefs};
        case Filter::games:
            return {RevisionScopeType::gamePrefs};
        case Filter::all:
        default:
            return {};
    }
}

std::string GuiUnifiedHistory::profileScopeLabel(const RevisionRecord& record) const
{
    switch (record.scope) {
        case RevisionScopeType::uiSettings:
            return _("UI SETTINGS");
        case RevisionScopeType::profileMeta:
            return _("PROFILE");
        case RevisionScopeType::systemPrefs:
            for (SystemData* system : SystemData::sSystemVector) {
                if (system->getName() == record.scopeKey)
                    return system->getFullName();
            }
            return record.scopeKey;
        case RevisionScopeType::gamePrefs: {
            const std::size_t first {record.scopeKey.find(':')};
            const std::size_t second {record.scopeKey.find(':', first + 1)};
            const std::string path {second == std::string::npos
                                        ? record.scopeKey
                                        : record.scopeKey.substr(second + 1)};
            for (SystemData* system : SystemData::sSystemVector) {
                if (first != std::string::npos &&
                    system->getName() != record.scopeKey.substr(0, first))
                    continue;
                if (FileData* file = unifiedFindGame(system, path))
                    return file->getDisplayName();
            }
            return path;
        }
        case RevisionScopeType::collection:
            return _("COLLECTION");
        case RevisionScopeType::gameLaunch:
            return _("GAME LAUNCH");
        default:
            return record.scopeKey;
    }
}

void GuiUnifiedHistory::openProfileActions(const RevisionRecord& record)
{
    const bool pinned {record.pinned};
    bool headPayload {false};
    if (RevisionStore* revisions = ProfileMode::revisions()) {
        const auto head {revisions->getActiveHead(record.scope, record.scopeKey)};
        headPayload = head && head->payloadSha256 == record.payloadSha256;
    }
    const bool canRestore {GuiHistory::restoreOffered(false, headPayload)};
    if (canRestore) {
        mWindow->pushGui(new GuiMsgBox(
            unifiedShortSummary(record.summary) + "\n" + _("RESTORE THIS REVISION?"),
            _("RESTORE"), [this, record] { restoreProfile(record); }, _("LABEL"),
            [this, record] { labelProfile(record); }, pinned ? _("UNPIN") : _("PIN"),
            [this, record, pinned] { pinProfile(record, !pinned); }, _("BACK"), nullptr));
        return;
    }
    mWindow->pushGui(new GuiMsgBox(
        unifiedShortSummary(record.summary) + "\n" + _("THIS REVISION IS CURRENT"), _("LABEL"),
        [this, record] { labelProfile(record); }, pinned ? _("UNPIN") : _("PIN"),
        [this, record, pinned] { pinProfile(record, !pinned); }, _("BACK"), nullptr));
}

void GuiUnifiedHistory::restoreProfile(const RevisionRecord& record)
{
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE SETTINGS COULD NOT BE SAVED") : error));
        return;
    }
    ProfileHistory::Effects effects;
    CommitStatus status {CommitStatus::failure};
    switch (record.scope) {
        case RevisionScopeType::uiSettings: {
            ProfileSettings::Store* store {ProfileMode::settingsStore()};
            if (store == nullptr)
                break;
            const CommitResult result {store->rollback(record.revId, &effects)};
            status = result.status;
            if (status == CommitStatus::failure)
                error = result.error;
            break;
        }
        case RevisionScopeType::profileMeta: {
            ProfileMetadata* metadata {ProfileMode::metadata()};
            if (metadata == nullptr)
                break;
            if (metadata->rollback(record.revId, error))
                status = CommitStatus::committed;
            break;
        }
        case RevisionScopeType::systemPrefs: {
            ProfileState::SqliteStore* store {nullptr};
            for (SystemData* system : SystemData::sSystemVector) {
                if (system->getName() == record.scopeKey) {
                    store = ProfileMode::sqliteStoreForSystem(system->getName(), false);
                    break;
                }
            }
            if (store == nullptr)
                break;
            ProfileState::SqliteStore::RollbackOutcome outcome {
                ProfileState::SqliteStore::RollbackOutcome::committed};
            if (store->rollbackSystemPrefs(record.revId, error, outcome)) {
                status = outcome == ProfileState::SqliteStore::RollbackOutcome::noOp
                             ? CommitStatus::noOp
                             : CommitStatus::committed;
            }
            break;
        }
        case RevisionScopeType::gamePrefs: {
            const std::size_t first {record.scopeKey.find(':')};
            const std::size_t second {record.scopeKey.find(':', first + 1)};
            if (first == std::string::npos || second == std::string::npos)
                break;
            const std::string system {record.scopeKey.substr(0, first)};
            const std::string path {record.scopeKey.substr(second + 1)};
            const auto key {ProfileRecordKey::fromPath(system, ProfileRecordType::game, path)};
            if (!key)
                break;
            ProfileState::SqliteStore* store {ProfileMode::sqliteStoreForSystem(system, false)};
            if (store == nullptr)
                break;
            ProfileState::SqliteStore::RollbackOutcome outcome {
                ProfileState::SqliteStore::RollbackOutcome::committed};
            if (store->rollbackGamePrefs(*key, record.revId, error, outcome)) {
                status = outcome == ProfileState::SqliteStore::RollbackOutcome::noOp
                             ? CommitStatus::noOp
                             : CommitStatus::committed;
            }
            break;
        }
        default:
            break;
    }
    if (status == CommitStatus::failure) {
        mWindow->pushGui(
            new GuiMsgBox(error.empty() ? _("THE REVISION COULD NOT BE RESTORED") : error));
        return;
    }
    if (status == CommitStatus::noOp) {
        rebuild();
        mWindow->pushGui(new GuiMsgBox(_("THE REVISION IS ALREADY CURRENT")));
        return;
    }
    applyProfileEffects(effects, record);
    rebuild();
    mWindow->pushGui(new GuiMsgBox(_("RESTORED")));
}

void GuiUnifiedHistory::labelProfile(const RevisionRecord& record)
{
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr)
        return;
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE SETTINGS COULD NOT BE SAVED") : error));
        return;
    }
    mWindow->pushGui(new GuiTextEditKeyboardPopup(
        0.0f, _("LABEL"), record.label,
        [this, record](const std::string& value) {
            RevisionStore* store {ProfileMode::revisions()};
            std::string labelError;
            if (store == nullptr ||
                !store->setLabelAndPin(record.scope, record.scopeKey, record.revId, value,
                                       record.pinned, labelError)) {
                mWindow->pushGui(new GuiMsgBox(labelError.empty() ? _("THE LABEL WAS REFUSED")
                                                                  : labelError));
                return;
            }
            rebuild();
        },
        false));
}

void GuiUnifiedHistory::pinProfile(const RevisionRecord& record, bool pinned)
{
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE SETTINGS COULD NOT BE SAVED") : error));
        return;
    }
    RevisionStore* store {ProfileMode::revisions()};
    if (store == nullptr ||
        !store->setLabelAndPin(record.scope, record.scopeKey, record.revId, record.label, pinned,
                               error)) {
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE REVISION COULD NOT BE UPDATED")
                                                     : error));
        return;
    }
    rebuild();
}

void GuiUnifiedHistory::applyProfileEffects(const ProfileHistory::Effects& effects,
                                            const RevisionRecord& record)
{
    if (record.scope == RevisionScopeType::uiSettings) {
        applyEffects(effects);
        return;
    }
    if (record.scope == RevisionScopeType::profileMeta) {
        if (ProfileMode::metadata() != nullptr)
            ProfileMode::reloadMetadata();
        Window::getInstance()->invalidateCachedBackground();
        return;
    }
    if (record.scope == RevisionScopeType::gamePrefs) {
        const std::size_t first {record.scopeKey.find(':')};
        const std::size_t second {record.scopeKey.find(':', first + 1)};
        if (first == std::string::npos || second == std::string::npos)
            return;
        const std::string systemName {record.scopeKey.substr(0, first)};
        const std::string path {record.scopeKey.substr(second + 1)};
        for (SystemData* system : SystemData::sSystemVector) {
            if (system->getName() != systemName)
                continue;
            const auto key {ProfileRecordKey::fromPath(systemName, ProfileRecordType::game, path)};
            ProfileState::SqliteStore* store {
                ProfileMode::sqliteStoreForSystem(systemName, false)};
            FileData* file {unifiedFindGame(system, path)};
            FileData* root {system->getRootFolder()};
            if (file == nullptr) {
                const auto& byName {root->getChildrenByFilename()};
                const auto found {byName.find(Utils::FileSystem::getFileName(path))};
                if (found != byName.end())
                    file = found->second;
            }
            if (file != nullptr &&
                std::find(root->getChildren().cbegin(), root->getChildren().cend(), file) ==
                    root->getChildren().cend()) {
                root->removeChild(file);
                root->addChild(file);
            }
            if (key && store != nullptr && file != nullptr) {
                store->apply(*key, file->metadata);
                system->getIndex()->addToIndex(file);
                CollectionSystemsManager::getInstance()->refreshCollectionSystems(file);
                system->onMetaDataSavePoint();
                Window::getInstance()->invalidateCachedBackground();
            }
            ViewController::getInstance()->reloadGamelistView(system);
            break;
        }
        return;
    }
    if (record.scope == RevisionScopeType::systemPrefs) {
        for (SystemData* system : SystemData::sSystemVector) {
            if (system->getName() != record.scopeKey)
                continue;
            ViewController::getInstance()->reloadGamelistView(system);
            break;
        }
    }
}

void GuiUnifiedHistory::buildRows()
{
    ComponentListRow scopeRow;
    auto scopeLabel = std::make_shared<TextComponent>(_("SCOPE"),
                                                      Font::get(FONT_SIZE_MEDIUM),
                                                      mMenuColorPrimary);
    scopeLabel->setSelectable(true);
    scopeRow.addElement(scopeLabel, true);
    auto scopeList = std::make_shared<OptionListComponent<std::string>>("", false);
    scopeList->add(_("MY PROFILE"), "profile", mScope == "profile");
    if (ProfileRbac::canManageGlobalPrivileged(ProfileRbac::current())) {
        scopeList->add(_("DEVICE DEFAULTS"), "defaults", mScope == "defaults");
        scopeList->add(_("ACCOUNTS"), "global_privileged", mScope == "global_privileged");
    }
    // Rebuilding from inside the list's own callback would destroy the list under its feet.
    // Keep the choice and apply it on the next key release, like the history FILTER row.
    scopeList->setCallback([this](const std::string& value) {
        if (value != mScope) {
            mPendingScope = value;
            mScopePending = true;
        }
    });
    scopeRow.addElement(scopeList, false);
    addRow(scopeRow);

    if (mScope == "profile") {
        buildProfileRows();
        return;
    }

    std::vector<DeviceSettings::Revision> rows;
    std::string error;
    if (!DeviceSettings::readRevisions(mScope, rows, error)) {
        addStatusRow(*this, error.empty() ? _("THE HISTORY IS NOT AVAILABLE") : error);
        return;
    }
    if (rows.empty()) {
        addStatusRow(*this, _("NO REVISIONS YET"));
        return;
    }
    DeviceSettings::Revision head;
    const bool haveHead {DeviceSettings::readHead(mScope, head, error)};
    for (const DeviceSettings::Revision& revision : rows) {
        const bool isHead {haveHead && revision.id == head.id};
        ComponentListRow row;
        if (GuiHistory::restoreOffered(isHead, false)) {
            row.makeAcceptInputHandler([this, revision, isHead] {
                (void)isHead;
                restore(mScope, revision.id, revision.summary, revision.createdAt);
            });
        }
        auto summary = std::make_shared<TextComponent>(revision.summary,
                                                       Font::get(FONT_SIZE_MEDIUM),
                                                       mMenuColorPrimary);
        summary->setSelectable(true);
        row.addElement(summary, true);
        addHistoryTimestamp(row, relativeTime(revision.createdAt), isHead, mMenuColorSecondary);
        addRow(row);
    }
}

void GuiUnifiedHistory::rebuild()
{
    getMenu().getList()->clearRows();
    buildRows();
    centerMenu(620.0f);
    getMenu().getList()->refreshCursor();
    if (mFocusFilter) {
        mFocusFilter = false;
        getMenu().getList()->moveCursor(1);
    }
}

void GuiUnifiedHistory::restore(const std::string& scope, long long revisionId,
    const std::string& /* summary */, const std::string& createdAt)
{
    const std::string scopeLabel {scope == "profile" ? _("MY PROFILE") :
                                  scope == "defaults" ? _("DEVICE DEFAULTS") : _("ACCOUNTS")};
    const std::string prompt {
        std::string {_("RESTORE REVISION?")} + "\n\n" + scopeLabel + "  \u00B7  " +
        relativeTime(createdAt) + "\n" + _("A new revision will be recorded in History.")};
    mWindow->pushGui(new GuiMsgBox(
        prompt, _("RESTORE"), [this, scope, revisionId] { publishRestore(scope, revisionId); },
        _("CANCEL"), nullptr));
}

void GuiUnifiedHistory::publishRestore(const std::string& scope, long long revisionId)
{
    if (scope == "profile") {
        ProfileSettings::Store* store {ProfileMode::settingsStore()};
        if (store == nullptr) {
            mWindow->pushGui(new GuiMsgBox(_("THE PROFILE IS NOT USABLE")));
            return;
        }
        ProfileHistory::Effects effects;
        const CommitResult result {store->rollback(revisionId, &effects)};
        if (result.status == CommitStatus::failure) {
            mWindow->pushGui(new GuiMsgBox(result.error.empty() ? _("THE REVISION WAS NOT "
                                                                  "RESTORED")
                                                                : result.error));
            return;
        }
        applyEffects(effects);
        rebuild();
        return;
    }

    SessionAction::Request request;
    request.kind = SessionAction::Kind::RollbackDeviceSettings;
    request.scope = scope;
    request.targetRevisionId = revisionId;
    request.hasTargetRevision = true;
    std::string error;
    if (!SessionAction::publish(request, error)) {
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE REVISION WAS NOT RESTORED") : error));
        return;
    }
    std::set<std::string> changed;
    if (ProfileMode::refreshDeviceDefaults(changed) && !changed.empty())
        applyEffects(ProfileHistory::effectsFor(changed));
    else
        setNeedsReloading();
    rebuild();
}

void GuiUnifiedHistory::applyEffects(const ProfileHistory::Effects& effects)
{
    if (!effects.known) {
        LOG(LogWarning) << "GuiUnifiedHistory: unknown carried settings keys were ignored";
    }
    applyScreenFlags(*this, effects);
    ProfileHistory::UiSettingsRefresh refresh;
    refresh.locale = []() { Utils::Localization::setLocale(); };
    refresh.uiMode = []() {
        UIModeController::getInstance()->setCurrentUIMode(
            Settings::getInstance()->getString("UIMode"));
    };
    refresh.themeTransitions = []() { ThemeData::setThemeTransitions(); };
    refresh.menuColors = []() { ViewController::getInstance()->setMenuColors(); };
    refresh.reloadAll = []() { ViewController::getInstance()->reloadAll(); };
    refresh.invalidateBackground = []() { Window::getInstance()->invalidateCachedBackground(); };
    ProfileHistory::applyDirectEffects(refresh, effects);
}

bool GuiUnifiedHistory::input(InputConfig* config, Input input)
{
    if (mFilterPending && input.value == 0) {
        mFilter = mPendingFilter;
        mFilterPending = false;
        mPages = 1;
        mFocusFilter = true;
        rebuild();
        return true;
    }
    if (mScopePending && input.value == 0) {
        mScope = mPendingScope;
        mScopePending = false;
        rebuild();
        return true;
    }
    return GuiSettings::input(config, input);
}

std::vector<HelpPrompt> GuiUnifiedHistory::getHelpPrompts()
{
    return getMenu().getHelpPrompts();
}
