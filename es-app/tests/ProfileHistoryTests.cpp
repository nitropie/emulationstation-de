//  SPDX-License-Identifier: MIT
//
//  Tests for zp2.5a: cross-scope listing, scoped rollback, reset to seed, summaries.
//

#include "TestHarness.h"

#include "guis/GuiHistory.h"

#include "MetaData.h"
#include "Settings.h"
#include "profiles/HistoryRefresh.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/RevisionStore.h"
#include "profiles/RevisionSummary.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sProfileId {"bbb35f7a-a579-4721-8510-2f777c27225a"};

    Settings* settings()
    {
        return Settings::getInstance();
    }

    void resetSettings()
    {
        settings()->clearProfileSaveHandler();
        settings()->setPolicyKeys({});
        settings()->setEphemeralKeys({});
        settings()->resetPersistableToDefaults();
    }

    struct HandlerReset {
        ~HandlerReset() { Settings::getInstance()->clearProfileSaveHandler(); }
    };

    struct Fixture {
        fs::path root;
        fs::path databasePath;
        std::unique_ptr<ProfileDatabase> database;
        std::unique_ptr<RevisionStore> revisions;
        ProfileDatabaseTestSupport::FixedClock clock;

        explicit Fixture(const std::string& name)
            : root {ProfileDatabaseTestSupport::makeTempDirectory("es-de-history-" + name)}
            , databasePath {root / "profile.db"}
        {
            database = std::make_unique<ProfileDatabase>(databasePath.string());
            revisions = std::make_unique<RevisionStore>(*database, clock);
        }

        sqlite3* db() { return database->handle(); }
    };

    long long integer(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        long long value {-1};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK &&
            sqlite3_step(statement) == SQLITE_ROW)
            value = sqlite3_column_int64(statement, 0);
        sqlite3_finalize(statement);
        return value;
    }

    std::string text(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        std::string value;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK &&
            sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            if (column != nullptr)
                value = reinterpret_cast<const char*>(column);
        }
        sqlite3_finalize(statement);
        return value;
    }

    bool exec(sqlite3* db, const std::string& sql)
    {
        return sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    std::string member(const std::string& type, const std::string& value)
    {
        return "{\"type\":\"" + type + "\",\"value\":\"" + value + "\"}";
    }

    std::string payload(const std::map<std::string, std::string>& members)
    {
        std::string json {"{"};
        bool first {true};
        for (const auto& entry : members) {
            if (!first)
                json.push_back(',');
            first = false;
            json += "\"" + entry.first + "\":" + entry.second;
        }
        json.push_back('}');
        return json;
    }

    CommitResult commitUi(Fixture& fixture,
                          const std::string& payloadJson,
                          RevisionSource source = RevisionSource::ui,
                          const std::string& summary = "UI settings")
    {
        return fixture.revisions->commitScope(
            RevisionScopeType::uiSettings, "", source, summary, payloadJson,
            [](sqlite3* db, const std::string& json, std::string& error) {
                return ProfileSettings::Store::materialize(db, json, error);
            });
    }

    long long headRev(Fixture& fixture, RevisionScopeType scope, const std::string& key = "")
    {
        const auto head {fixture.revisions->getActiveHead(scope, key)};
        return head ? head->revId : 0;
    }

    long long revisionRevFor(Fixture& fixture, const std::string& key)
    {
        const auto head {fixture.revisions->getActiveHead(RevisionScopeType::gamePrefs, key)};
        return head ? head->revId : 0;
    }

    std::vector<RevisionRecord> allRevisions(Fixture& fixture)
    {
        return fixture.revisions->listRecent({}, 1000, std::nullopt);
    }
} // namespace

TEST_CASE(revisionListRecentOrdersFiltersAndPages)
{
    Fixture fixture {"list"};
    const std::string meta {
        payload({{"display_name", member("string", "D")},
                 {"profile_id", member("string", sProfileId)},
                 {"avatar_id", member("string", "dog")}})};
    fixture.revisions->commitScope(
        RevisionScopeType::profileMeta, "", RevisionSource::seed, "seed", meta,
        [](sqlite3*, const std::string&, std::string&) { return true; });
    commitUi(fixture, payload({{"Theme", member("string", "one")}}));
    commitUi(fixture, payload({{"Theme", member("string", "two")}}));
    fixture.revisions->commitScope(
        RevisionScopeType::systemPrefs, "snes", RevisionSource::ui, "System preferences",
        payload({{"alternative_emulator", member("string", "x")}}),
        [](sqlite3*, const std::string&, std::string&) { return true; });

    const std::vector<RevisionRecord> all {fixture.revisions->listRecent({}, 100, std::nullopt)};
    EXPECT(all.size() == 4);
    for (std::size_t index {1}; index < all.size(); ++index)
        EXPECT(all[index - 1].revId > all[index].revId);

    const std::vector<RevisionRecord> settingsOnly {
        fixture.revisions->listRecent({RevisionScopeType::uiSettings}, 100, std::nullopt)};
    EXPECT(settingsOnly.size() == 2);
    for (const RevisionRecord& revision : settingsOnly)
        EXPECT(revision.scope == RevisionScopeType::uiSettings);

    const std::vector<RevisionRecord> twoScopes {fixture.revisions->listRecent(
        {RevisionScopeType::uiSettings, RevisionScopeType::systemPrefs}, 100, std::nullopt)};
    EXPECT(twoScopes.size() == 3);

    const std::vector<RevisionRecord> limited {
        fixture.revisions->listRecent({}, 2, std::nullopt)};
    EXPECT(limited.size() == 2);
    EXPECT(limited[0].revId == all[0].revId);
    EXPECT(limited[1].revId == all[1].revId);

    const std::vector<RevisionRecord> pageOne {
        fixture.revisions->listRecent({}, 2, std::nullopt)};
    const std::vector<RevisionRecord> pageTwo {
        fixture.revisions->listRecent({}, 2, pageOne.back().revId)};
    const std::vector<RevisionRecord> pageThree {
        fixture.revisions->listRecent({}, 2, pageTwo.empty() ? 0 : pageTwo.back().revId)};
    EXPECT(pageOne.size() == 2 && pageTwo.size() == 2 && pageThree.empty());
    EXPECT(pageOne[0].revId == 4 && pageOne[1].revId == 3);
    EXPECT(pageTwo[0].revId == 2 && pageTwo[1].revId == 1);
    EXPECT(fixture.revisions->listRecent({}, 0, std::nullopt).empty());
}

