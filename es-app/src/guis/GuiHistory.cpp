//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiHistory.cpp
//

#include "guis/GuiHistory.h"

#include "FileData.h"
#include "Log.h"
#include "SystemData.h"
#include "UIModeController.h"
#include "Window.h"
#include "CollectionSystemsManager.h"
#include "utils/FileSystemUtil.h"
#include "FileFilterIndex.h"
#include "components/ComponentList.h"
#include "components/OptionListComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"

#include <algorithm>
#include <cstdio>
#include <set>
#include <string>

namespace
{
    constexpr std::size_t kPageSize {50};

    std::string padded(int value)
    {
        char buffer[8];
        std::snprintf(buffer, sizeof(buffer), "%02d", value);
        return buffer;
    }

    // The needs-flags a restore produced must live on the screen that survives the reopen: this
    // instance is destroyed, and GuiSettings applies the flags only from the screen it closes.
    void applyScreenFlags(GuiSettings& screen, const ProfileHistory::Effects& effects)
    {
        ProfileHistory::ScreenFlags flags;
        ProfileHistory::applyFlags(effects.flags, flags);
        if (flags.reloading)
            screen.setNeedsReloading();
        if (flags.sorting)
            screen.setNeedsSorting();
        if (flags.sortingCollections)
            screen.setNeedsSortingCollections();
        if (flags.collectionsUpdate)
            screen.setNeedsCollectionsUpdate();
        if (flags.resetFilters)
            screen.setNeedsResetFilters();
        if (flags.goToStart)
            screen.setNeedsGoToStart();
        if (flags.rescanROMDirectory)
            screen.setNeedsRescanROMDirectory();
        if (flags.updateStatusComponents)
            screen.setNeedsUpdateStatusComponents();
        if (flags.clearHelpPromptsImageCache)
            screen.setNeedsClearHelpPromptsImageCache();
        if (flags.goToSystem || flags.goToGroupedCollections) {
            // Both flags read mGoToSystem on close; a null target is not safe.
            SystemData* current {ViewController::getInstance()->getState().getSystem()};
            SystemData* target {ProfileHistory::goToSystemTarget(current, SystemData::sSystemVector)};
            if (target != nullptr) {
                screen.setNeedsGoToSystem(target);
                if (flags.goToGroupedCollections)
                    screen.setNeedsGoToGroupedCollections();
            }
            else {
                LOG(LogWarning) << "GuiHistory: no system for the go-to-system flag; dropped";
            }
        }
    }

    // The history stores the record path relative to the system's root; FileData paths are
    // absolute. The store normalizes the same way when it captures a record.
    FileData* findGame(SystemData* system, const std::string& path)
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

    std::string shortSummary(const std::string& text)
    {
        // The row text is a single line; the full text stays in the message dialog.
        std::string result {text};
        std::replace(result.begin(), result.end(), '\n', ' ');
        return result;
    }
} // namespace

namespace GuiHistory
{
    bool visible()
    {
        return visibleFor(ProfileMode::isMode(), ProfileMode::isResolved(),
                          UIModeController::getInstance()->isUIModeFull());
    }

    std::string formatTime(const std::string& createdAt)
    {
        // "2026-01-02T03:04:05Z" rendered as the local "2026-01-02 03:04"; the harness pins TZ.
        if (createdAt.size() < 16 || createdAt[10] != 'T')
            return createdAt;
        return createdAt.substr(0, 10) + " " + createdAt.substr(11, 5);
    }

    std::string sourceLabel(RevisionSource source)
    {
        switch (source) {
            case RevisionSource::seed:
                return _("NIX DEFAULTS");
            case RevisionSource::migration:
                return _("MIGRATED");
            case RevisionSource::rollback:
                return _("RESTORED");
            case RevisionSource::ui:
            default:
                return _("CHANGED");
        }
    }
} // namespace GuiHistory

// ---------------------------------------------------------------- SETTINGS HISTORY

GuiSettingsHistory::GuiSettingsHistory()
    : GuiSettings {_("SETTINGS HISTORY")}
{
    // GuiSettings::save() applies the restore flags only when at least one save function is
    // registered. The history screen saves nothing itself, so it registers a no-op: without it
    // the carried needs-flags would never reach the close handler.
    addSaveFunc([] {});
    // The screen is constructed before it is pushed, so the window's top GUI is still its parent.
    // A reopened instance is constructed while the previous history screen is top, so it inherits
    // the parent from that instance instead of treating it as the menu.
    GuiComponent* top {mWindow->peekGui()};
    mParentSettings = dynamic_cast<GuiSettingsHistory*>(top) == nullptr
                          ? dynamic_cast<GuiSettings*>(top)
                          : nullptr;
    std::string error;
    // flush-before-history: a staged change would make the first row's payload differ from the
    // database; on failure show the existing save-failure text and leave the screen empty.
    if (!ProfileMode::flushForHistory(error))
        showMessage(error, true);
    buildRows();
}

