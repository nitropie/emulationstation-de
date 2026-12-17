//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileStateSqliteStoreTests.cpp
//
//  Test cases for the SQLite personal-state store, the SQLite-backed profile metadata and the
//  profile-mode wiring: unversioned play status, scoped versioned preferences, append-only scoped
//  rollback, default-row deletion, canonical payloads, WAL checkpointing and the unresolved gate.
//

#include "TestHarness.h"

#include "MetaData.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/ProfileStateStore.h"
#include "profiles/RevisionStore.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using ProfileDatabaseTestSupport::FixedClock;

    constexpr const char* sProfileId {"bbb35f7a-a579-4721-8510-2f777c27225a"};

    std::string readFileBytes(const fs::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    void writeFile(const fs::path& path, const std::string& contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << contents;
    }

    struct RawDatabase {
        ~RawDatabase()
        {
            if (db != nullptr)
                sqlite3_close(db);
        }

        sqlite3* db {nullptr};
    };

    bool openRaw(const fs::path& path, RawDatabase& handle)
    {
        return sqlite3_open_v2(path.string().c_str(), &handle.db,
                               SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOFOLLOW, nullptr) == SQLITE_OK;
    }

    long long integer(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
            return -1;
        long long value {-1};
        if (sqlite3_step(statement) == SQLITE_ROW)
            value = sqlite3_column_int64(statement, 0);
        sqlite3_finalize(statement);
        return value;
    }

    std::string text(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
            return "<prepare failed>";
        std::string value {"<no row>"};
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            value = column != nullptr ?
                        std::string {reinterpret_cast<const char*>(column),
                                     static_cast<std::size_t>(sqlite3_column_bytes(statement, 0))} :
                        std::string {"<null>"};
        }
        sqlite3_finalize(statement);
        return value;
    }

    ProfileState::Session makeSession(const std::string& system)
    {
        ProfileState::Session session;
        session.profileId = sProfileId;
        session.profileRoot = "/var/lib/nitropie/profiles/" + std::string {sProfileId};
        session.stateDirectory = session.profileRoot + "/home/ES-DE/profile-state";
        session.system = system;
        return session;
    }

    ProfileRecordKey makeKey(const std::string& system,
                             const ProfileRecordType type,
                             const std::string& path)
    {
        const std::optional<ProfileRecordKey> key {ProfileRecordKey::fromPath(system, type, path)};
        EXPECT(key.has_value());
        return key.value_or(ProfileRecordKey::fromPath("invalid", type, "invalid").value());
    }

    struct StoreFixture {
        StoreFixture(const fs::path& path, const std::string& system)
            : database {path.string()}
            , revisions {database, clock}
            , store {makeSession(system), database, revisions}
        {
        }

        ProfileDatabase database;
        FixedClock clock;
        RevisionStore revisions;
        ProfileState::SqliteStore store;
    };

    long long revisionCount(sqlite3* db) { return integer(db, "SELECT count(*) FROM revisions"); }

    long long headCount(sqlite3* db) { return integer(db, "SELECT count(*) FROM scope_heads"); }

    std::string latestPayload(sqlite3* db, const char* scope, const std::string& key)
    {
        sqlite3_stmt* statement {nullptr};
        const char* sql {
            "SELECT payload_json FROM revisions WHERE scope_type = ? AND scope_key = ? "
            "ORDER BY rev_id DESC LIMIT 1"};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return "<prepare failed>";
        sqlite3_bind_text(statement, 1, scope, -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 2, key.c_str(), -1, SQLITE_TRANSIENT);
        std::string value {"<no row>"};
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            value = std::string {reinterpret_cast<const char*>(column),
                                 static_cast<std::size_t>(sqlite3_column_bytes(statement, 0))};
        }
        sqlite3_finalize(statement);
        return value;
    }
} // namespace