TEST_CASE(settingsRollbackAppendsAndReapplies)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"settings-rollback"};
    ProfileSettings::Bundle bundle;
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    settings()->resetPersistableToDefaults();
    EXPECT(store.initialize(bundle, error));

    const CommitResult first {commitUi(
        fixture, payload({{"Theme", member("string", "one")}}), RevisionSource::ui, "one")};
    const auto firstRecord {fixture.revisions->getRevision(first.revId)};
    EXPECT(firstRecord.has_value());
    const CommitResult second {commitUi(
        fixture, payload({{"Theme", member("string", "two")},
                          {"SystemsSorting", member("string", "x")}}),
        RevisionSource::ui, "two")};
    EXPECT(first.status == CommitStatus::committed);
    EXPECT(second.status == CommitStatus::committed);

    // A play_status row and another scope exist to prove the rollback is scoped.
    EXPECT(exec(fixture.db(),
                "INSERT INTO play_status (system, record_type, record_path, favorite) "
                "VALUES ('snes', 'game', 'A.sfc', 1)"));
    const std::string otherPayload {payload({{"alternative_emulator", member("string", "emu")}})};
    fixture.revisions->commitScope(
        RevisionScopeType::systemPrefs, "snes", RevisionSource::ui, "System preferences",
        otherPayload, [](sqlite3*, const std::string&, std::string&) { return true; });
    const long long otherHead {headRev(fixture, RevisionScopeType::systemPrefs, "snes")};
    const std::string otherRevisions {
        text(fixture.db(), "SELECT group_concat(rev_id) FROM revisions WHERE "
                           "scope_type = 'systemPrefs'")};

    const long long beforeRollback {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    const CommitResult restored {store.rollback(first.revId)};
    EXPECT(restored.status == CommitStatus::committed);
    EXPECT(restored.revId == beforeRollback + 1);
    EXPECT(text(fixture.db(), "SELECT source FROM revisions WHERE rev_id = " +
                                  std::to_string(restored.revId)) == "rollback");
    if (firstRecord)
        EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE rev_id = " +
                                      std::to_string(restored.revId)) ==
               "Restored UI settings from " + firstRecord->createdAt);
    EXPECT(integer(fixture.db(), "SELECT restored_from FROM revisions WHERE rev_id = " +
                                     std::to_string(restored.revId)) == first.revId);
    EXPECT(integer(fixture.db(), "SELECT parent_rev_id FROM revisions WHERE rev_id = " +
                                     std::to_string(restored.revId)) == second.revId);
    EXPECT(headRev(fixture, RevisionScopeType::uiSettings) == restored.revId);
    EXPECT(settings()->getString("Theme") == "one");
    EXPECT(settings()->getString("SystemsSorting") ==
           settings()->getDefaultString("SystemsSorting"));
    EXPECT(text(fixture.db(), "SELECT value_text FROM ui_settings WHERE key = 'Theme'") == "one");

    // Undo: rollback to the revision that was head before the rollback.
    const CommitResult undo {store.rollback(second.revId)};
    EXPECT(undo.status == CommitStatus::committed);
    EXPECT(integer(fixture.db(), "SELECT restored_from FROM revisions WHERE rev_id = " +
                                     std::to_string(undo.revId)) == second.revId);
    EXPECT(integer(fixture.db(), "SELECT parent_rev_id FROM revisions WHERE rev_id = " +
                                     std::to_string(undo.revId)) == restored.revId);
    EXPECT(settings()->getString("SystemsSorting") == "x");

    // Rolling back to a rollback revision must not nest the summary.
    const CommitResult undoAgain {store.rollback(restored.revId)};
    EXPECT(undoAgain.status == CommitStatus::committed);
    const auto restoredRecord {fixture.revisions->getRevision(restored.revId)};
    EXPECT(restoredRecord.has_value());
    if (restoredRecord)
        EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE rev_id = " +
                                      std::to_string(undoAgain.revId)) ==
               "Restored UI settings from " + restoredRecord->createdAt);

    // noOp on the active head's payload.
    const long long before {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    const CommitResult noOp {store.rollback(undoAgain.revId)};
    EXPECT(noOp.status == CommitStatus::noOp);
    EXPECT(noOp.revId == undoAgain.revId);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == before);

    // Scoped: play_status and the other scope are byte-identical.
    EXPECT(integer(fixture.db(), "SELECT favorite FROM play_status WHERE record_path = 'A.sfc'") ==
           1);
    EXPECT(headRev(fixture, RevisionScopeType::systemPrefs, "snes") == otherHead);
    EXPECT(text(fixture.db(), "SELECT group_concat(rev_id) FROM revisions WHERE "
                              "scope_type = 'systemPrefs'") == otherRevisions);
    EXPECT(text(fixture.db(), "SELECT payload_json FROM revisions WHERE rev_id = " +
                                  std::to_string(otherHead)) == otherPayload);
}

TEST_CASE(settingsRollbackKeepsEphemeralAndDropsPolicy)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"settings-policy"};
    ProfileSettings::Bundle bundle;
    bundle.policy = {{"UIMode", "string", "full"}};
    settings()->markEphemeral("ShowHiddenGames");
    settings()->setBool("ShowHiddenGames", true);
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(bundle, error));

    const CommitResult first {commitUi(fixture, payload({{"Theme", member("string", "one")}}))};
    // A synthetic target payload carrying a policy key and an unknown key.
    const std::string target {
        payload({{"Theme", member("string", "restored")},
                 {"UIMode", member("string", "kiosk")},
                 {"ShowHiddenGames", member("bool", "false")},
                 {"FutureSetting", member("string", "future")}})};
    sqlite3_stmt* insert {nullptr};
    EXPECT(sqlite3_prepare_v2(
               fixture.db(),
               "INSERT INTO revisions (scope_type, scope_key, parent_rev_id, restored_from, "
               "created_at, source, label, pinned, summary, payload_json, payload_sha256) "
               "VALUES ('ui_settings','',?,NULL,'2026-11-30T00:00:00Z','ui',NULL,0,'UI settings',"
               "?,?)",
               -1, &insert, nullptr) == SQLITE_OK);
    sqlite3_bind_int64(insert, 1, first.revId);
    sqlite3_bind_text(insert, 2, target.c_str(), -1, SQLITE_TRANSIENT);
    const std::string hash {ProfileRevision::sha256Hex(target)};
    sqlite3_bind_text(insert, 3, hash.c_str(), -1, SQLITE_TRANSIENT);
    EXPECT(sqlite3_step(insert) == SQLITE_DONE);
    sqlite3_finalize(insert);
    const long long targetRev {integer(fixture.db(), "SELECT max(rev_id) FROM revisions")};
    // The target is not the head; rolling back to it appends a new revision.

    const CommitResult restored {store.rollback(targetRev)};
    EXPECT(restored.status == CommitStatus::committed);
    EXPECT(settings()->getString("UIMode") == "full");        // policy wins
    EXPECT(settings()->getBool("ShowHiddenGames"));           // ephemeral survives
    EXPECT(settings()->getString("Theme") == "restored");
    const std::string next {store.buildPayload()};
    EXPECT(next.find("UIMode") == std::string::npos);
    EXPECT(next.find("ShowHiddenGames") == std::string::npos);
    EXPECT(next.find("FutureSetting") != std::string::npos);
}

TEST_CASE(settingsResetToSeedUsesTheCurrentBundleAndNoOps)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"settings-reset"};
    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ShowHiddenGames", "bool", "false"}};
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(bundle, error));
    // Push the original seed revision out of retention (50 unpinned revisions), like pruning.
    for (int index {0}; index < 55; ++index) {
        commitUi(fixture, payload({{"Theme", member("string", std::to_string(index))}}));
    }
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions WHERE source = 'seed'") == 0);

    const CommitResult reset {store.resetToSeed()};
    EXPECT(reset.status == CommitStatus::committed);
    EXPECT(text(fixture.db(), "SELECT source FROM revisions WHERE rev_id = " +
                                  std::to_string(reset.revId)) == "seed");
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE rev_id = " +
                                  std::to_string(reset.revId)) == "Reset to Nix seed defaults");
    EXPECT(integer(fixture.db(), "SELECT restored_from FROM revisions WHERE rev_id = " +
                                     std::to_string(reset.revId)) == 0);
    EXPECT(text(fixture.db(), "SELECT payload_json FROM revisions WHERE rev_id = " +
                                  std::to_string(reset.revId))
               .find("ShowHiddenGames") != std::string::npos);
    EXPECT(!settings()->getBool("ShowHiddenGames"));

    commitUi(fixture, payload({{"Theme", member("string", "after-reset")}}));
    const auto resetRecord {fixture.revisions->getRevision(reset.revId)};
    EXPECT(resetRecord.has_value());
    if (resetRecord) {
        const CommitResult fromReset {store.rollback(reset.revId)};
        EXPECT(fromReset.status == CommitStatus::committed);
        EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE rev_id = " +
                                      std::to_string(fromReset.revId)) ==
               "Restored UI settings from " + resetRecord->createdAt);
    }

    const long long before {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    const CommitResult again {store.resetToSeed()};
    EXPECT(again.status == CommitStatus::noOp);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == before);
}