void GuiSettingsHistory::buildRows()
{
    mHelpPrompts.clear();
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr) {
        showMessage(_("THE PROFILE IS NOT USABLE"), true);
        return;
    }
    const std::vector<RevisionRecord> rows {
        revisions->listRevisions(RevisionScopeType::uiSettings, "")};
    const auto head {revisions->getActiveHead(RevisionScopeType::uiSettings, "")};
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
        const RevisionRecord record {*it};
        const bool isHead {head && head->revId == record.revId};
        std::string text {GuiHistory::formatTime(record.createdAt) + "  " +
                          shortSummary(record.summary)};
        if (!record.label.empty())
            text += "  [" + record.label + "]";
        if (record.pinned)
            text += "  " + _("PINNED");
        text += "  " + GuiHistory::sourceLabel(record.source);
        if (isHead)
            text += "  " + _("CURRENT");
        pushRow(text, [this, record, isHead]() { openActions(record.revId, isHead); });
    }
    pushRow(_("RESET TO NIX DEFAULTS"), [this]() {
        mWindow->pushGui(new GuiMsgBox(
            _("RESET EVERY UI SETTING TO THE NIX DEFAULTS?"), _("YES"),
            [this]() { resetToSeed(); }, _("NO"), nullptr));
    });
    mHelpPrompts = getMenu().getHelpPrompts();
}

void GuiSettingsHistory::discardParentSaves()
{
    if (mParentSettings != nullptr)
        mParentSettings->discardPendingSaves();
}

void GuiSettingsHistory::reopen()
{
    GuiSettingsHistory* next {new GuiSettingsHistory()};
    next->mParentSettings = mParentSettings;
    mWindow->pushGui(next);
    delete this;
}

void GuiSettingsHistory::reopenWithMessage(const ProfileHistory::Effects& effects,
                                           const std::string& text, bool isError)
{
    // The replacement screen carries the restore's needs-flags, then its message, and only then
    // is this instance destroyed: the flags must outlive the screen that produced them.
    GuiSettingsHistory* next {new GuiSettingsHistory()};
    next->mParentSettings = mParentSettings;
    applyScreenFlags(*next, effects);
    mWindow->pushGui(next);
    (void)isError;
    mWindow->pushGui(new GuiMsgBox(text, _("OK"), nullptr));
    delete this;
}

void GuiSettingsHistory::pushRow(const std::string& text, std::function<void()> action)
{
    ComponentListRow row;
    row.addElement(std::make_shared<TextComponent>(text, Font::get(FONT_SIZE_MEDIUM),
                                                   mMenuColorPrimary),
                   true);
    row.addElement(getMenu().makeArrow(), false);
    row.makeAcceptInputHandler(std::move(action));
    addRow(row);
}

void GuiSettingsHistory::openActions(sqlite3_int64 revId, bool isHead)
{
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr)
        return;
    const auto record {revisions->getRevision(revId)};
    if (!record)
        return;
    const auto head {revisions->getActiveHead(RevisionScopeType::uiSettings, "")};
    const bool headPayload {head && head->payloadSha256 == record->payloadSha256};
    const bool canRestore {GuiHistory::restoreOffered(isHead, headPayload)};
    const bool pinned {record->pinned};
    std::string heading {shortSummary(record->summary)};
    if (canRestore) {
        mWindow->pushGui(new GuiMsgBox(
            heading + "\n" + _("RESTORE THIS REVISION?"), _("RESTORE"),
            [this, revId]() { restore(revId); }, _("LABEL"),
            [this, revId]() { label(revId); },
            pinned ? _("UNPIN") : _("PIN"),
            [this, revId, pinned]() { pin(revId, !pinned); }, _("BACK"), nullptr));
    }
    else {
        mWindow->pushGui(new GuiMsgBox(
            heading + "\n" + _("THIS REVISION IS CURRENT"), _("LABEL"),
            [this, revId]() { label(revId); },
            pinned ? _("UNPIN") : _("PIN"),
            [this, revId, pinned]() { pin(revId, !pinned); }, _("BACK"), nullptr));
    }
}