TEST_CASE(sqlitePlayStatusPersistsWithoutTouchingRevisions)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-play")};
    const fs::path path {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(path, sProfileId));

    long long revisionsBefore {0};
    long long headsBefore {0};
    {
        StoreFixture fixture {path, "snes"};

        RawDatabase raw;
        EXPECT(openRaw(path, raw));
        revisionsBefore = revisionCount(raw.db);
        headsBefore = headCount(raw.db);
        EXPECT(revisionsBefore == 0);
        EXPECT(headsBefore == 0);

        MetaDataList game {GAME_METADATA};
        ProfileDatabaseTestSupport::applyPlayStatus(game, "true", "true", "7", "3600",
                                                    "20260101T120000");
        const ProfileRecordKey gameKey {
            makeKey("snes", ProfileRecordType::game, "Super Mario World.sfc")};
        EXPECT(fixture.store.capture(gameKey, game));
        EXPECT(fixture.store.hasPendingWrites());

        MetaDataList folder {FOLDER_METADATA};
        folder.set("favorite", "true");
        folder.set("completed", "false");
        folder.set("lastplayed", "20260102T080000");
        const ProfileRecordKey folderKey {makeKey("snes", ProfileRecordType::folder, "RPG")};
        EXPECT(fixture.store.capture(folderKey, folder));

        const ProfileState::FlushResult result {fixture.store.flush()};
        EXPECT(result.status == ProfileState::FlushStatus::success);
        EXPECT(!fixture.store.hasPendingWrites());

        // Play status is unversioned: the rows are written and no revision or head appeared.
        EXPECT(revisionCount(raw.db) == 0);
        EXPECT(headCount(raw.db) == 0);
        EXPECT(integer(raw.db, "SELECT count(*) FROM play_status WHERE system = 'snes'") == 2);
        EXPECT(integer(raw.db, "SELECT favorite FROM play_status WHERE system = 'snes' "
                               "AND record_type = 'game' AND record_path = "
                               "'Super Mario World.sfc'") == 1);
        EXPECT(integer(raw.db, "SELECT completed FROM play_status WHERE system = 'snes' "
                               "AND record_type = 'game' AND record_path = "
                               "'Super Mario World.sfc'") == 1);
        EXPECT(integer(raw.db, "SELECT playcount FROM play_status WHERE system = 'snes' "
                               "AND record_type = 'game' AND record_path = "
                               "'Super Mario World.sfc'") == 7);
        EXPECT(integer(raw.db, "SELECT playtime_sec FROM play_status WHERE system = 'snes' "
                               "AND record_type = 'game' AND record_path = "
                               "'Super Mario World.sfc'") == 3600);
        EXPECT(text(raw.db, "SELECT lastplayed FROM play_status WHERE system = 'snes' "
                            "AND record_type = 'game' AND record_path = "
                            "'Super Mario World.sfc'") == "20260101T120000");
        EXPECT(integer(raw.db, "SELECT favorite FROM play_status WHERE system = 'snes' "
                               "AND record_type = 'folder' AND record_path = 'RPG'") == 1);
        EXPECT(text(raw.db,
                    "SELECT lastplayed FROM play_status WHERE system = 'snes' "
                    "AND record_type = 'folder' AND record_path = 'RPG'") == "20260102T080000");
    }

    // A reopened database reads the exact values back through the store.
    {
        StoreFixture fixture {path, "snes"};
        EXPECT(fixture.store.isResolved());

        MetaDataList gameView {GAME_METADATA};
        fixture.store.apply(makeKey("snes", ProfileRecordType::game, "Super Mario World.sfc"),
                            gameView);
        EXPECT(gameView.get("favorite") == "true");
        EXPECT(gameView.get("completed") == "true");
        EXPECT(gameView.get("playcount") == "7");
        EXPECT(gameView.get("playtime") == "3600");
        EXPECT(gameView.get("lastplayed") == "20260101T120000");

        MetaDataList folderView {FOLDER_METADATA};
        fixture.store.apply(makeKey("snes", ProfileRecordType::folder, "RPG"), folderView);
        EXPECT(folderView.get("favorite") == "true");
        EXPECT(folderView.get("completed") == "false");
        EXPECT(folderView.get("lastplayed") == "20260102T080000");
    }
}