TEST_CASE(metadataRollbackReloadsMemory)
{
    resetSettings();
    Fixture fixture {"metadata-rollback"};
    ProfileMetadata metadata {sProfileId, *fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(metadata.commitMigrated("First", "dog", RevisionSource::seed,
                                   "Initial profile seed", error));
    const long long first {headRev(fixture, RevisionScopeType::profileMeta)};
    EXPECT(first > 0);
    EXPECT(metadata.commitMigrated("Second", "fox", RevisionSource::migration,
                                   "Migrated from Phase 1 files", error));
    EXPECT(metadata.displayName() == "Second");
    EXPECT(metadata.rollback(first, error));
    EXPECT(metadata.displayName() == "First");
    EXPECT(metadata.avatarId() == "dog");
    EXPECT(text(fixture.db(), "SELECT display_name FROM profile_meta") == "First");
    EXPECT(text(fixture.db(), "SELECT avatar_id FROM profile_meta") == "dog");
    EXPECT(text(fixture.db(), "SELECT source FROM revisions ORDER BY rev_id DESC LIMIT 1") ==
           "rollback");
    EXPECT(integer(fixture.db(), "SELECT restored_from FROM revisions ORDER BY rev_id DESC "
                                 "LIMIT 1") == first);
}

TEST_CASE(revisionSummaryRules)
{
    const std::map<std::string, std::string> defaults {
        {"ThemeColorScheme", ""}, {"ThemeFontSize", ""}, {"ThemeVariant", ""}};
    const std::string head {payload({{"ThemeColorScheme", member("string", "")},
                                     {"ThemeVariant", member("string", "")}})};
    const std::string theme {payload({{"ThemeColorScheme", member("string", "dark")},
                                      {"ThemeVariant", member("string", "x")}})};
    EXPECT(RevisionSummary::uiSettings(head, theme, defaults) ==
           "Theme options resolved by the theme");
    EXPECT(RevisionSummary::rollback("UI settings", "2026-11-30T01:02:03Z") ==
           "Restored UI settings from 2026-11-30T01:02:03Z");
    EXPECT(RevisionSummary::resetToSeed() == "Reset to Nix seed defaults");

    const std::string one {payload({{"Theme", member("string", "a")}})};
    EXPECT(RevisionSummary::uiSettings("{}", one, defaults) == "UI settings: Theme");
    const std::string four {
        payload({{"A", member("string", "1")}, {"B", member("string", "1")},
                 {"C", member("string", "1")}, {"D", member("string", "1")}})};
    EXPECT(RevisionSummary::uiSettings("{}", four, defaults) ==
           "UI settings: A, B, C and 1 more");
    const std::string prefsHead {
        payload({{"hidden", member("bool", "false")},
                 {"controller", member("string", "")}})};
    const std::string prefsNext {
        payload({{"hidden", member("bool", "true")},
                 {"controller", member("string", "pad")}})};
    EXPECT(RevisionSummary::scoped("Game preferences: A.sfc", prefsHead, prefsNext) ==
           "Game preferences: A.sfc: controller, hidden");
}

TEST_CASE(runtimeSummariesStayPinned)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"pinned-summaries"};
    ProfileSettings::Bundle bundle;
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(bundle, error));
    store.installSaveHandler();
    settings()->setString("Theme", "pinned");
    EXPECT(settings()->saveFile());
    // zp2.5b: an ordinary menu commit names the keys that changed, not just the scope.
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'ui_settings' "
                              "ORDER BY rev_id DESC LIMIT 1") == "UI settings: Theme");
    settings()->setString("ThemeColorScheme", "dark");
    settings()->setString("ThemeVariant", "grid");
    EXPECT(settings()->saveFile());
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'ui_settings' "
                              "ORDER BY rev_id DESC LIMIT 1") ==
           "UI settings: ThemeColorScheme, ThemeVariant");

    // Game prefs: the first commit names every carried field, the next only what changed.
    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = fixture.root.string();
    session.stateDirectory = (fixture.root / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore state {session, *fixture.database, *fixture.revisions};
    MetaDataList record {GAME_METADATA};
    record.setApplied("hidden", "true");
    const std::optional<ProfileRecordKey> key {
        ProfileRecordKey::fromPath("snes", ProfileRecordType::game, "A.sfc")};
    EXPECT(key.has_value());
    EXPECT(state.capture(*key, record));
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    // The first commit has no head, so every carried field is a change.
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'game_prefs' "
                              "ORDER BY rev_id DESC LIMIT 1") ==
           "Game preferences: A.sfc: altemulator, collectionsortname, controller, hidden, "
           "hidemetadata, screen");
    record.setApplied("hidden", "false");
    EXPECT(state.capture(*key, record));
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    // The second commit names only the field that differs from the active head.
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'game_prefs' "
                              "ORDER BY rev_id DESC LIMIT 1") == "Game preferences: A.sfc: hidden");

    // profile meta keeps its runtime summary.
    ProfileDatabaseTestSupport::seedProfileMetadata(fixture.databasePath, sProfileId, "D", "dog");
    ProfileMetadata metadata {sProfileId, *fixture.database, *fixture.revisions};
    std::string metaError;
    EXPECT(metadata.setDisplayName("Renamed", metaError));
    EXPECT(metadata.flush().status == ProfileState::FlushStatus::success);
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'profile_meta' "
                              "ORDER BY rev_id DESC LIMIT 1") == "Profile metadata");
}

TEST_CASE(labelsAndPinnedRetention)
{
    Fixture fixture {"labels"};
    const CommitResult first {commitUi(fixture, payload({{"Theme", member("string", "one")}}))};
    std::string error;
    EXPECT(!fixture.revisions->setLabelAndPin(RevisionScopeType::uiSettings, "", first.revId,
                                              std::string(65, 'a'), false, error));
    EXPECT(!fixture.revisions->setLabelAndPin(RevisionScopeType::uiSettings, "", first.revId,
                                              std::string {"bad\tlabel"}, false, error));
    EXPECT(!fixture.revisions->setLabelAndPin(RevisionScopeType::uiSettings, "", first.revId,
                                              std::string {"\xff"}, false, error));
    EXPECT(fixture.revisions->setLabelAndPin(RevisionScopeType::uiSettings, "", first.revId,
                                             "keep", true, error));
    for (int index {0}; index < 60; ++index) {
        commitUi(fixture,
                 payload({{"Theme", member("string", std::to_string(index))}}));
    }
    const std::vector<RevisionRecord> revisions {
        fixture.revisions->listRevisions(RevisionScopeType::uiSettings, "")};
    bool pinnedPresent {false};
    for (const RevisionRecord& revision : revisions) {
        if (revision.revId == first.revId)
            pinnedPresent = revision.pinned;
    }
    EXPECT(pinnedPresent);
    EXPECT(revisions.size() <= 52);
}