void GuiSettingsHistory::restore(sqlite3_int64 revId)
{
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        showMessage(error, true);
        return;
    }
    ProfileSettings::Store* store {ProfileMode::settingsStore()};
    if (store == nullptr) {
        showMessage(_("THE PROFILE IS NOT USABLE"), true);
        return;
    }
    ProfileHistory::Effects effects;
    const CommitResult result {store->rollback(revId, &effects)};
    if (result.status == CommitStatus::failure) {
        showMessage(result.error.empty() ? _("THE REVISION COULD NOT BE RESTORED")
                                         : result.error,
                    true);
        return;
    }
    if (result.status == CommitStatus::noOp) {
        reopenWithMessage(ProfileHistory::Effects {}, _("THE REVISION IS ALREADY CURRENT"), false);
        return;
    }
    applyEffects(effects);
    discardParentSaves();
    reopenWithMessage(effects, _("RESTORED"), false);
}

void GuiSettingsHistory::label(sqlite3_int64 revId)
{
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr)
        return;
    const auto record {revisions->getRevision(revId)};
    if (!record)
        return;
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        showMessage(error, true);
        return;
    }
    mWindow->pushGui(new GuiTextEditKeyboardPopup(
        0.5f, _("LABEL"), record->label,
        [this, revId, pinned = record->pinned](const std::string& value) {
            std::string labelError;
            RevisionStore* store {ProfileMode::revisions()};
            if (store == nullptr ||
                !store->setLabelAndPin(RevisionScopeType::uiSettings, "", revId, value, pinned,
                                       labelError)) {
                showMessage(labelError.empty() ? _("THE LABEL WAS REFUSED") : labelError, true);
                return;
            }
            reopen();
        },
        false));
}

void GuiSettingsHistory::pin(sqlite3_int64 revId, bool pinned)
{
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr)
        return;
    const auto record {revisions->getRevision(revId)};
    if (!record)
        return;
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        showMessage(error, true);
        return;
    }
    RevisionStore* store {ProfileMode::revisions()};
    if (store == nullptr ||
        !store->setLabelAndPin(RevisionScopeType::uiSettings, "", revId, record->label, pinned,
                               error)) {
        showMessage(error.empty() ? _("THE REVISION COULD NOT BE UPDATED") : error, true);
        return;
    }
    reopen();
}

void GuiSettingsHistory::resetToSeed()
{
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        showMessage(error, true);
        return;
    }
    ProfileSettings::Store* store {ProfileMode::settingsStore()};
    if (store == nullptr) {
        showMessage(_("THE PROFILE IS NOT USABLE"), true);
        return;
    }
    ProfileHistory::Effects effects;
    const CommitResult result {store->resetToSeed(&effects)};
    if (result.status == CommitStatus::failure) {
        showMessage(result.error.empty() ? _("THE DEFAULTS COULD NOT BE RESTORED")
                                         : result.error,
                    true);
        return;
    }
    if (result.status == CommitStatus::noOp) {
        reopenWithMessage(ProfileHistory::Effects {}, _("THE DEFAULTS ARE ALREADY ACTIVE"), false);
        return;
    }
    applyEffects(effects);
    discardParentSaves();
    reopenWithMessage(effects, _("RESET TO NIX DEFAULTS"), false);
}