TEST_CASE(sqlitePreferencesCreateScopedRevisionsAndCoalesce)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-prefs")};
    const fs::path path {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(path, sProfileId));

    StoreFixture fixture {path, "snes"};
    RawDatabase raw;
    EXPECT(openRaw(path, raw));

    MetaDataList game {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPrefs(game, "true", "true", "Sort Me", "2", "snes-pad",
                                           "mgba");
    const ProfileRecordKey gameKey {makeKey("snes", ProfileRecordType::game, "A.sfc")};
    EXPECT(fixture.store.capture(gameKey, game));
    fixture.store.setAlternativeEmulator("retroarch-mgba");
    fixture.store.setLaunchOnOtherScreen(false);
    EXPECT(fixture.store.hasPendingWrites());

    const ProfileState::FlushResult result {fixture.store.flush()};
    EXPECT(result.status == ProfileState::FlushStatus::success);

    const std::string gameScope {"snes:game:A.sfc"};
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:A.sfc'") == 1);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'system_prefs' "
                           "AND scope_key = 'snes'") == 1);
    EXPECT(text(raw.db, "SELECT source FROM revisions WHERE scope_type = 'game_prefs' "
                        "AND scope_key = 'snes:game:A.sfc'") == "ui");
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:A.sfc'") > 0);
    EXPECT(integer(raw.db, "SELECT hidden FROM game_prefs WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 1);
    EXPECT(integer(raw.db, "SELECT hidemetadata FROM game_prefs WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 1);
    EXPECT(text(raw.db, "SELECT collectionsortname FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "Sort Me");
    EXPECT(text(raw.db, "SELECT screen FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "2");
    EXPECT(text(raw.db, "SELECT controller FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "snes-pad");
    EXPECT(text(raw.db, "SELECT altemulator FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "mgba");
    EXPECT(text(raw.db, "SELECT alternative_emulator FROM system_prefs "
                        "WHERE system = 'snes'") == "retroarch-mgba");
    EXPECT(integer(raw.db, "SELECT launch_on_other_screen FROM system_prefs "
                           "WHERE system = 'snes'") == 0);

    // The canonical payload has all six keys, sorted, compact.
    EXPECT(latestPayload(raw.db, "game_prefs", gameScope) ==
           "{\"altemulator\":\"mgba\",\"collectionsortname\":\"Sort Me\","
           "\"controller\":\"snes-pad\",\"hidden\":true,\"hidemetadata\":true,"
           "\"screen\":\"2\"}");
    EXPECT(latestPayload(raw.db, "system_prefs", "snes") ==
           "{\"alternative_emulator\":\"retroarch-mgba\",\"launch_on_other_screen\":false}");

    const long long revisions {revisionCount(raw.db)};

    // Re-capturing the same values and flushing again is a no-op: no new revision.
    MetaDataList same {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPrefs(same, "true", "true", "Sort Me", "2", "snes-pad",
                                           "mgba");
    EXPECT(fixture.store.capture(gameKey, same));
    EXPECT(!fixture.store.hasPendingWrites());
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::nothingToDo);
    EXPECT(revisionCount(raw.db) == revisions);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:A.sfc'") == 1);
}

TEST_CASE(sqliteGamePrefsRollbackIsScopedAndAppendOnly)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-groll")};
    const fs::path path {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(path, sProfileId));

    StoreFixture fixture {path, "snes"};
    RawDatabase raw;
    EXPECT(openRaw(path, raw));

    const ProfileRecordKey keyA {makeKey("snes", ProfileRecordType::game, "A.sfc")};
    const ProfileRecordKey keyB {makeKey("snes", ProfileRecordType::game, "B.sfc")};

    // Known non-default values in every other scope and in the unversioned play status.
    EXPECT(ProfileDatabaseTestSupport::insertPlayStatus(raw.db, "snes", "game", "A.sfc", 1, 0, 5,
                                                        900, "20260103T100000"));
    EXPECT(ProfileDatabaseTestSupport::insertGamePrefs(raw.db, "snes", "game", "B.sfc", 0, 0,
                                                       "B-sort", "", "", ""));
    EXPECT(ProfileDatabaseTestSupport::insertSystemPrefs(raw.db, "snes", "alt-system", 0));

    MetaDataList first {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPrefs(first, "true", "false", "first-sort", "1", "pad-1", "");
    EXPECT(fixture.store.capture(keyA, first));
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);

    MetaDataList second {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPrefs(second, "false", "true", "second-sort", "2", "pad-2",
                                           "alt-2");
    EXPECT(fixture.store.capture(keyA, second));
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);

    const std::vector<RevisionRecord> history {
        fixture.revisions.listRevisions(RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(history.size() == 2);
    const sqlite3_int64 target {history.front().revId};
    const sqlite3_int64 previousHead {history.back().revId};
    EXPECT(history.back().payloadJson ==
           "{\"altemulator\":\"alt-2\",\"collectionsortname\":\"second-sort\","
           "\"controller\":\"pad-2\",\"hidden\":false,\"hidemetadata\":true,\"screen\":\"2\"}");

    std::string error;
    EXPECT(fixture.store.rollbackGamePrefs(keyA, target, error));
    EXPECT(error.empty());

    const std::vector<RevisionRecord> after {
        fixture.revisions.listRevisions(RevisionScopeType::gamePrefs, "snes:game:A.sfc")};
    EXPECT(after.size() == 3);
    EXPECT(after.back().revId != target);
    EXPECT(after.back().source == RevisionSource::rollback);
    EXPECT(after.back().restoredFrom == std::optional<sqlite3_int64> {target});
    EXPECT(after.back().parentRevId == std::optional<sqlite3_int64> {previousHead});

    // A's preferences are the earlier payload again, and nothing else changed.
    EXPECT(integer(raw.db, "SELECT hidden FROM game_prefs WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 1);
    EXPECT(integer(raw.db, "SELECT hidemetadata FROM game_prefs WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 0);
    EXPECT(text(raw.db, "SELECT collectionsortname FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "first-sort");
    EXPECT(text(raw.db, "SELECT altemulator FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "<null>");

    EXPECT(integer(raw.db, "SELECT favorite FROM play_status WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 1);
    EXPECT(integer(raw.db, "SELECT playcount FROM play_status WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 5);
    EXPECT(text(raw.db, "SELECT lastplayed FROM play_status WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "20260103T100000");
    EXPECT(text(raw.db, "SELECT collectionsortname FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'B.sfc'") == "B-sort");
    EXPECT(text(raw.db, "SELECT alternative_emulator FROM system_prefs "
                        "WHERE system = 'snes'") == "alt-system");
    EXPECT(integer(raw.db, "SELECT launch_on_other_screen FROM system_prefs "
                           "WHERE system = 'snes'") == 0);
    EXPECT(text(raw.db, "SELECT display_name FROM profile_meta") == "David");
    EXPECT(text(raw.db, "SELECT avatar_id FROM profile_meta") == "fox");

    // The in-memory view was reloaded from the rollback payload.
    MetaDataList view {GAME_METADATA};
    fixture.store.apply(keyA, view);
    EXPECT(view.get("hidden") == "true");
    EXPECT(view.get("hidemetadata") == "false");
    EXPECT(view.get("collectionsortname") == "first-sort");
    EXPECT(view.get("altemulator") == "");
}

TEST_CASE(sqliteSystemPrefsRollbackLeavesGameScopesAndPlayStatus)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-sroll")};
    const fs::path path {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(path, sProfileId));

    StoreFixture fixture {path, "snes"};
    RawDatabase raw;
    EXPECT(openRaw(path, raw));

    EXPECT(ProfileDatabaseTestSupport::insertGamePrefs(raw.db, "snes", "game", "A.sfc", 1, 0,
                                                       "keep-sort", "", "", ""));
    EXPECT(ProfileDatabaseTestSupport::insertPlayStatus(raw.db, "snes", "game", "A.sfc", 1, 1, 9,
                                                        480, "20260104T090000"));

    fixture.store.setAlternativeEmulator("first-alt");
    fixture.store.setLaunchOnOtherScreen(true);
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);
    const sqlite3_int64 target {
        fixture.revisions.getActiveHead(RevisionScopeType::systemPrefs, "snes")->revId};

    fixture.store.setAlternativeEmulator("second-alt");
    fixture.store.setLaunchOnOtherScreen(false);
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);

    std::string error;
    EXPECT(fixture.store.rollbackSystemPrefs(target, error));
    EXPECT(error.empty());

    EXPECT(text(raw.db, "SELECT alternative_emulator FROM system_prefs "
                        "WHERE system = 'snes'") == "first-alt");
    EXPECT(integer(raw.db, "SELECT launch_on_other_screen FROM system_prefs "
                           "WHERE system = 'snes'") == 1);
    EXPECT(text(raw.db, "SELECT collectionsortname FROM game_prefs WHERE system = 'snes' "
                        "AND record_type = 'game' AND record_path = 'A.sfc'") == "keep-sort");
    EXPECT(integer(raw.db, "SELECT favorite FROM play_status WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 1);
    EXPECT(integer(raw.db, "SELECT playcount FROM play_status WHERE system = 'snes' "
                           "AND record_type = 'game' AND record_path = 'A.sfc'") == 9);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'game_prefs'") == 0);
    EXPECT(fixture.store.hasAlternativeEmulator());
    EXPECT(fixture.store.alternativeEmulator() == "first-alt");
    EXPECT(!fixture.store.hasLaunchOnOtherScreen());
    EXPECT(fixture.store.launchOnOtherScreen());
}

TEST_CASE(sqliteDefaultRowsAreDeletedAndHistoryKept)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-def")};
    const fs::path path {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(path, sProfileId));

    StoreFixture fixture {path, "snes"};
    RawDatabase raw;
    EXPECT(openRaw(path, raw));
    const ProfileRecordKey key {makeKey("snes", ProfileRecordType::game, "A.sfc")};

    MetaDataList prefs {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPrefs(prefs, "true", "true", "sort", "2", "pad", "alt");
    EXPECT(fixture.store.capture(key, prefs));
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);
    EXPECT(integer(raw.db, "SELECT count(*) FROM game_prefs WHERE system = 'snes'") == 1);

    MetaDataList play {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPlayStatus(play, "true", "false", "3", "120",
                                                "20260105T110000");
    EXPECT(fixture.store.capture(key, play));
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);
    EXPECT(integer(raw.db, "SELECT count(*) FROM play_status WHERE system = 'snes'") == 1);

    // Back to every default: both rows disappear, the revision history stays.
    MetaDataList defaults {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPrefs(defaults);
    ProfileDatabaseTestSupport::applyPlayStatus(defaults);
    EXPECT(fixture.store.capture(key, defaults));
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);

    EXPECT(integer(raw.db, "SELECT count(*) FROM game_prefs WHERE system = 'snes'") == 0);
    EXPECT(integer(raw.db, "SELECT count(*) FROM play_status WHERE system = 'snes'") == 0);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:A.sfc'") == 2);
    EXPECT(integer(raw.db, "SELECT count(*) FROM scope_heads WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:A.sfc'") == 1);
}

TEST_CASE(sqliteProfileMetadataReadsAndWritesTheDatabase)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-meta")};
    const fs::path path {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(path, sProfileId));

    RawDatabase raw;
    EXPECT(openRaw(path, raw));
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'profile_meta' "
                           "AND scope_key = ''") == 0);

    // The session constructor commits the profile_meta scope.
    {
        StoreFixture fixture {path, "snes"};
        ProfileMetadata metadata {sProfileId, fixture.database, fixture.revisions};
        EXPECT(metadata.isResolved());
        EXPECT(!metadata.hasPendingWrites());

        std::string error;
        EXPECT(metadata.setDisplayName("Dolly", error));
        EXPECT(metadata.setAvatar("dog", error));
        EXPECT(metadata.hasPendingWrites());
        const ProfileState::FlushResult result {metadata.flush()};
        EXPECT(result.status == ProfileState::FlushStatus::success);
        EXPECT(!metadata.hasPendingWrites());
    }
    EXPECT(text(raw.db, "SELECT display_name FROM profile_meta") == "Dolly");
    EXPECT(text(raw.db, "SELECT avatar_id FROM profile_meta") == "dog");
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'profile_meta'") ==
           1);
    EXPECT(text(raw.db, "SELECT source FROM revisions WHERE scope_type = 'profile_meta'") == "ui");
    EXPECT(text(raw.db, "SELECT payload_json FROM revisions WHERE scope_type = 'profile_meta' "
                        "ORDER BY rev_id DESC LIMIT 1") ==
           "{\"avatar_id\":\"dog\",\"display_name\":\"Dolly\",\"profile_id\":\"" +
               std::string {sProfileId} + "\"}");
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads WHERE scope_type = "
                           "'profile_meta' AND scope_key = ''") > 0);

    // The path-based chooser constructor maps profile.json to profile.db and never writes.
    const fs::path metadataPath {ProfileDatabaseTestSupport::metadataPathFor(path)};
    const std::string before {readFileBytes(path)};
    {
        ProfileMetadata metadata {metadataPath.string(), sProfileId,
                                  ProfileState::systemFileOperations()};
        EXPECT(metadata.isResolved());
        EXPECT(metadata.loadErrors().empty());
        EXPECT(metadata.displayName() == "Dolly");
        EXPECT(metadata.avatarId() == "dog");
        EXPECT(metadata.path() == path.string());

        std::string error;
        EXPECT(!metadata.setDisplayName("Nope", error));
        EXPECT(!metadata.setAvatar("ghost", error));
        EXPECT(!error.empty());
        EXPECT(!metadata.recoverFromBackup());
    }
    EXPECT(readFileBytes(path) == before);
    EXPECT(!fs::exists(metadataPath));
}

TEST_CASE(sqliteProfileMetadataUnresolvedCasesLeaveTheBytesAlone)
{
    const fs::path directory {
        ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-meta-bad")};

    // Missing database: unresolved and no file created.
    const fs::path missing {directory / "missing.db"};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(missing).string(),
                                  sProfileId, ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
    }
    EXPECT(!fs::exists(missing));

    // Mismatched id: unresolved with the mismatch reason, bytes untouched.
    const fs::path mismatched {directory / "mismatch.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(mismatched, sProfileId));
    const std::string mismatchBytes {readFileBytes(mismatched)};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(mismatched).string(),
                                  "3f6c2a6e-0e8a-4c5b-9d0a-6f8f0e3b1c2d",
                                  ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
        if (!metadata.loadErrors().empty()) {
            EXPECT(metadata.loadErrors().front().find("does not match the profile directory") !=
                   std::string::npos);
        }
    }
    EXPECT(readFileBytes(mismatched) == mismatchBytes);

    // Too-new database: unresolved, bytes untouched.
    const fs::path newer {directory / "newer.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(newer, sProfileId));
    {
        RawDatabase raw;
        EXPECT(openRaw(newer, raw));
        EXPECT(ProfileDatabaseTestSupport::execute(raw.db, "PRAGMA user_version = 3"));
    }
    const std::string newerBytes {readFileBytes(newer)};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(newer).string(),
                                  sProfileId, ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
    }
    EXPECT(readFileBytes(newer) == newerBytes);

    // Corrupt database: unresolved, bytes untouched.
    const fs::path corrupt {directory / "corrupt.db"};
    writeFile(corrupt, std::string(64, 'x'));
    const std::string corruptBytes {readFileBytes(corrupt)};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(corrupt).string(),
                                  sProfileId, ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
    }
    EXPECT(readFileBytes(corrupt) == corruptBytes);
}

TEST_CASE(sqliteProfileModeBlocksAnUnresolvedDatabase)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-mode")};

    // An unresolved SQLite-backed store never offers a backup recovery: the database is the only
    // authority and there are no .bak files.
    {
        const fs::path corruptStore {directory / "unresolved-store.db"};
        writeFile(corruptStore, "not a database\n");
        ProfileDatabase broken {corruptStore.string()};
        EXPECT(!broken.isResolved());
        FixedClock clock;
        RevisionStore revisions {broken, clock};
        ProfileState::SqliteStore store {makeSession("snes"), broken, revisions};
        EXPECT(!store.isResolved());
        EXPECT(!store.hasUsableBackup());
        EXPECT(!store.recoverFromBackup());
    }
    const fs::path session {directory / "session"};
    const fs::path database {session / "profile.db"};
    const fs::path metadataPath {session / "profile.json"};
    const fs::path avatars {session / "avatars.json"};
    const fs::path catalog {session / "catalog.json"};

    writeFile(avatars, "{\"version\": 1, \"default\": \"dog\", \"avatars\": [{\"id\": \"dog\", "
                       "\"file\": \"dog.png\", \"label\": \"Dog\"}]}\n");
    writeFile(catalog, "{\"version\": 1, \"default\": \"" + std::string {sProfileId} +
                           "\", \"libraryRoot\": \"" + (directory / "appdata").string() +
                           "\", \"avatarManifest\": \"" + avatars.string() +
                           "\", \"profiles\": [{\"id\": \"" + std::string {sProfileId} +
                           "\", \"metadata\": \"" + metadataPath.string() + "\", \"home\": \"" +
                           (directory / "home").string() + "\", \"appdata\": \"" +
                           (directory / "appdata").string() + "\", \"saves\": \"" +
                           (directory / "home/saves").string() + "\", \"xdgConfigHome\": \"" +
                           (directory / "home/.config").string() + "\", \"xdgDataHome\": \"" +
                           (directory / "home/.local/share").string() + "\", \"xdgStateHome\": \"" +
                           (directory / "home/.local/state").string() + "\", \"xdgCacheHome\": \"" +
                           (directory / "home/.cache").string() + "\"}]}\n");

    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(database, sProfileId));
    {
        RawDatabase raw;
        EXPECT(openRaw(database, raw));
        EXPECT(ProfileDatabaseTestSupport::execute(raw.db, "PRAGMA user_version = 3"));
    }
    const std::string before {readFileBytes(database)};

    setenv("NITROPIE_PROFILE_CATALOG", catalog.c_str(), 1);
    setenv("NITROPIE_PROFILE_ID", sProfileId, 1);
    ProfileMode::initialize();

    EXPECT(ProfileMode::isMode());
    EXPECT(!ProfileMode::isResolved());
    EXPECT(!ProfileMode::storesResolved());
    EXPECT(!ProfileMode::error().empty());
    EXPECT(!ProfileMode::hasRecoverableStore());
    EXPECT(ProfileMode::storeForSystem("snes", false) == nullptr);

    std::string error;
    EXPECT(!ProfileMode::save(error));
    EXPECT(!error.empty());
    const std::vector<std::pair<std::string, std::string>> failures {ProfileMode::flushStores()};
    EXPECT(!failures.empty());
    EXPECT(failures.front().first == "profile");
    EXPECT(failures.front().second.find("unresolved") != std::string::npos);
    EXPECT(readFileBytes(database) == before);

    unsetenv("NITROPIE_PROFILE_CATALOG");
    unsetenv("NITROPIE_PROFILE_ID");
    ProfileMode::initialize();
    EXPECT(!ProfileMode::isMode());
    EXPECT(ProfileMode::storesResolved());
    EXPECT(ProfileMode::storeForSystem("snes", false) == nullptr);
}

TEST_CASE(sqliteFlushFailureKeepsPlayStatusStaged)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-fail")};
    const fs::path path {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(path, sProfileId));

    StoreFixture fixture {path, "snes"};
    RawDatabase raw;
    EXPECT(openRaw(path, raw));
    EXPECT(ProfileDatabaseTestSupport::execute(
        raw.db, "CREATE TRIGGER fail_play_status BEFORE INSERT ON play_status "
                "BEGIN SELECT RAISE(ABORT, 'injected play_status failure'); END"));

    MetaDataList play {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPlayStatus(play, "true", "false", "2", "60",
                                                "20260106T070000");
    EXPECT(fixture.store.capture(makeKey("snes", ProfileRecordType::game, "A.sfc"), play));

    const ProfileState::FlushResult result {fixture.store.flush()};
    EXPECT(result.status == ProfileState::FlushStatus::failure);
    EXPECT(!result.reason.empty());
    EXPECT(fixture.store.hasPendingWrites());
    EXPECT(integer(raw.db, "SELECT count(*) FROM play_status") == 0);

    // Dropping the injected failure lets the same staged change become durable.
    EXPECT(ProfileDatabaseTestSupport::execute(raw.db, "DROP TRIGGER fail_play_status"));
    EXPECT(fixture.store.flush().status == ProfileState::FlushStatus::success);
    EXPECT(!fixture.store.hasPendingWrites());
    EXPECT(integer(raw.db, "SELECT favorite FROM play_status WHERE system = 'snes'") == 1);
    EXPECT(integer(raw.db, "SELECT playcount FROM play_status WHERE system = 'snes'") == 2);
}

TEST_CASE(sqliteFlushCheckpointsTheWal)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-profile-wal")};
    const fs::path session {directory / "session"};
    const fs::path database {session / "profile.db"};
    const fs::path avatars {session / "avatars.json"};
    const fs::path catalog {session / "catalog.json"};

    writeFile(avatars, "{\"version\": 1, \"default\": \"dog\", \"avatars\": [{\"id\": \"dog\", "
                       "\"file\": \"dog.png\", \"label\": \"Dog\"}]}\n");
    writeFile(catalog, "{\"version\": 1, \"default\": \"" + std::string {sProfileId} +
                           "\", \"libraryRoot\": \"" + (directory / "appdata").string() +
                           "\", \"avatarManifest\": \"" + avatars.string() +
                           "\", \"profiles\": [{\"id\": \"" + std::string {sProfileId} +
                           "\", \"metadata\": \"" + (session / "profile.json").string() +
                           "\", \"home\": \"" + (directory / "home").string() +
                           "\", \"appdata\": \"" + (directory / "appdata").string() +
                           "\", \"saves\": \"" + (directory / "home/saves").string() +
                           "\", \"xdgConfigHome\": \"" + (directory / "home/.config").string() +
                           "\", \"xdgDataHome\": \"" + (directory / "home/.local/share").string() +
                           "\", \"xdgStateHome\": \"" + (directory / "home/.local/state").string() +
                           "\", \"xdgCacheHome\": \"" + (directory / "home/.cache").string() +
                           "\"}]}\n");

    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(database, sProfileId));

    const fs::path settingsBundle {session / "profile-settings.json"};
    writeFile(settingsBundle, "{\"schema\": \"nitropie.profile-settings\", \"version\": 1, "
                              "\"policy\": [], \"profiles\": [{\"id\": \"" +
                                  std::string {sProfileId} +
                                  "\", \"settingsSeed\": [], \"metadataSeed\": "
                                  "{\"displayName\": \"Tester\", \"avatar\": \"dog\"}}]}\n");
    setenv("NITROPIE_PROFILE_CATALOG", catalog.c_str(), 1);
    setenv("NITROPIE_PROFILE_ID", sProfileId, 1);
    setenv("NITROPIE_PROFILE_SETTINGS", settingsBundle.c_str(), 1);
    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());

    ProfileState::Store* store {ProfileMode::storeForSystem("snes", false)};
    EXPECT(store != nullptr);
    if (store == nullptr) {
        unsetenv("NITROPIE_PROFILE_CATALOG");
        unsetenv("NITROPIE_PROFILE_ID");
        unsetenv("NITROPIE_PROFILE_SETTINGS");
        ProfileMode::initialize();
        return;
    }

    MetaDataList prefs {GAME_METADATA};
    ProfileDatabaseTestSupport::applyPrefs(prefs, "true", "false", "wal-sort", "", "", "");
    EXPECT(store->capture(makeKey("snes", ProfileRecordType::game, "A.sfc"), prefs));
    EXPECT(ProfileMode::flushStores().empty());

    // ProfileMode::flushStores checkpoints the WAL on a clean flush.
    const fs::path wal {database.string() + "-wal"};
    EXPECT(!fs::exists(wal) || fs::file_size(wal) == 0);

    // A second raw handle sees the committed rows.
    RawDatabase raw;
    EXPECT(openRaw(database, raw));
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'game_prefs'") == 1);
    EXPECT(text(raw.db, "SELECT collectionsortname FROM game_prefs WHERE system = 'snes'") ==
           "wal-sort");

    unsetenv("NITROPIE_PROFILE_CATALOG");
    unsetenv("NITROPIE_PROFILE_ID");
    ProfileMode::initialize();
}

TEST_CASE(legacyModeFlushStoresReportsNoFailure)
{
    // main.cpp calls flushStores() unconditionally on shutdown. Without the profile environment
    // ProfileMode stays off and owns no database; that shutdown must report nothing instead of a
    // checkpoint failure for a database it never opened.
    unsetenv("NITROPIE_PROFILE_CATALOG");
    unsetenv("NITROPIE_PROFILE_ID");
    ProfileMode::initialize();

    EXPECT(!ProfileMode::isMode());
    EXPECT(!ProfileMode::hasPendingWrites());

    const std::vector<std::pair<std::string, std::string>> failures {ProfileMode::flushStores()};
    EXPECT(failures.empty());

    // Profile mode is unchanged: sqliteFlushCheckpointsTheWal still exercises the clean-flush
    // checkpoint, and sqliteProfileModeBlocksAnUnresolvedDatabase still reports every store and
    // the "profile" entry while the database is unresolved.
    unsetenv("NITROPIE_PROFILE_CATALOG");
    unsetenv("NITROPIE_PROFILE_ID");
    ProfileMode::initialize();
}