TEST_CASE(recordRollbackSummariesUseTheScopeLabel)
{
    resetSettings();
    Fixture fixture {"record-summaries"};
    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = fixture.root.string();
    session.stateDirectory = (fixture.root / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore state {session, *fixture.database, *fixture.revisions};
    const std::optional<ProfileRecordKey> key {
        ProfileRecordKey::fromPath("snes", ProfileRecordType::game, "A.sfc")};
    EXPECT(key.has_value());
    MetaDataList firstPrefs {GAME_METADATA};
    firstPrefs.setApplied("hidden", "true");
    EXPECT(state.capture(*key, firstPrefs));
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    const auto firstHead {fixture.revisions->getActiveHead(
        RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(firstHead.has_value());

    MetaDataList secondPrefs {GAME_METADATA};
    secondPrefs.setApplied("hidden", "false");
    secondPrefs.setApplied("controller", "pad");
    EXPECT(state.capture(*key, secondPrefs));
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    std::string error;
    EXPECT(state.rollbackGamePrefs(*key, firstHead->revId, error));
    const auto rollbackHead {fixture.revisions->getActiveHead(
        RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(rollbackHead.has_value());
    if (rollbackHead && firstHead)
        EXPECT(rollbackHead->summary ==
               "Restored Game preferences: A.sfc from " + firstHead->createdAt);

    // system prefs
    state.setAlternativeEmulator("Emu One");
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    const auto systemHead {fixture.revisions->getActiveHead(
        RevisionScopeType::systemPrefs, "snes")};
    EXPECT(systemHead.has_value());
    state.setAlternativeEmulator("Emu Two");
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    EXPECT(state.rollbackSystemPrefs(systemHead->revId, error));
    const auto systemRollback {fixture.revisions->getActiveHead(
        RevisionScopeType::systemPrefs, "snes")};
    EXPECT(systemRollback.has_value());
    if (systemHead && systemRollback)
        EXPECT(systemRollback->summary ==
               "Restored System preferences from " + systemHead->createdAt);
}

TEST_CASE(historyRefreshReappliesRecordsAndRecordsCallbacks)
{
    resetSettings();
    Fixture fixture {"refresh"};
    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = fixture.root.string();
    session.stateDirectory = (fixture.root / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore store {session, *fixture.database, *fixture.revisions};
    MetaDataList record {GAME_METADATA};
    record.setApplied("hidden", "true");
    const std::optional<ProfileRecordKey> key {
        ProfileRecordKey::fromPath("snes", ProfileRecordType::game, "A.sfc")};
    EXPECT(key.has_value());
    EXPECT(store.capture(*key, record));
    EXPECT(store.flush().status == ProfileState::FlushStatus::success);

    MetaDataList live {GAME_METADATA};
    live.setApplied("hidden", "false");
    ProfileHistory::applyGamePrefs(store, {{*key, &live}});
    EXPECT(live.get("hidden") == "true");

    ProfileHistory::Refresh refresh;
    int locale {0};
    int uiMode {0};
    int transitions {0};
    int menuColors {0};
    int reloadAll {0};
    int system {0};
    int game {0};
    int meta {0};
    refresh.uiSettings.locale = [&locale]() { ++locale; };
    refresh.uiSettings.uiMode = [&uiMode]() { ++uiMode; };
    refresh.uiSettings.themeTransitions = [&transitions]() { ++transitions; };
    refresh.uiSettings.menuColors = [&menuColors]() { ++menuColors; };
    refresh.uiSettings.reloadAll = [&reloadAll]() { ++reloadAll; };
    refresh.systemPrefs = [&system](SystemData*) { ++system; };
    refresh.gamePrefs = [&game](SystemData*, const std::vector<ProfileRecordKey>&) { ++game; };
    refresh.profileMeta = [&meta]() { ++meta; };
    refresh.uiSettings.locale();
    refresh.uiSettings.uiMode();
    refresh.uiSettings.themeTransitions();
    refresh.uiSettings.menuColors();
    refresh.uiSettings.reloadAll();
    refresh.systemPrefs(nullptr);
    refresh.gamePrefs(nullptr, {*key});
    refresh.profileMeta();
    EXPECT(locale == 1 && uiMode == 1 && transitions == 1 && menuColors == 1 &&
           reloadAll == 1 && system == 1 && game == 1 && meta == 1);
}

TEST_CASE(flushBeforeRollbackFlushesPastTheNoStagedChangePrecondition)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"flush"};
    // A minimal profile-mode session so flushForHistory sees the real stores.
    const fs::path home {fixture.root / "home"};
    const fs::path appdata {home / "ES-DE"};
    fs::create_directories(appdata / "settings");
    const fs::path avatars {fixture.root / "avatars.json"};
    const fs::path catalog {fixture.root / "catalog.json"};
    const fs::path bundle {fixture.root / "bundle.json"};
    ProfileDatabaseTestSupport::seedProfileMetadata(fixture.databasePath, sProfileId, "D", "dog");
    std::ofstream {avatars} << "{\"version\":1,\"default\":\"dog\",\"avatars\":[{\"id\":"
                               "\"dog\",\"file\":\"dog.png\",\"label\":\"Dog\"}]}\n";
    std::ofstream {bundle} << "{\"schema\":\"nitropie.profile-settings\",\"version\":1,"
                              "\"policy\":[],\"profiles\":[{\"id\":\"" << sProfileId
                           << "\",\"settingsSeed\":[],\"metadataSeed\":{\"displayName\":"
                              "\"D\",\"avatar\":\"dog\"}}]}\n";
    std::ofstream {catalog} << "{\"version\":1,\"default\":\"" << sProfileId
                            << "\",\"libraryRoot\":\"" << appdata.string()
                            << "\",\"avatarManifest\":\"" << avatars.string()
                            << "\",\"profiles\":[{\"id\":\"" << sProfileId
                            << "\",\"metadata\":\"" << (fixture.root / "profile.json").string()
                            << "\",\"home\":\"" << home.string() << "\",\"appdata\":\""
                            << appdata.string() << "\",\"saves\":\"" << home.string()
                            << "/saves\",\"xdgConfigHome\":\"" << home.string()
                            << "/.config\",\"xdgDataHome\":\"" << home.string()
                            << "/.local/share\",\"xdgStateHome\":\"" << home.string()
                            << "/.local/state\",\"xdgCacheHome\":\"" << home.string()
                            << "/.cache\"}]}\n";
    std::ofstream {fixture.root / "profile.json"}
        << "{\"schema\":\"nitropie.profile\",\"version\":1,\"id\":\"" << sProfileId
        << "\",\"displayName\":\"D\",\"avatar\":\"dog\"}\n";
    setenv("NITROPIE_PROFILE_CATALOG", catalog.string().c_str(), 1);
    setenv("NITROPIE_PROFILE_ID", sProfileId, 1);
    setenv("NITROPIE_PROFILE_SETTINGS", bundle.string().c_str(), 1);
    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());
    ProfileState::Store* store {ProfileMode::storeForSystem("snes", false)};
    EXPECT(store != nullptr);
    if (store == nullptr) {
        ProfileMode::initialize();
        unsetenv("NITROPIE_PROFILE_CATALOG");
        unsetenv("NITROPIE_PROFILE_ID");
        unsetenv("NITROPIE_PROFILE_SETTINGS");
        return;
    }
    MetaDataList record {GAME_METADATA};
    record.setApplied("hidden", "true");
    const std::optional<ProfileRecordKey> key {
        ProfileRecordKey::fromPath("snes", ProfileRecordType::game, "A.sfc")};
    EXPECT(key.has_value());
    EXPECT(store->capture(*key, record));
    std::string error;
    EXPECT(ProfileMode::flushForHistory(error));
    const long long target {revisionRevFor(fixture, "snes:game:A.sfc")};

    // A pending edit is flushed by flushForHistory, then the rollback succeeds.
    MetaDataList pending {GAME_METADATA};
    pending.setApplied("hidden", "false");
    pending.setApplied("controller", "pad");
    EXPECT(store->capture(*key, pending));
    // Without the flush the rollback refuses because of the staged change.
    EXPECT(!static_cast<ProfileState::SqliteStore*>(store)->rollbackGamePrefs(
        *key, 1, error));
    EXPECT(ProfileMode::flushForHistory(error));
    EXPECT(static_cast<ProfileState::SqliteStore*>(store)->rollbackGamePrefs(
        *key, target, error));

    // A failing settings save aborts before any store write: no revision is added and the
    // in-memory settings keep their value.
    const long long beforeFailure {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    const std::string themeBefore {settings()->getString("Theme")};
    settings()->setString("Theme", "pending-before-failure");
    Settings::getInstance()->setProfileSaveHandler([]() { return false; });
    EXPECT(!ProfileMode::flushForHistory(error));
    EXPECT(!error.empty());
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == beforeFailure);
    EXPECT(settings()->getString("Theme") == "pending-before-failure");
    Settings::getInstance()->clearProfileSaveHandler();
    ProfileMode::initialize();
    unsetenv("NITROPIE_PROFILE_CATALOG");
    unsetenv("NITROPIE_PROFILE_ID");
    unsetenv("NITROPIE_PROFILE_SETTINGS");
}

TEST_CASE(failingMetadataFlushAbortsFlushForHistory)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"metadata-flush-failure"};
    const fs::path home {fixture.root / "home"};
    const fs::path appdata {home / "ES-DE"};
    fs::create_directories(appdata / "settings");
    const fs::path avatars {fixture.root / "avatars.json"};
    const fs::path catalog {fixture.root / "catalog.json"};
    const fs::path bundle {fixture.root / "bundle.json"};
    ProfileDatabaseTestSupport::seedProfileMetadata(fixture.databasePath, sProfileId, "First",
                                                    "dog");
    std::ofstream {avatars} << "{\"version\":1,\"default\":\"dog\",\"avatars\":[{\"id\":"
                               "\"dog\",\"file\":\"dog.png\",\"label\":\"Dog\"}]}\n";
    std::ofstream {bundle} << "{\"schema\":\"nitropie.profile-settings\",\"version\":1,"
                              "\"policy\":[],\"profiles\":[{\"id\":\"" << sProfileId
                           << "\",\"settingsSeed\":[],\"metadataSeed\":{\"displayName\":"
                              "\"First\",\"avatar\":\"dog\"}}]}\n";
    std::ofstream {catalog} << "{\"version\":1,\"default\":\"" << sProfileId
                            << "\",\"libraryRoot\":\"" << appdata.string()
                            << "\",\"avatarManifest\":\"" << avatars.string()
                            << "\",\"profiles\":[{\"id\":\"" << sProfileId
                            << "\",\"metadata\":\"" << (fixture.root / "profile.json").string()
                            << "\",\"home\":\"" << home.string() << "\",\"appdata\":\""
                            << appdata.string() << "\",\"saves\":\"" << home.string()
                            << "/saves\",\"xdgConfigHome\":\"" << home.string()
                            << "/.config\",\"xdgDataHome\":\"" << home.string()
                            << "/.local/share\",\"xdgStateHome\":\"" << home.string()
                            << "/.local/state\",\"xdgCacheHome\":\"" << home.string()
                            << "/.cache\"}]}\n";
    std::ofstream {fixture.root / "profile.json"}
        << "{\"schema\":\"nitropie.profile\",\"version\":1,\"id\":\"" << sProfileId
        << "\",\"displayName\":\"First\",\"avatar\":\"dog\"}\n";
    setenv("NITROPIE_PROFILE_CATALOG", catalog.string().c_str(), 1);
    setenv("NITROPIE_PROFILE_ID", sProfileId, 1);
    setenv("NITROPIE_PROFILE_SETTINGS", bundle.string().c_str(), 1);
    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());
    ProfileMetadata* metadata {ProfileMode::metadata()};
    EXPECT(metadata != nullptr);
    if (metadata == nullptr) {
        unsetenv("NITROPIE_PROFILE_CATALOG");
        unsetenv("NITROPIE_PROFILE_ID");
        unsetenv("NITROPIE_PROFILE_SETTINGS");
        return;
    }
    std::string error;
    EXPECT(metadata->setDisplayName("Renamed", error));
    EXPECT(metadata->hasPendingWrites());
    const long long beforeCount {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    EXPECT(exec(fixture.db(), "CREATE TRIGGER fail_meta BEFORE INSERT ON revisions WHEN "
                              "NEW.scope_type = 'profile_meta' BEGIN SELECT RAISE(ABORT, "
                              "'injected metadata failure'); END"));
    EXPECT(!ProfileMode::flushForHistory(error));
    EXPECT(!error.empty());
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == beforeCount);
    EXPECT(metadata->hasPendingWrites());
    EXPECT(exec(fixture.db(), "DROP TRIGGER fail_meta"));
    unsetenv("NITROPIE_PROFILE_CATALOG");
    unsetenv("NITROPIE_PROFILE_ID");
    unsetenv("NITROPIE_PROFILE_SETTINGS");
}