void GuiSettingsHistory::applyEffects(const ProfileHistory::Effects& effects)
{
    if (!effects.known)
        LOG(LogWarning) << "GuiSettingsHistory: unknown carried settings keys were ignored";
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

void GuiSettingsHistory::showMessage(const std::string& text, bool isError)
{
    (void)isError;
    mWindow->pushGui(new GuiMsgBox(text, _("OK"), nullptr));
}

bool GuiSettingsHistory::input(InputConfig* config, Input input)
{
    return GuiSettings::input(config, input);
}

std::vector<HelpPrompt> GuiSettingsHistory::getHelpPrompts()
{
    return mHelpPrompts;
}

// ---------------------------------------------------------------- CONFIGURATION HISTORY

GuiConfigurationHistory::GuiConfigurationHistory(Filter filter, int pages)
    : GuiSettings {_("CONFIGURATION HISTORY")}
    , mFilter {filter}
    , mPages {pages}
{
    // See GuiSettingsHistory: a registered save function is what makes GuiSettings::save() run
    // the needs-flag block, and the history screen has nothing of its own to save.
    addSaveFunc([] {});
    GuiComponent* top {mWindow->peekGui()};
    mParentSettings = dynamic_cast<GuiConfigurationHistory*>(top) == nullptr
                          ? dynamic_cast<GuiSettings*>(top)
                          : nullptr;
    std::string error;
    if (!ProfileMode::flushForHistory(error))
        showMessage(error, true);
    buildRows();
}

std::set<RevisionScopeType> GuiConfigurationHistory::scopeFilter() const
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

void GuiConfigurationHistory::buildRows()
{
    mHelpPrompts.clear();
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr) {
        showMessage(_("THE PROFILE IS NOT USABLE"), true);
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

    // One page at a time: pages * 50 newest revisions, walked with beforeRevId.
    std::vector<RevisionRecord> rows {revisions->listRecent(scopeFilter(),
                                                            static_cast<std::size_t>(mPages) * 50,
                                                            std::nullopt)};
    mHasOlder = static_cast<int>(rows.size()) == mPages * 50;
    for (const RevisionRecord& record : rows) {
        const RevisionRecord copy {record};
        std::string text {GuiHistory::formatTime(record.createdAt) + "  " +
                          scopeLabel(record) + "  " + shortSummary(record.summary)};
        if (!record.label.empty())
            text += "  [" + record.label + "]";
        if (record.pinned)
            text += "  " + _("PINNED");
        text += "  " + GuiHistory::sourceLabel(record.source);
        pushRow(text, [this, copy]() { openActions(copy); });
    }
    if (mHasOlder)
        pushRow(_("SHOW OLDER"), [this]() { reopen(mFilter, mPages + 1); });
    mHelpPrompts = getMenu().getHelpPrompts();
}

void GuiConfigurationHistory::discardParentSaves()
{
    if (mParentSettings != nullptr)
        mParentSettings->discardPendingSaves();
}

void GuiConfigurationHistory::reopen(Filter filter, int pages)
{
    GuiConfigurationHistory* next {new GuiConfigurationHistory(filter, pages)};
    next->mParentSettings = mParentSettings;
    mWindow->pushGui(next);
    delete this;
}

void GuiConfigurationHistory::reopenWithMessage(Filter filter, int pages,
                                               const ProfileHistory::Effects* effects,
                                               const std::string& text, bool isError)
{
    GuiConfigurationHistory* next {new GuiConfigurationHistory(filter, pages)};
    next->mParentSettings = mParentSettings;
    if (effects != nullptr)
        applyScreenFlags(*next, *effects);
    mWindow->pushGui(next);
    (void)isError;
    mWindow->pushGui(new GuiMsgBox(text, _("OK"), nullptr));
    delete this;
}

std::string GuiConfigurationHistory::scopeLabel(const RevisionRecord& record) const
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
            // "system:type:path"; the display name comes from the loaded FileData when present.
            const std::size_t first {record.scopeKey.find(':')};
            const std::size_t second {record.scopeKey.find(':', first + 1)};
            const std::string path {second == std::string::npos
                                        ? record.scopeKey
                                        : record.scopeKey.substr(second + 1)};
            for (SystemData* system : SystemData::sSystemVector) {
                if (first != std::string::npos && system->getName() !=
                                                      record.scopeKey.substr(0, first))
                    continue;
                if (FileData* file = findGame(system, path))
                    return file->getDisplayName();
            }
            return path;
        }
        default:
            return record.scopeKey;
    }
}

void GuiConfigurationHistory::pushRow(const std::string& text, std::function<void()> action)
{
    ComponentListRow row;
    row.addElement(std::make_shared<TextComponent>(text, Font::get(FONT_SIZE_MEDIUM),
                                                   mMenuColorPrimary),
                   true);
    row.addElement(getMenu().makeArrow(), false);
    row.makeAcceptInputHandler(std::move(action));
    addRow(row);
}

void GuiConfigurationHistory::openActions(const RevisionRecord& record)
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
            shortSummary(record.summary) + "\n" + _("RESTORE THIS REVISION?"), _("RESTORE"),
            [this, record]() { restore(record); }, _("LABEL"),
            [this, record]() { label(record); }, pinned ? _("UNPIN") : _("PIN"),
            [this, record, pinned]() { pin(record, !pinned); }, _("BACK"), nullptr));
        return;
    }
    mWindow->pushGui(new GuiMsgBox(
        shortSummary(record.summary) + "\n" + _("THIS REVISION IS CURRENT"), _("LABEL"),
        [this, record]() { label(record); }, pinned ? _("UNPIN") : _("PIN"),
        [this, record, pinned]() { pin(record, !pinned); }, _("BACK"), nullptr));
}