TEST_CASE(uiEffectTableKeysExistAndAreComplete)
{
    resetSettings();
    settings()->resetPersistableToDefaults();
    for (const ProfileHistory::UiEffect& entry : ProfileHistory::uiEffectTable()) {
        Settings::Type type;
        if (!settings()->settingType(entry.key, type))
            std::cerr << "missing key: " << entry.key << std::endl;
    }
    // The expected key list is pinned. es-app/tests/menu_effects_check.py re-checks the setter
    // tables against GuiSettings.h; diff the key column here when a menu changes.
    const std::string pinned {
        "AlternativeEmulatorPerGame ApplicationLanguage ApplicationUpdaterFrequency ApplicationUpdaterPrereleases BluetoothAudioMode CollectionCustomGrouping CollectionSystemsAuto CollectionSystemsCustom CustomEventScripts CustomEventScriptsBrowsing CustomEventScriptsBrowsingNonBlocking Debug DebugMode DefaultSortOrder DisableComposition DisplayClock DisplayGPUStatistics DisplayIndex EnableMenuKidMode FavFirstCustom FavStarCustom FavoritesAddButton FavoritesFirst FavoritesStar FoldersOnTop ForceFull ForceKid ForceKiosk GamelistFilters ImporterRemoveEntries ImporterStripSpecialChars ImporterTargetSystem InputControllerType InputDeviceNotifications InputIgnoreKeyboard InputOnlyFirstController InputSwapButtons KeyboardQuitShortcut LaunchScreenDuration ListScrollOverlay MAMENameStripExtraInfo MaxVRAM MediaDirectory MediaViewerHelpPrompts MediaViewerKeepVideoRunning MediaViewerScreenshotScanlines MediaViewerShowTypes MediaViewerStretchVideos MediaViewerVideoAudio MediaViewerVideoBlur MediaViewerVideoScanlines MenuBlurBackground MenuColorScheme MenuOpeningEffect MiximageBoxSize MiximageCoverFallback MiximageFileFormat MiximageGenerate MiximageIncludeBox MiximageIncludeMarquee MiximageIncludePhysicalMedia MiximageOverwrite MiximagePhysicalMediaSize MiximageRemoveLetterboxes MiximageRemovePillarboxes MiximageResolution MiximageRotateHorizontalBoxes MiximageScreenshotAspectThreshold MiximageScreenshotBlankAreasColor MiximageScreenshotHorizontalFit MiximageScreenshotScaling MiximageScreenshotVerticalFit NavigationSounds ParseGamelistOnly QuickSystemSelect RandomEntryButton RunInBackground SaveGamelistsMode Scrape3DBoxes ScrapeBackCovers ScrapeCovers ScrapeFanArt ScrapeGameNames ScrapeManuals ScrapeMarquees ScrapeMetadata ScrapePhysicalMedia ScrapeRatings ScrapeScreenshots ScrapeTitleScreens ScrapeVideos Scraper ScraperAutomaticRemoveDots ScraperConvertUnderscores ScraperExcludeRecursively ScraperFilter ScraperIncludeFolders ScraperInteractive ScraperLanguage ScraperOverwriteData ScraperPasswordScreenScraper ScraperRegion ScraperRegionFallback ScraperRespectExclusions ScraperRetryOnErrorTimer ScraperSearchFileHash ScraperSearchFileHashMaxSize ScraperSearchMetadataName ScraperSemiautomatic ScraperUseAccountScreenScraper ScraperUsernameScreenScraper ScreenRotate ScreensaverControls ScreensaverSlideshowCustomDir ScreensaverSlideshowCustomImages ScreensaverSlideshowGameInfo ScreensaverSlideshowOnlyFavorites ScreensaverSlideshowRecurse ScreensaverSlideshowScanlines ScreensaverStretchImages ScreensaverStretchVideos ScreensaverType ScreensaverVideoAudio ScreensaverVideoBlur ScreensaverVideoGameInfo ScreensaverVideoOnlyFavorites ScreensaverVideoScanlines ShowHelpPrompts ShowHiddenFiles ShowHiddenGames ShowQuitMenu SoundVolumeNavigation SoundVolumeVideos StartupSystem StartupView SystemStatusBattery SystemStatusBatteryPercentage SystemStatusBluetooth SystemStatusCellular SystemStatusEthernet SystemStatusWifi SystemsSorting Theme ThemeAspectRatio ThemeColorScheme ThemeFontSize ThemeLanguage ThemeTransitions ThemeVariant ThemeVariantTriggers UIMode VideoUpscaleFrameRate ViewsVideoAudio VirtualKeyboard"};
    std::set<std::string> expected;
    std::string key;
    for (const char character : pinned) {
        if (character == ' ') {
            if (!key.empty())
                expected.insert(key);
            key.clear();
        }
        else {
            key.push_back(character);
        }
    }
    if (!key.empty())
        expected.insert(key);
    std::set<std::string> actual;
    for (const ProfileHistory::UiEffect& entry : ProfileHistory::uiEffectTable())
        actual.insert(entry.key);
    EXPECT(actual == expected);
}

TEST_CASE(uiEffectsForOneKeyPerEffectGroup)
{
    const ProfileHistory::Effects locale {
        ProfileHistory::effectsFor({"ApplicationLanguage"})};
    EXPECT(locale.known);
    EXPECT((locale.direct & ProfileHistory::kLocale) != 0);
    EXPECT((locale.flags & ProfileHistory::kReloading) != 0);

    const ProfileHistory::Effects theme {ProfileHistory::effectsFor({"ThemeVariant"})};
    EXPECT(theme.known);
    EXPECT((theme.flags & ProfileHistory::kReloading) != 0);
    EXPECT(theme.direct == ProfileHistory::kNoDirect);

    const ProfileHistory::Effects menu {ProfileHistory::effectsFor({"MenuColorScheme"})};
    EXPECT(menu.known);
    EXPECT((menu.direct & ProfileHistory::kMenuColors) != 0);

    const ProfileHistory::Effects audio {ProfileHistory::effectsFor({"AudioOutputDevice"})};
    EXPECT(!audio.known);
}

TEST_CASE(everyGuiSettingsSetterIsMappedOrMechanics)
{
    // Pinned from es-app/src/guis/GuiSettings.h; es-app/tests/menu_effects_check.py re-checks it.
    const std::string setters {
        "setInvalidateCachedBackground setNeedsClearHelpPromptsImageCache "
        "setNeedsCollectionsUpdate setNeedsGoToGroupedCollections setNeedsGoToStart "
        "setNeedsGoToSystem setNeedsReloading setNeedsResetFilters setNeedsRescanROMDirectory "
        "setNeedsSorting setNeedsSortingCollections setNeedsUpdateStatusComponents"};
    std::set<std::string> expected;
    std::string name;
    for (const char character : setters) {
        if (character == ' ') {
            if (!name.empty())
                expected.insert(name);
            name.clear();
        }
        else {
            name.push_back(character);
        }
    }
    if (!name.empty())
        expected.insert(name);
    std::set<std::string> actual;
    for (const ProfileHistory::UiFlagSetter& entry : ProfileHistory::uiFlagSetters())
        actual.insert(entry.setter);
    EXPECT(actual == expected);
    // Every flag a setter can set is used by at least one key row.
    for (const ProfileHistory::UiFlagSetter& entry : ProfileHistory::uiFlagSetters()) {
        bool used {false};
        for (const ProfileHistory::UiEffect& row : ProfileHistory::uiEffectTable())
            used = used || (row.flags & entry.flag) != 0;
        EXPECT(used);
    }
}

TEST_CASE(uiEffectsForAKeyWithoutLiveEffectAreEmpty)
{
    // SaveGamelistsMode is in the table (the menu writes it) with neither a flag nor a call.
    const ProfileHistory::Effects effects {ProfileHistory::effectsFor({"SaveGamelistsMode"})};
    EXPECT(effects.known);
    EXPECT(effects.flags == ProfileHistory::kNoFlag);
    EXPECT(effects.direct == ProfileHistory::kNoDirect);
}

TEST_CASE(uiEffectsForAnUnchangedPayloadAreEmpty)
{
    const std::string payloadText {payload({{"ApplicationLanguage", member("string", "en")},
                                            {"MenuColorScheme", member("string", "dark")}})};
    const ProfileHistory::Effects effects {
        ProfileHistory::effectsFor(ProfileHistory::changedUiSettings(payloadText, payloadText))};
    EXPECT(effects.flags == ProfileHistory::kNoFlag);
    EXPECT(effects.direct == ProfileHistory::kNoDirect);
    EXPECT(effects.known);
}

TEST_CASE(uiRefreshFiresOnlyTheChangedClass)
{
    ProfileHistory::UiSettingsRefresh refresh;
    int locale {0};
    int uiMode {0};
    int transitions {0};
    int menuColors {0};
    int reloadAll {0};
    refresh.locale = [&locale]() { ++locale; };
    refresh.uiMode = [&uiMode]() { ++uiMode; };
    refresh.themeTransitions = [&transitions]() { ++transitions; };
    refresh.menuColors = [&menuColors]() { ++menuColors; };
    refresh.reloadAll = [&reloadAll]() { ++reloadAll; };
    const std::string empty {"{}"};
    for (const ProfileHistory::UiEffect& entry : ProfileHistory::uiEffectTable()) {
        if (entry.direct == ProfileHistory::kNoDirect)
            continue;
        const std::string changedPayload {payload({{entry.key, member("string", "changed")}})};
        ProfileHistory::applyDirectEffects(
            refresh, ProfileHistory::effectsFor(
                         ProfileHistory::changedUiSettings(empty, changedPayload)));
    }
    unsigned expectedLocale {0}, expectedUiMode {0}, expectedTransitions {0};
    unsigned expectedMenu {0}, expectedReload {0};
    for (const ProfileHistory::UiEffect& entry : ProfileHistory::uiEffectTable()) {
        expectedLocale += (entry.direct & ProfileHistory::kLocale) != 0;
        expectedUiMode += (entry.direct & ProfileHistory::kUiMode) != 0;
        expectedTransitions += (entry.direct & ProfileHistory::kThemeTransitions) != 0;
        expectedMenu += (entry.direct & ProfileHistory::kMenuColors) != 0;
        expectedReload += (entry.direct & ProfileHistory::kReloadAll) != 0;
    }
    EXPECT(locale == static_cast<int>(expectedLocale));
    EXPECT(uiMode == static_cast<int>(expectedUiMode));
    EXPECT(transitions == static_cast<int>(expectedTransitions));
    EXPECT(menuColors == static_cast<int>(expectedMenu));
    EXPECT(reloadAll == static_cast<int>(expectedReload));
}

TEST_CASE(flushFailureAbortsWithNoWritesAndNoMemoryChange)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"flush-failure"};
    const CommitResult first {commitUi(fixture, payload({{"Theme", member("string", "one")}}))};
    EXPECT(first.status == CommitStatus::committed);
    const long long before {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    const std::string themeBefore {settings()->getString("Theme")};
    settings()->setProfileSaveHandler([]() { return false; });
    std::string error;
    EXPECT(!ProfileMode::flushForHistory(error));
    EXPECT(!error.empty());
    settings()->clearProfileSaveHandler();
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == before);
    EXPECT(settings()->getString("Theme") == themeBefore);
}