void GuiConfigurationHistory::restore(const RevisionRecord& record)
{
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        showMessage(error, true);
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
        showMessage(error.empty() ? _("THE REVISION COULD NOT BE RESTORED") : error, true);
        return;
    }
    if (status == CommitStatus::noOp) {
        reopenWithMessage(mFilter, mPages, nullptr, _("THE REVISION IS ALREADY CURRENT"), false);
        return;
    }
    applyEffects(effects, record);
    discardParentSaves();
    reopenWithMessage(mFilter, mPages, &effects, _("RESTORED"), false);
}

void GuiConfigurationHistory::applyEffects(const ProfileHistory::Effects& effects,
                                           const RevisionRecord& record)
{
    if (record.scope == RevisionScopeType::uiSettings) {
        applyFlagsAndDirect(effects);
        return;
    }
    if (record.scope == RevisionScopeType::profileMeta) {
        if (ProfileMode::metadata() != nullptr)
            ProfileMode::reloadMetadata();
        Window::getInstance()->invalidateCachedBackground();
        return;
    }

    // The restored row lives in the database; the gamelist still holds the pre-restore metadata
    // in memory. Apply the restored values to the loaded record and reload that system's view,
    // which is the contract HistoryRefresh.h records for game and system preferences.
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
            FileData* file {findGame(system, path)};
            FileData* root {system->getRootFolder()};
            if (file == nullptr) {
                // A hidden game is dropped from the children list by the sort, but the parent's
                // file-name map keeps the live record. Recover it there so an unhide does not
                // need a restart.
                const auto& byName {root->getChildrenByFilename()};
                const auto found {byName.find(Utils::FileSystem::getFileName(path))};
                if (found != byName.end())
                    file = found->second;
            }
            if (file != nullptr &&
                std::find(root->getChildren().cbegin(), root->getChildren().cend(), file) ==
                    root->getChildren().cend()) {
                // Detach (clears the stale map key and the parent link) and re-attach, so the
                // record is part of the sorted children again.
                root->removeChild(file);
                root->addChild(file);
            }
            if (key && store != nullptr && file != nullptr) {
                // The same sequence the metadata editor runs when it unhides a game: the
                // restored fields go into the loaded record, the record re-enters the index,
                // the collections that contain it are refreshed, and the system's gamelist
                // view is rebuilt.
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

void GuiConfigurationHistory::applyFlagsAndDirect(const ProfileHistory::Effects& effects)
{
    if (!effects.known)
        LOG(LogWarning) << "GuiConfigurationHistory: unknown carried settings keys were ignored";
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

void GuiConfigurationHistory::label(const RevisionRecord& record)
{
    RevisionStore* revisions {ProfileMode::revisions()};
    if (revisions == nullptr)
        return;
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        showMessage(error, true);
        return;
    }
    mWindow->pushGui(new GuiTextEditKeyboardPopup(
        0.5f, _("LABEL"), record.label,
        [this, record](const std::string& value) {
            std::string labelError;
            RevisionStore* store {ProfileMode::revisions()};
            if (store == nullptr ||
                !store->setLabelAndPin(record.scope, record.scopeKey, record.revId, value,
                                       record.pinned, labelError)) {
                showMessage(labelError.empty() ? _("THE LABEL WAS REFUSED") : labelError, true);
                return;
            }
            reopen(mFilter, mPages);
        },
        false));
}

void GuiConfigurationHistory::pin(const RevisionRecord& record, bool pinned)
{
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        showMessage(error, true);
        return;
    }
    RevisionStore* store {ProfileMode::revisions()};
    if (store == nullptr ||
        !store->setLabelAndPin(record.scope, record.scopeKey, record.revId, record.label, pinned,
                               error)) {
        showMessage(error.empty() ? _("THE REVISION COULD NOT BE UPDATED") : error, true);
        return;
    }
    reopen(mFilter, mPages);
}

void GuiConfigurationHistory::showMessage(const std::string& text, bool isError)
{
    (void)isError;
    mWindow->pushGui(new GuiMsgBox(text, _("OK"), nullptr));
}

bool GuiConfigurationHistory::input(InputConfig* config, Input input)
{
    if (mFilterPending && input.value == 0) {
        const Filter next {mPendingFilter};
        mFilterPending = false;
        reopen(next, 1);
        return true;
    }
    return GuiSettings::input(config, input);
}

std::vector<HelpPrompt> GuiConfigurationHistory::getHelpPrompts()
{
    return mHelpPrompts;
}