TEST_CASE(gamePrefsRollbackInvariants)
{
    resetSettings();
    Fixture fixture {"game-invariants"};
    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = fixture.root.string();
    session.stateDirectory = (fixture.root / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore state {session, *fixture.database, *fixture.revisions};
    const std::optional<ProfileRecordKey> key {
        ProfileRecordKey::fromPath("snes", ProfileRecordType::game, "A.sfc")};
    EXPECT(key.has_value());
    EXPECT(exec(fixture.db(),
                "INSERT INTO play_status (system, record_type, record_path, favorite) "
                "VALUES ('snes', 'game', 'B.sfc', 1)"));
    const std::string playStatusBefore {
        text(fixture.db(), "SELECT group_concat(system || record_type || record_path || favorite) "
                           "FROM play_status")};
    MetaDataList firstPrefs {GAME_METADATA};
    firstPrefs.setApplied("hidden", "true");
    EXPECT(state.capture(*key, firstPrefs));
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    const long long firstHead {headRev(fixture, RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(firstHead > 0);
    MetaDataList secondPrefs {GAME_METADATA};
    secondPrefs.setApplied("hidden", "false");
    secondPrefs.setApplied("controller", "pad");
    EXPECT(state.capture(*key, secondPrefs));
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    const long long secondHead {headRev(fixture, RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(secondHead > firstHead);

    std::string error;
    const long long beforeNoOp {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    ProfileState::SqliteStore::RollbackOutcome noOpOutcome {
        ProfileState::SqliteStore::RollbackOutcome::committed};
    EXPECT(state.rollbackGamePrefs(*key, secondHead, error, noOpOutcome));
    EXPECT(noOpOutcome == ProfileState::SqliteStore::RollbackOutcome::noOp);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == beforeNoOp);
    EXPECT(headRev(fixture, RevisionScopeType::gamePrefs, "snes:game:A.sfc") == secondHead);

    ProfileState::SqliteStore::RollbackOutcome committedOutcome {
        ProfileState::SqliteStore::RollbackOutcome::noOp};
    EXPECT(state.rollbackGamePrefs(*key, firstHead, error, committedOutcome));
    EXPECT(committedOutcome == ProfileState::SqliteStore::RollbackOutcome::committed);
    const long long restored {
        headRev(fixture, RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(restored > secondHead);
    EXPECT(text(fixture.db(), "SELECT source FROM revisions WHERE rev_id = " +
                                  std::to_string(restored)) == "rollback");
    EXPECT(integer(fixture.db(), "SELECT restored_from FROM revisions WHERE rev_id = " +
                                     std::to_string(restored)) == firstHead);
    EXPECT(integer(fixture.db(), "SELECT parent_rev_id FROM revisions WHERE rev_id = " +
                                     std::to_string(restored)) == secondHead);
    EXPECT(integer(fixture.db(), "SELECT hidden FROM game_prefs WHERE record_path = 'A.sfc'") == 1);
    EXPECT(text(fixture.db(), "SELECT group_concat(system || record_type || record_path || "
                              "favorite) FROM play_status") == playStatusBefore);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions WHERE scope_type != "
                                 "'game_prefs'") == 0);

    // Undo: roll back to the revision that was head before the rollback.
    EXPECT(state.rollbackGamePrefs(*key, secondHead, error));
    const long long undone {headRev(fixture, RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(integer(fixture.db(), "SELECT restored_from FROM revisions WHERE rev_id = " +
                                     std::to_string(undone)) == secondHead);
    EXPECT(integer(fixture.db(), "SELECT parent_rev_id FROM revisions WHERE rev_id = " +
                                     std::to_string(undone)) == restored);
    EXPECT(integer(fixture.db(), "SELECT hidden FROM game_prefs WHERE record_path = 'A.sfc'") == 0);
    EXPECT(text(fixture.db(), "SELECT controller FROM game_prefs WHERE record_path = 'A.sfc'") ==
           "pad");
}

TEST_CASE(systemPrefsRollbackInvariants)
{
    resetSettings();
    Fixture fixture {"system-invariants"};
    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = fixture.root.string();
    session.stateDirectory = (fixture.root / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore state {session, *fixture.database, *fixture.revisions};
    EXPECT(exec(fixture.db(),
                "INSERT INTO play_status (system, record_type, record_path, favorite) "
                "VALUES ('snes', 'game', 'B.sfc', 1)"));
    const std::string playStatusBefore {
        text(fixture.db(), "SELECT group_concat(system || record_type || record_path || favorite) "
                           "FROM play_status")};
    state.setAlternativeEmulator("Emu One");
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    const long long firstHead {headRev(fixture, RevisionScopeType::systemPrefs, "snes")};
    EXPECT(firstHead > 0);
    state.setAlternativeEmulator("Emu Two");
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    const long long secondHead {headRev(fixture, RevisionScopeType::systemPrefs, "snes")};
    EXPECT(secondHead > firstHead);

    std::string error;
    const long long beforeNoOp {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    ProfileState::SqliteStore::RollbackOutcome noOpOutcome {
        ProfileState::SqliteStore::RollbackOutcome::committed};
    EXPECT(state.rollbackSystemPrefs(secondHead, error, noOpOutcome));
    EXPECT(noOpOutcome == ProfileState::SqliteStore::RollbackOutcome::noOp);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == beforeNoOp);
    EXPECT(headRev(fixture, RevisionScopeType::systemPrefs, "snes") == secondHead);

    ProfileState::SqliteStore::RollbackOutcome committedOutcome {
        ProfileState::SqliteStore::RollbackOutcome::noOp};
    EXPECT(state.rollbackSystemPrefs(firstHead, error, committedOutcome));
    EXPECT(committedOutcome == ProfileState::SqliteStore::RollbackOutcome::committed);
    const long long restored {headRev(fixture, RevisionScopeType::systemPrefs, "snes")};
    EXPECT(restored > secondHead);
    EXPECT(text(fixture.db(), "SELECT source FROM revisions WHERE rev_id = " +
                                  std::to_string(restored)) == "rollback");
    EXPECT(integer(fixture.db(), "SELECT restored_from FROM revisions WHERE rev_id = " +
                                     std::to_string(restored)) == firstHead);
    EXPECT(integer(fixture.db(), "SELECT parent_rev_id FROM revisions WHERE rev_id = " +
                                     std::to_string(restored)) == secondHead);
    EXPECT(text(fixture.db(), "SELECT alternative_emulator FROM system_prefs WHERE "
                              "system = 'snes'") == "Emu One");
    EXPECT(text(fixture.db(), "SELECT group_concat(system || record_type || record_path || "
                              "favorite) FROM play_status") == playStatusBefore);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions WHERE scope_type != "
                                 "'system_prefs'") == 0);

    EXPECT(state.rollbackSystemPrefs(secondHead, error));
    EXPECT(text(fixture.db(), "SELECT alternative_emulator FROM system_prefs WHERE "
                              "system = 'snes'") == "Emu Two");
}

TEST_CASE(metadataRollbackRefusesAStagedChange)
{
    resetSettings();
    Fixture fixture {"metadata-staged"};
    ProfileMetadata metadata {sProfileId, *fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(metadata.commitMigrated("First", "dog", RevisionSource::seed, "Initial profile seed",
                                   error));
    const long long first {headRev(fixture, RevisionScopeType::profileMeta)};
    EXPECT(metadata.setDisplayName("Renamed", error));
    EXPECT(metadata.hasPendingWrites());
    const long long before {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    EXPECT(!metadata.rollback(first, error));
    EXPECT(error.find("staged changes") != std::string::npos);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == before);
    EXPECT(metadata.displayName() == "Renamed");
    EXPECT(metadata.hasPendingWrites());
}

TEST_CASE(metadataFlushThenRollbackAppendsTheRestoredName)
{
    resetSettings();
    Fixture fixture {"metadata-flush"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(fixture.databasePath, sProfileId,
                                                           "First", "dog"));
    ProfileMetadata metadata {sProfileId, *fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(metadata.setDisplayName("Renamed", error));
    EXPECT(metadata.flush().status == ProfileState::FlushStatus::success);
    const long long first {headRev(fixture, RevisionScopeType::profileMeta)};
    EXPECT(first > 0);
    EXPECT(metadata.setDisplayName("Third", error));
    EXPECT(metadata.flush().status == ProfileState::FlushStatus::success);
    EXPECT(!metadata.hasPendingWrites());
    EXPECT(metadata.rollback(first, error));
    EXPECT(metadata.displayName() == "Renamed");
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions WHERE scope_type = "
                                 "'profile_meta'") == 3);
    EXPECT(text(fixture.db(), "SELECT display_name FROM profile_meta") == "Renamed");
}

TEST_CASE(resetToSeedFailureLeavesMemoryAndDatabaseUntouched)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"reset-failure"};
    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ShowHiddenGames", "bool", "false"}};
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(bundle, error));
    commitUi(fixture, payload({{"Theme", member("string", "current")}}));
    const long long beforeCount {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    const long long beforeHead {headRev(fixture, RevisionScopeType::uiSettings)};
    const std::string beforeTheme {settings()->getString("Theme")};
    // The seed changes ShowHiddenGames, so a failed reset must leave it at its pre-call value.
    settings()->setBool("ShowHiddenGames", true);
    settings()->clearUnsavedChanges();
    EXPECT(exec(fixture.db(), "CREATE TRIGGER fail_reset BEFORE INSERT ON revisions WHEN "
                              "NEW.scope_type = 'ui_settings' BEGIN SELECT RAISE(ABORT, "
                              "'injected reset failure'); END"));
    const CommitResult result {store.resetToSeed()};
    EXPECT(result.status == CommitStatus::failure);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == beforeCount);
    EXPECT(headRev(fixture, RevisionScopeType::uiSettings) == beforeHead);
    EXPECT(settings()->getString("Theme") == beforeTheme);
    EXPECT(settings()->getBool("ShowHiddenGames"));
    EXPECT(exec(fixture.db(), "DROP TRIGGER fail_reset"));
}

TEST_CASE(settingsRollbackRefusesUnsavedChanges)
{
    resetSettings();
    HandlerReset guard;
    Fixture fixture {"unsaved"};
    ProfileSettings::Bundle bundle;
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(bundle, error));
    const CommitResult first {commitUi(fixture, payload({{"Theme", member("string", "one")}}))};
    const long long before {integer(fixture.db(), "SELECT count(*) FROM revisions")};
    settings()->setString("Theme", "edited-not-flushed");
    EXPECT(settings()->hasUnsavedChanges());
    const CommitResult refused {store.rollback(first.revId == 0 ? 0 : first.revId)};
    EXPECT(refused.status == CommitStatus::failure);
    EXPECT(refused.error.find("unsaved changes") != std::string::npos);
    EXPECT(integer(fixture.db(), "SELECT count(*) FROM revisions") == before);
    EXPECT(settings()->getString("Theme") == "edited-not-flushed");
    settings()->clearUnsavedChanges();
    EXPECT(store.rollback(first.revId).status == CommitStatus::noOp);
}

TEST_CASE(screenFlagTableCoversEveryBitExactlyOnce)
{
    std::set<unsigned> flags;
    const std::vector<ProfileHistory::ScreenFlagRow>& rows {ProfileHistory::screenFlagRows()};
    for (const ProfileHistory::ScreenFlagRow& row : rows) {
        EXPECT(row.flag != 0);
        EXPECT((row.flag & (row.flag - 1)) == 0);
        EXPECT(flags.insert(row.flag).second);
    }
    // Pointer-to-member has no ordering, so distinctness is checked pairwise.
    for (std::size_t left {0}; left < rows.size(); ++left)
        for (std::size_t right {left + 1}; right < rows.size(); ++right)
            EXPECT(rows[left].field != rows[right].field);
    // The table has one row per restore-reachable needs-flag. setInvalidateCachedBackground is a
    // GuiSettings needs-flag but a direct effect here, and close-menu is menu mechanics.
    std::set<unsigned> setterFlags;
    for (const ProfileHistory::UiFlagSetter& setter : ProfileHistory::uiFlagSetters()) {
        if (std::string {setter.setter} == "setInvalidateCachedBackground")
            continue;
        setterFlags.insert(setter.flag);
    }
    EXPECT(flags == setterFlags);
}

TEST_CASE(applyFlagsSetsExactlyTheGivenBits)
{
    const unsigned none {0};
    ProfileHistory::ScreenFlags flags;
    ProfileHistory::applyFlags(none, flags);
    for (const ProfileHistory::ScreenFlagRow& row : ProfileHistory::screenFlagRows())
        EXPECT(!(flags.*(row.field)));

    const unsigned chosen {ProfileHistory::kSorting | ProfileHistory::kGoToStart};
    ProfileHistory::applyFlags(chosen, flags);
    for (const ProfileHistory::ScreenFlagRow& row : ProfileHistory::screenFlagRows())
        EXPECT((flags.*(row.field)) == ((row.flag & chosen) != 0));

    // A second call replaces, it does not accumulate.
    ProfileHistory::applyFlags(ProfileHistory::kRescanROMDirectory, flags);
    for (const ProfileHistory::ScreenFlagRow& row : ProfileHistory::screenFlagRows())
        EXPECT((flags.*(row.field)) == (row.flag == ProfileHistory::kRescanROMDirectory));
}

TEST_CASE(goToSystemTargetPrefersCurrentThenFirstThenNothing)
{
    // The targets are opaque sentinels: goToSystemTarget only compares and returns pointers.
    SystemData* first {reinterpret_cast<SystemData*>(0x10)};
    SystemData* second {reinterpret_cast<SystemData*>(0x20)};
    const std::vector<SystemData*> systems {first, second};

    EXPECT(ProfileHistory::goToSystemTarget(second, systems) == second);
    EXPECT(ProfileHistory::goToSystemTarget(nullptr, systems) == first);
    EXPECT(ProfileHistory::goToSystemTarget(nullptr, {}) == nullptr);
    EXPECT(ProfileHistory::goToSystemTarget(second, {}) == second);
}

TEST_CASE(systemPrefsRuntimeSummariesNameTheChangedKeys)
{
    resetSettings();
    Fixture fixture {"system-summaries"};
    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = fixture.root.string();
    session.stateDirectory = (fixture.root / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore state {session, *fixture.database, *fixture.revisions};

    state.setAlternativeEmulator("Emu One");
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'system_prefs' "
                              "ORDER BY rev_id DESC LIMIT 1") ==
           "System preferences: alternative_emulator, launch_on_other_screen");

    state.setAlternativeEmulator("Emu Two");
    EXPECT(state.flush().status == ProfileState::FlushStatus::success);
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'system_prefs' "
                              "ORDER BY rev_id DESC LIMIT 1") ==
           "System preferences: alternative_emulator");
}

TEST_CASE(explicitCommitSummariesStillWinOverTheDiff)
{
    resetSettings();
    Fixture fixture {"explicit-summaries"};
    ProfileSettings::Bundle bundle;
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(bundle, error));
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'ui_settings' "
                              "ORDER BY rev_id DESC LIMIT 1") == "Initial profile seed");

    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = fixture.root.string();
    session.stateDirectory = (fixture.root / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore plain {session, *fixture.database, *fixture.revisions};
    plain.setAlternativeEmulator("Emu One");
    EXPECT(plain.flush().status == ProfileState::FlushStatus::success);
    EXPECT(text(fixture.db(), "SELECT summary FROM revisions WHERE scope_type = 'system_prefs' "
                              "ORDER BY rev_id DESC LIMIT 1") != "System preferences");
}

TEST_CASE(historyScreensAreVisibleOnlyInAFullResolvedProfile)
{
    // The five modes the brief names. Legacy and chooser are not profile mode; an unresolved
    // profile is profile mode but not usable; kid and kiosk are profile mode with a resolved
    // profile but not the full UI mode. Only the full mode shows the two history entries.
    EXPECT(!GuiHistory::visibleFor(false, true, true));   // legacy, chooser
    EXPECT(!GuiHistory::visibleFor(true, false, true));   // unresolved
    EXPECT(!GuiHistory::visibleFor(true, true, false));   // kid, kiosk
    EXPECT(GuiHistory::visibleFor(true, true, true));     // full profile mode
}

TEST_CASE(restoreIsOfferedOnlyForANonHeadDifferentPayload)
{
    EXPECT(!GuiHistory::restoreOffered(true, false));   // CURRENT
    EXPECT(!GuiHistory::restoreOffered(true, true));    // CURRENT with the same payload
    EXPECT(!GuiHistory::restoreOffered(false, true));   // older revision, head payload
    EXPECT(GuiHistory::restoreOffered(false, false));   // older revision, different payload
}
