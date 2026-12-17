//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileDatabaseTests.cpp
//
//  Test cases for the profile's SQLite database and its scoped revision store: the current
//  schema (v1 tables plus the v2 launch-preset tables) and connection settings, the refusal of
//  too-new, corrupt and incomplete files without touching them, atomic commits, scoped
//  append-only rollback, retention, the WAL checkpoint and the SHA-256 helper.
//

#include "TestHarness.h"

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileSchema.h"
#include "profiles/RevisionStore.h"

#include "LaunchPresetTestSupport.h"
#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#if !defined(_WIN64)
#include <sys/wait.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    using ProfileDatabaseTestSupport::closeCleanly;
    using ProfileDatabaseTestSupport::contentSnapshot;
    using ProfileDatabaseTestSupport::createHistoricalV1;
    using ProfileDatabaseTestSupport::createHistoricalV2;
    using ProfileDatabaseTestSupport::execute;
    using ProfileDatabaseTestSupport::integer;
    using ProfileDatabaseTestSupport::openRaw;
    using ProfileDatabaseTestSupport::RawDatabase;
    using ProfileDatabaseTestSupport::readFileBytes;
    using ProfileDatabaseTestSupport::removeDatabaseSidecars;
    using ProfileDatabaseTestSupport::schemaSnapshot;
    using ProfileDatabaseTestSupport::seedHistoricalV1Rows;
    using ProfileDatabaseTestSupport::seedHistoricalV2Rows;
    using ProfileDatabaseTestSupport::text;
    using ProfileDatabaseTestSupport::textColumn;
    using ProfileDatabaseTestSupport::writeCorruptProfileFile;
    using ProfileDatabaseTestSupport::writeFileBytes;

    class FakeClock : public ProfileState::Clock
    {
    public:
        std::string utcTimestamp() override { return timestamp; }

        std::string timestamp {"20261128T155500"};
    };

    // The UI settings materializer used by most cases: the payload is the theme name.
    bool materializeUiTheme(sqlite3* db, const std::string& payloadJson, std::string& error)
    {
        const char* sql {
            "INSERT INTO ui_settings (key, value_type, value_text) VALUES ('theme', 'string', ?) "
            "ON CONFLICT(key) DO UPDATE SET value_type = excluded.value_type, "
            "value_text = excluded.value_text"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        sqlite3_bind_text(statement, 1, payloadJson.c_str(), static_cast<int>(payloadJson.size()),
                          SQLITE_TRANSIENT);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        if (status != SQLITE_DONE) {
            error = "the ui_settings row could not be written";
            return false;
        }
        return true;
    }

    // The game preferences materializer used by the rollback case.
    bool materializeGamePref(sqlite3* db, const std::string& payloadJson, std::string& error)
    {
        const char* sql {
            "INSERT INTO game_prefs (system, record_type, record_path, collectionsortname) "
            "VALUES ('snes', 'game', 'Super Mario World.sfc', ?) "
            "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
            "collectionsortname = excluded.collectionsortname"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        sqlite3_bind_text(statement, 1, payloadJson.c_str(), static_cast<int>(payloadJson.size()),
                          SQLITE_TRANSIENT);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        if (status != SQLITE_DONE) {
            error = "the game_prefs row could not be written";
            return false;
        }
        return true;
    }

    // Writes a row and then fails, proving that the materialized write is rolled back with the
    // revision and the head.
    bool materializeThenFail(sqlite3* db, const std::string& payloadJson, std::string& error)
    {
        sqlite3_stmt* statement {nullptr};
        const char* sql {"UPDATE ui_settings SET value_text = ? WHERE key = 'theme'"};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        sqlite3_bind_text(statement, 1, payloadJson.c_str(), static_cast<int>(payloadJson.size()),
                          SQLITE_TRANSIENT);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        if (status != SQLITE_DONE) {
            error = "the injected write failed";
            return false;
        }
        error = "injected materializer failure";
        return false;
    }

    bool materializeNothing(sqlite3*, const std::string&, std::string&) { return true; }

    std::vector<sqlite3_int64> revisionIds(const std::vector<RevisionRecord>& revisions)
    {
        std::vector<sqlite3_int64> ids;
        ids.reserve(revisions.size());
        for (const RevisionRecord& revision : revisions)
            ids.push_back(revision.revId);
        return ids;
    }

#if !defined(_WIN64)
    bool runSchemaGenerator(const fs::path& manifest,
                            const fs::path& schemaDir,
                            const fs::path& outputDir,
                            std::string& output)
    {
        output.clear();
        const fs::path header {outputDir / "profiles" / "ProfileSchemaGenerated.h"};
        const fs::path source {outputDir / "profiles" / "ProfileSchemaGenerated.cpp"};
        const std::string command {
            LaunchPresetTestSupport::shellQuote(ES_APP_CMAKE_COMMAND) + " " +
            "-DPLAN_MANIFEST=" + LaunchPresetTestSupport::shellQuote(manifest.string()) + " " +
            "-DSCHEMA_DIR=" + LaunchPresetTestSupport::shellQuote(schemaDir.string()) + " " +
            "-DOUTPUT_HEADER=" + LaunchPresetTestSupport::shellQuote(header.string()) + " " +
            "-DOUTPUT_SOURCE=" + LaunchPresetTestSupport::shellQuote(source.string()) + " " +
            "-P " + LaunchPresetTestSupport::shellQuote(ES_APP_PROFILE_SCHEMA_GENERATOR) + " 2>&1"};
        std::FILE* pipe {popen(command.c_str(), "r")};
        if (pipe == nullptr) {
            output = "popen failed";
            return false;
        }
        char buffer[512];
        while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
            output += buffer;
        const int status {pclose(pipe)};
        return status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
#endif
} // namespace

TEST_CASE(sha256MatchesNistVectors)
{
    // FIPS 180-4 / NIST CAVP known-answer values for the empty message, "abc", the 448-bit
    // two-block message and a message that spans many blocks.
    EXPECT(ProfileRevision::sha256Hex("") ==
           "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT(ProfileRevision::sha256Hex("abc") ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT(ProfileRevision::sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    EXPECT(ProfileRevision::sha256Hex(std::string(1000000, 'a')) ==
           "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE(currentSchemaCreatesEveryObjectAndAppliesTheConnectionSettings)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};

    const std::vector<std::string> expectedTables {"ad_hoc_configs",     "custom_collection_items",
                                                   "custom_collections", "game_launch_configs",
                                                   "game_launch_files",  "game_prefs",
                                                   "override_blobs",     "play_status",
                                                   "profile_meta",       "revisions",
                                                   "scope_heads",        "system_prefs",
                                                   "ui_settings",        "user_game_defaults",
                                                   "user_presets",       "user_system_defaults"};

    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        EXPECT(database.error().empty());
        EXPECT(database.schemaVersion() == 2);
        EXPECT(database.mode() == ProfileDatabase::OpenMode::readWrite);
        EXPECT(database.handle() != nullptr);
        if (database.handle() == nullptr)
            return;

        sqlite3* db {database.handle()};
        EXPECT(text(db, "PRAGMA journal_mode") == "wal");
        EXPECT(integer(db, "PRAGMA synchronous") == 2);
        EXPECT(integer(db, "PRAGMA foreign_keys") == 1);
        EXPECT(integer(db, "PRAGMA busy_timeout") == 5000);
        EXPECT(integer(db, "PRAGMA user_version") == 2);

        EXPECT(textColumn(db, "SELECT name FROM sqlite_master WHERE type = 'table' "
                              "AND name NOT LIKE 'sqlite_%' ORDER BY name") == expectedTables);
        EXPECT(textColumn(db, "SELECT name FROM sqlite_master WHERE type = 'index' "
                              "AND name = 'idx_revisions_scope'") ==
               std::vector<std::string> {"idx_revisions_scope"});
        EXPECT(textColumn(db, "SELECT name FROM sqlite_master WHERE type = 'index' "
                              "AND name = 'idx_user_presets_system'") ==
               std::vector<std::string> {"idx_user_presets_system"});
        EXPECT(textColumn(db, "SELECT name FROM pragma_table_info('revisions') ORDER BY cid") ==
               (std::vector<std::string> {"rev_id", "scope_type", "scope_key", "parent_rev_id",
                                          "restored_from", "created_at", "source", "label",
                                          "pinned", "summary", "payload_json", "payload_sha256"}));
        EXPECT(textColumn(db, "SELECT name FROM pragma_table_info('user_presets') ORDER BY cid") ==
               (std::vector<std::string> {"uuid", "name", "system", "launcher_label",
                                          "option_set_json"}));
        EXPECT(textColumn(
                   db, "SELECT name FROM pragma_table_info('user_game_defaults') ORDER BY cid") ==
               (std::vector<std::string> {"system", "game_key", "preset_uuid", "ad_hoc"}));
        EXPECT(textColumn(
                   db, "SELECT name FROM pragma_table_info('user_system_defaults') ORDER BY cid") ==
               (std::vector<std::string> {"system", "preset_uuid"}));
        EXPECT(
            textColumn(db, "SELECT name FROM pragma_table_info('ad_hoc_configs') ORDER BY cid") ==
            (std::vector<std::string> {"system", "game_key", "option_set_json",
                                       "source_preset_uuid"}));
        // Preset UUID columns may name device presets as well as user presets, so the v2 tables
        // deliberately carry no foreign keys into user_presets.
        EXPECT(integer(db, "SELECT count(*) FROM pragma_foreign_key_list('user_game_defaults')") ==
               0);
        EXPECT(
            integer(db, "SELECT count(*) FROM pragma_foreign_key_list('user_system_defaults')") ==
            0);
        EXPECT(integer(db, "SELECT count(*) FROM pragma_foreign_key_list('ad_hoc_configs')") == 0);
    }

    // Reopening an existing current file is idempotent: no second schema, no version change.
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        EXPECT(database.schemaVersion() == 2);
        EXPECT(database.handle() != nullptr);
        if (database.handle() == nullptr)
            return;
        EXPECT(integer(database.handle(), "PRAGMA user_version") == 2);
        EXPECT(textColumn(database.handle(),
                          "SELECT name FROM sqlite_master WHERE type = 'table' "
                          "AND name NOT LIKE 'sqlite_%' ORDER BY name") == expectedTables);
    }
}

TEST_CASE(historicalV1UpgradeMatchesBaselineAndKeepsData)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path freshPath {directory / "fresh.db"};
    const fs::path baselineV2Path {directory / "baseline-v2.db"};
    const fs::path historicalPath {directory / "historical-v1.db"};
    const fs::path readOnlyPath {directory / "v1-readonly.db"};

    // An independent pre-refactor v2 baseline, built and seeded without the shared plan SQL.
    EXPECT(createHistoricalV2(baselineV2Path));
    std::string baselineSchema;
    std::string baselineContent;
    {
        RawDatabase raw;
        EXPECT(openRaw(baselineV2Path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(seedHistoricalV1Rows(raw.db));
        EXPECT(closeCleanly(raw, baselineV2Path));
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(baselineV2Path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(integer(raw.db, "PRAGMA user_version") == 2);
        baselineSchema = schemaSnapshot(raw.db);
        baselineContent = contentSnapshot(raw.db);
        EXPECT(!baselineSchema.empty());
        EXPECT(baselineContent.find("Historical") != std::string::npos);
    }

    // A fresh current database stores exactly the historical DDL and enforces the same constraints.
    {
        ProfileDatabase fresh {freshPath.string()};
        EXPECT(fresh.isResolved());
        if (!fresh.isResolved())
            return;
        EXPECT(integer(fresh.handle(), "PRAGMA user_version") == 2);
        EXPECT(schemaSnapshot(fresh.handle()) == baselineSchema);
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO play_status (system, record_type, record_path) "
                        "VALUES ('snes', 'collection', 'Bad')"));
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO play_status (system, record_type, record_path, favorite) "
                        "VALUES ('snes', 'game', 'Bad', 2)"));
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO revisions (scope_type, scope_key, created_at, source, "
                        "summary, payload_json, payload_sha256) "
                        "VALUES ('bad_scope', '', 'now', 'ui', 's', '{}', 'h')"));
        EXPECT(!execute(fresh.handle(), "INSERT INTO ui_settings (key, value_type, value_text) "
                                        "VALUES ('bad', 'blob', 'x')"));
        EXPECT(!execute(fresh.handle(), "INSERT INTO system_prefs (system, launch_on_other_screen) "
                                        "VALUES ('snes', 2)"));
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO game_prefs (system, record_type, record_path, hidden) "
                        "VALUES ('snes', 'game', 'Bad', 2)"));
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) "
                        "VALUES ('profile_meta', '', 999)"));
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO custom_collection_items (collection_name, system, "
                        "record_path) VALUES ('missing', 'snes', 'Bad')"));
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO user_game_defaults (system, game_key, preset_uuid, ad_hoc) "
                        "VALUES ('snes', 'Bad', NULL, 0)"));
        EXPECT(!execute(fresh.handle(),
                        "INSERT INTO user_game_defaults (system, game_key, preset_uuid, ad_hoc) "
                        "VALUES ('snes', 'Bad', 'preset', 1)"));
    }

    // Build historical v1 directly from the frozen baseline, seed known rows and leave it clean.
    EXPECT(createHistoricalV1(historicalPath));
    {
        RawDatabase raw;
        EXPECT(openRaw(historicalPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(seedHistoricalV1Rows(raw.db));
        EXPECT(closeCleanly(raw, historicalPath));
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(historicalPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") ==
               0);
        EXPECT(integer(raw.db,
                       "SELECT count(*) FROM sqlite_master WHERE name = 'ad_hoc_configs'") == 0);
        EXPECT(text(raw.db, "SELECT display_name FROM profile_meta") == "Historical");
        EXPECT(integer(raw.db, "SELECT playcount FROM play_status WHERE system = 'snes' AND "
                               "record_path = 'Game.sfc'") == 7);
    }

    // A read-only open of the older file reads v1 tables without migrating it.
    fs::copy_file(historicalPath, readOnlyPath);
    const std::string readOnlyBytes {readFileBytes(readOnlyPath)};
    {
        ProfileDatabase readOnly {readOnlyPath.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.schemaVersion() == 1);
        if (readOnly.isResolved()) {
            EXPECT(text(readOnly.handle(), "SELECT display_name FROM profile_meta") ==
                   "Historical");
            EXPECT(integer(readOnly.handle(),
                           "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") == 0);
        }
    }
    EXPECT(readFileBytes(readOnlyPath) == readOnlyBytes);

    // A writable open upgrades the historical v1 file to the current schema and keeps every row.
    {
        ProfileDatabase migrated {historicalPath.string()};
        EXPECT(migrated.isResolved());
        EXPECT(migrated.error().empty());
        EXPECT(migrated.schemaVersion() == 2);
        if (!migrated.isResolved())
            return;
        EXPECT(integer(migrated.handle(), "PRAGMA user_version") == 2);
        EXPECT(schemaSnapshot(migrated.handle()) == baselineSchema);
        EXPECT(contentSnapshot(migrated.handle()) == baselineContent);
        int validatedVersion {-1};
        std::string validationError {"stale"};
        EXPECT(
            ProfileSchema::validateDatabase(migrated.handle(), validatedVersion, validationError));
        EXPECT(validatedVersion == 2);
        EXPECT(validationError.empty());
        std::string checkpointError;
        EXPECT(migrated.checkpointTruncate(checkpointError));
        EXPECT(checkpointError.empty());
    }

    // An independent clean reopen proves the committed rows and schema persisted.
    {
        RawDatabase reopened;
        EXPECT(openRaw(historicalPath, SQLITE_OPEN_READWRITE, reopened));
        if (reopened.db == nullptr)
            return;
        EXPECT(integer(reopened.db, "PRAGMA user_version") == 2);
        EXPECT(schemaSnapshot(reopened.db) == baselineSchema);
        EXPECT(contentSnapshot(reopened.db) == baselineContent);
        EXPECT(text(reopened.db, "SELECT display_name FROM profile_meta") == "Historical");
        EXPECT(text(reopened.db, "SELECT avatar_id FROM profile_meta") == "fox");
        EXPECT(text(reopened.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") ==
               "dark");
        EXPECT(text(reopened.db, "SELECT altemulator FROM game_prefs WHERE system = 'snes' AND "
                                 "record_path = 'Game.sfc'") == "alt-emu");
        EXPECT(integer(reopened.db, "SELECT playcount FROM play_status WHERE system = 'snes' "
                                    "AND record_path = 'Game.sfc'") == 7);
        EXPECT(text(reopened.db,
                    "SELECT alternative_emulator FROM system_prefs WHERE system = 'snes'") ==
               "lr-snes9x");
        EXPECT(integer(reopened.db, "SELECT active_rev_id FROM scope_heads "
                                    "WHERE scope_type = 'ui_settings'") == 2);
        EXPECT(integer(reopened.db, "SELECT pinned FROM revisions WHERE rev_id = 2") == 1);
        EXPECT(text(reopened.db,
                    "SELECT hex(content) FROM override_blobs WHERE sha256 = 'blob-sha'") ==
               "010203");
        EXPECT(text(reopened.db,
                    "SELECT shader_preset FROM game_launch_configs WHERE system = 'snes' AND "
                    "record_path = 'Game.sfc'") == "crt");
        EXPECT(text(reopened.db, "SELECT emulator FROM game_launch_files WHERE rev_id = 1 AND "
                                 "rel_path = 'saves/game.sav'") == "lr-snes9x");
        EXPECT(integer(reopened.db, "SELECT count(*) FROM custom_collection_items "
                                    "WHERE collection_name = 'Favorites'") == 1);
        EXPECT(integer(reopened.db, "SELECT count(*) FROM user_presets") == 0);
        EXPECT(integer(reopened.db, "SELECT count(*) FROM user_game_defaults") == 0);
        EXPECT(integer(reopened.db, "SELECT count(*) FROM user_system_defaults") == 0);
        EXPECT(integer(reopened.db, "SELECT count(*) FROM ad_hoc_configs") == 0);
    }
}

TEST_CASE(tooNewCorruptAndIncompleteFilesAreRefusedWithoutTouchingThem)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};

    // A complete current-schema file that a newer frontend has stamped with a higher schema
    // version. Its tables are intact, so only the version guard can refuse it.
    const fs::path newer {directory / "newer.db"};
    {
        ProfileDatabase database {newer.string()};
        EXPECT(database.isResolved());
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(newer, SQLITE_OPEN_READWRITE, raw));
        EXPECT(execute(raw.db, "PRAGMA user_version = 3"));
    }
    const std::string newerBytes {readFileBytes(newer)};
    EXPECT(!newerBytes.empty());
    {
        RawDatabase raw;
        EXPECT(openRaw(newer, SQLITE_OPEN_READWRITE, raw));
        EXPECT(integer(raw.db, "PRAGMA user_version") == 3);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE type = 'table' "
                               "AND name = 'profile_meta'") == 1);
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(newer, SQLITE_OPEN_READWRITE, raw));
        EXPECT(integer(raw.db, "PRAGMA user_version") == 3);
    }
    {
        ProfileDatabase database {newer.string()};
        EXPECT(!database.isResolved());
        EXPECT(!database.error().empty());
        EXPECT(database.loadErrors().size() == 1);
        EXPECT(database.handle() == nullptr);
    }
    EXPECT(readFileBytes(newer) == newerBytes);

    // Bytes that are not a SQLite database at all.
    const fs::path corrupt {directory / "corrupt.db"};
    EXPECT(writeCorruptProfileFile(corrupt));
    const std::string corruptBytes {readFileBytes(corrupt)};
    EXPECT(corruptBytes.size() == 117);
    {
        ProfileDatabase database {corrupt.string()};
        EXPECT(!database.isResolved());
        EXPECT(!database.error().empty());
        EXPECT(database.handle() == nullptr);
    }
    EXPECT(readFileBytes(corrupt) == corruptBytes);
    EXPECT(!fs::exists(corrupt.string() + "-wal"));
    EXPECT(!fs::exists(corrupt.string() + "-shm"));

    // A current-schema file that lost one of its tables.
    const fs::path incomplete {directory / "incomplete.db"};
    {
        ProfileDatabase database {incomplete.string()};
        EXPECT(database.isResolved());
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(incomplete, SQLITE_OPEN_READWRITE, raw));
        EXPECT(execute(raw.db, "DROP TABLE game_prefs"));
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = 'game_prefs'") ==
               0);
    }
    const std::string incompleteBytes {readFileBytes(incomplete)};
    {
        ProfileDatabase database {incomplete.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.error().find("game_prefs") != std::string::npos);
        EXPECT(database.handle() == nullptr);
    }
    EXPECT(readFileBytes(incomplete) == incompleteBytes);
}

TEST_CASE(readOnlyRefusesMissingUninitializedAndNewerFiles)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};

    // A missing file is not created.
    const fs::path missing {directory / "missing.db"};
    {
        ProfileDatabase database {missing.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
    }
    EXPECT(!fs::exists(missing));

    // An uninitialized file stays uninitialized and untouched.
    const fs::path uninitialized {directory / "uninitialized.db"};
    {
        RawDatabase raw;
        EXPECT(openRaw(uninitialized, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, raw));
        EXPECT(execute(raw.db, "CREATE TABLE marker (value TEXT)"));
        EXPECT(integer(raw.db, "PRAGMA user_version") == 0);
    }
    const std::string uninitializedBytes {readFileBytes(uninitialized)};
    EXPECT(!uninitializedBytes.empty());
    {
        ProfileDatabase database {uninitialized.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(!database.isResolved());
        EXPECT(!database.error().empty());
    }
    EXPECT(readFileBytes(uninitialized) == uninitializedBytes);
    EXPECT(!fs::exists(uninitialized.string() + "-wal"));

    // A newer file stays untouched in read-only mode too.
    const fs::path newer {directory / "newer.db"};
    {
        ProfileDatabase database {newer.string()};
        EXPECT(database.isResolved());
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(newer, SQLITE_OPEN_READWRITE, raw));
        EXPECT(execute(raw.db, "PRAGMA user_version = 3"));
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE type = 'table' "
                               "AND name = 'profile_meta'") == 1);
    }
    const std::string newerBytes {readFileBytes(newer)};
    {
        ProfileDatabase database {newer.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(!database.isResolved());
        EXPECT(!database.error().empty());
    }
    EXPECT(readFileBytes(newer) == newerBytes);

    // A valid current-schema file resolves and refuses writes.
    const fs::path valid {directory / "valid.db"};
    {
        ProfileDatabase database {valid.string()};
        EXPECT(database.isResolved());
    }
    {
        ProfileDatabase database {valid.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(database.isResolved());
        EXPECT(database.mode() == ProfileDatabase::OpenMode::readOnly);
        EXPECT(database.handle() != nullptr);
        if (database.handle() == nullptr)
            return;

        EXPECT(sqlite3_exec(database.handle(),
                            "INSERT INTO ui_settings (key, value_type, value_text) "
                            "VALUES ('theme', 'string', 'dark')",
                            nullptr, nullptr, nullptr) != SQLITE_OK);

        FakeClock clock;
        RevisionStore store {database, clock, 50};
        const CommitResult result {
            store.commitScope(RevisionScopeType::uiSettings, std::string(), RevisionSource::ui,
                              "write on a read-only file", "dark", materializeUiTheme)};
        EXPECT(result.status == CommitStatus::failure);
        EXPECT(!result.error.empty());

        // An independent handle proves no row was written. It is opened read-write so it does not
        // need the read-only WAL fallback the store uses.
        RawDatabase raw;
        EXPECT(openRaw(valid, SQLITE_OPEN_READWRITE, raw));
        EXPECT(integer(raw.db, "SELECT count(*) FROM ui_settings") == 0);
        EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 0);
    }
}

TEST_CASE(readOnlyReadsACleanlyStoppedWalDatabaseWithoutSideFiles)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    const fs::path wal {path.string() + "-wal"};
    const fs::path shm {path.string() + "-shm"};

    // A current-schema database with one committed revision and its materialized row.
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;

        FakeClock clock;
        RevisionStore store {database, clock, 50};
        const CommitResult result {store.commitScope(RevisionScopeType::uiSettings, std::string(),
                                                     RevisionSource::ui, "seed theme", "dark",
                                                     materializeUiTheme)};
        EXPECT(result.status == CommitStatus::committed);
        EXPECT(result.revId == 1);

        std::string error;
        EXPECT(database.checkpointTruncate(error));
        EXPECT(error.empty());
    }

    // A cleanly stopped profile has no WAL side files, and a read-only connection cannot create
    // the shared-memory index it needs for a normal WAL open.
    std::error_code removeError;
    fs::remove(wal, removeError);
    removeError.clear();
    fs::remove(shm, removeError);
    EXPECT(!fs::exists(wal));
    EXPECT(!fs::exists(shm));

    const std::string beforeBytes {readFileBytes(path)};
    EXPECT(!beforeBytes.empty());

    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(database.isResolved());
        EXPECT(database.error().empty());
        EXPECT(database.handle() != nullptr);
        if (database.handle() == nullptr)
            return;

        // The committed revision and the materialized value are readable through the read-only
        // snapshot.
        EXPECT(integer(database.handle(), "SELECT count(*) FROM revisions") == 1);
        EXPECT(integer(database.handle(), "SELECT rev_id FROM revisions") == 1);
        EXPECT(text(database.handle(), "SELECT payload_json FROM revisions WHERE rev_id = 1") ==
               "dark");
        EXPECT(text(database.handle(), "SELECT value_text FROM ui_settings WHERE key = 'theme'") ==
               "dark");

        // It is still a read-only connection.
        EXPECT(sqlite3_exec(database.handle(),
                            "INSERT INTO ui_settings (key, value_type, value_text) "
                            "VALUES ('other', 'string', 'x')",
                            nullptr, nullptr, nullptr) != SQLITE_OK);
    }

    // Reading the snapshot created no side files and left the database file untouched.
    EXPECT(!fs::exists(wal));
    EXPECT(!fs::exists(shm));
    EXPECT(readFileBytes(path) == beforeBytes);
}

TEST_CASE(commitIsAtomicCoalescesIdenticalPayloadsAndRollsBackFailures)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};

    ProfileDatabase database {path.string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;

    FakeClock clock;
    RevisionStore store {database, clock, 50};
    const std::string key;

    const CommitResult first {store.commitScope(RevisionScopeType::uiSettings, key,
                                                RevisionSource::ui, "set the theme", "dark",
                                                materializeUiTheme)};
    EXPECT(first.status == CommitStatus::committed);
    EXPECT(first.revId == 1);
    EXPECT(first.error.empty());

    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db == nullptr)
        return;

    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 1);
    EXPECT(text(raw.db, "SELECT scope_type FROM revisions WHERE rev_id = 1") == "ui_settings");
    EXPECT(text(raw.db, "SELECT scope_key FROM revisions WHERE rev_id = 1").empty());
    EXPECT(integer(raw.db, "SELECT parent_rev_id IS NULL FROM revisions WHERE rev_id = 1") == 1);
    EXPECT(integer(raw.db, "SELECT restored_from IS NULL FROM revisions WHERE rev_id = 1") == 1);
    EXPECT(text(raw.db, "SELECT created_at FROM revisions WHERE rev_id = 1") ==
           "2026-11-28T15:55:00Z");
    EXPECT(text(raw.db, "SELECT source FROM revisions WHERE rev_id = 1") == "ui");
    EXPECT(integer(raw.db, "SELECT pinned FROM revisions WHERE rev_id = 1") == 0);
    EXPECT(text(raw.db, "SELECT summary FROM revisions WHERE rev_id = 1") == "set the theme");
    EXPECT(text(raw.db, "SELECT payload_json FROM revisions WHERE rev_id = 1") == "dark");
    EXPECT(text(raw.db, "SELECT payload_sha256 FROM revisions WHERE rev_id = 1") ==
           ProfileRevision::sha256Hex("dark"));
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'ui_settings' AND scope_key = ''") == 1);
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "dark");

    // An identical payload is not a new revision.
    const CommitResult repeated {store.commitScope(RevisionScopeType::uiSettings, key,
                                                   RevisionSource::ui, "set the theme again",
                                                   "dark", materializeUiTheme)};
    EXPECT(repeated.status == CommitStatus::noOp);
    EXPECT(repeated.revId == 1);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 1);
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'ui_settings' AND scope_key = ''") == 1);

    // A failing materializer rolls back its own write, the revision and the head.
    const CommitResult failed {store.commitScope(RevisionScopeType::uiSettings, key,
                                                 RevisionSource::ui, "a failure", "rolled back",
                                                 materializeThenFail)};
    EXPECT(failed.status == CommitStatus::failure);
    EXPECT(!failed.error.empty());
    EXPECT(failed.revId == 0);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 1);
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'ui_settings' AND scope_key = ''") == 1);
    EXPECT(integer(raw.db, "SELECT count(*) FROM ui_settings WHERE key = 'theme'") == 1);
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "dark");

    // A different payload appends the next link of the chain.
    const CommitResult second {store.commitScope(RevisionScopeType::uiSettings, key,
                                                 RevisionSource::ui, "second theme", "light",
                                                 materializeUiTheme)};
    EXPECT(second.status == CommitStatus::committed);
    EXPECT(second.revId == 2);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 2);
    EXPECT(integer(raw.db, "SELECT parent_rev_id FROM revisions WHERE rev_id = 2") == 1);
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "light");
}

TEST_CASE(rollbackAppendsAndNeverTouchesAnotherScope)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};

    ProfileDatabase database {path.string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;

    FakeClock clock;
    RevisionStore store {database, clock, 50};
    const std::string uiKey;
    const std::string gameKey {"snes:game:Super Mario World.sfc"};

    {
        RawDatabase raw;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
        EXPECT(execute(raw.db, "INSERT INTO play_status (system, record_type, record_path, "
                               "favorite, completed, playcount, playtime_sec, lastplayed) "
                               "VALUES ('snes', 'game', 'Super Mario World.sfc', 1, 0, 3, 120, "
                               "'20261128T140000')"));
    }

    const CommitResult first {store.commitScope(RevisionScopeType::uiSettings, uiKey,
                                                RevisionSource::ui, "first theme", "dark",
                                                materializeUiTheme)};
    EXPECT(first.status == CommitStatus::committed);
    EXPECT(first.revId == 1);

    const CommitResult game {store.commitScope(RevisionScopeType::gamePrefs, gameKey,
                                               RevisionSource::ui, "first sort", "B1",
                                               materializeGamePref)};
    EXPECT(game.status == CommitStatus::committed);
    EXPECT(game.revId == 2);

    const CommitResult second {store.commitScope(RevisionScopeType::uiSettings, uiKey,
                                                 RevisionSource::ui, "second theme", "light",
                                                 materializeUiTheme)};
    EXPECT(second.status == CommitStatus::committed);
    EXPECT(second.revId == 3);

    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db == nullptr)
        return;

    // Prove the state that has to survive the rollback exists first.
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 3);
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:Super Mario World.sfc'") == 2);
    EXPECT(text(raw.db, "SELECT collectionsortname FROM game_prefs "
                        "WHERE system = 'snes' AND record_path = 'Super Mario World.sfc'") == "B1");
    EXPECT(integer(raw.db, "SELECT favorite FROM play_status "
                           "WHERE system = 'snes' AND record_path = 'Super Mario World.sfc'") == 1);
    EXPECT(integer(raw.db, "SELECT playcount FROM play_status "
                           "WHERE system = 'snes' AND record_path = 'Super Mario World.sfc'") == 3);

    // Rolling the UI settings back appends a revision and restores the first payload.
    const CommitResult rolledBack {store.rollbackScope(
        RevisionScopeType::uiSettings, uiKey, 1, "restore the first theme", materializeUiTheme)};
    EXPECT(rolledBack.status == CommitStatus::committed);
    EXPECT(rolledBack.revId == 4);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 4);
    EXPECT(integer(raw.db, "SELECT parent_rev_id FROM revisions WHERE rev_id = 4") == 3);
    EXPECT(integer(raw.db, "SELECT restored_from FROM revisions WHERE rev_id = 4") == 1);
    EXPECT(text(raw.db, "SELECT source FROM revisions WHERE rev_id = 4") == "rollback");
    EXPECT(text(raw.db, "SELECT payload_json FROM revisions WHERE rev_id = 4") == "dark");
    EXPECT(text(raw.db, "SELECT payload_sha256 FROM revisions WHERE rev_id = 4") ==
           ProfileRevision::sha256Hex("dark"));
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "dark");
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'ui_settings' AND scope_key = ''") == 4);

    // The other scope, its materialized row and the unversioned play status are untouched.
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:Super Mario World.sfc'") == 2);
    EXPECT(text(raw.db, "SELECT collectionsortname FROM game_prefs "
                        "WHERE system = 'snes' AND record_path = 'Super Mario World.sfc'") == "B1");
    EXPECT(integer(raw.db, "SELECT favorite FROM play_status "
                           "WHERE system = 'snes' AND record_path = 'Super Mario World.sfc'") == 1);
    EXPECT(integer(raw.db, "SELECT playcount FROM play_status "
                           "WHERE system = 'snes' AND record_path = 'Super Mario World.sfc'") == 3);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE rev_id = 1") == 1);

    // Rolling the rollback back returns to the later payload without losing the first one.
    const CommitResult forward {store.rollbackScope(
        RevisionScopeType::uiSettings, uiKey, 3, "restore the second theme", materializeUiTheme)};
    EXPECT(forward.status == CommitStatus::committed);
    EXPECT(forward.revId == 5);
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "light");
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions "
                           "WHERE scope_type = 'ui_settings' AND scope_key = ''") == 4);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE rev_id = 1") == 1);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE rev_id = 3") == 1);

    // A revision of another scope is refused and nothing changes.
    const CommitResult refused {store.rollbackScope(RevisionScopeType::uiSettings, uiKey, 2,
                                                    "wrong scope", materializeUiTheme)};
    EXPECT(refused.status == CommitStatus::failure);
    EXPECT(!refused.error.empty());
    EXPECT(refused.revId == 0);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 5);
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'ui_settings' AND scope_key = ''") == 5);
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "light");
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'game_prefs' "
                           "AND scope_key = 'snes:game:Super Mario World.sfc'") == 2);
}

TEST_CASE(retentionKeepsPinnedRevisionsAndTheActiveHead)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};

    ProfileDatabase database {path.string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;

    FakeClock clock;
    RevisionStore store {database, clock, 50};
    const std::string key;

    for (int index {1}; index <= 60; ++index) {
        const std::string payload {"v" + std::to_string(index)};
        const CommitResult result {store.commitScope(RevisionScopeType::uiSettings, key,
                                                     RevisionSource::ui, "step", payload,
                                                     materializeUiTheme)};
        EXPECT(result.status == CommitStatus::committed);
        EXPECT(result.revId == index);
        if (result.status != CommitStatus::committed)
            return;

        if (index == 5) {
            std::string error;
            EXPECT(store.setLabelAndPin(RevisionScopeType::uiSettings, key, 1, "baseline", true,
                                        error));
            EXPECT(error.empty());
            EXPECT(
                store.setLabelAndPin(RevisionScopeType::uiSettings, key, 5, "preset", true, error));
            EXPECT(error.empty());
        }
    }

    const std::vector<sqlite3_int64> expectedIds {
        1,  5,  11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
        27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44,
        45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60};
    EXPECT(revisionIds(store.listRevisions(RevisionScopeType::uiSettings, key)) == expectedIds);
    EXPECT(store.listRevisions(RevisionScopeType::uiSettings, key).size() == 52);

    const std::optional<RevisionRecord> head {
        store.getActiveHead(RevisionScopeType::uiSettings, key)};
    EXPECT(head.has_value());
    if (head)
        EXPECT(head->revId == 60);

    const std::optional<RevisionRecord> first {store.getRevision(1)};
    EXPECT(first.has_value());
    if (first) {
        EXPECT(first->pinned);
        EXPECT(first->label == "baseline");
        EXPECT(!first->parentRevId.has_value());
    }
    const std::optional<RevisionRecord> fifth {store.getRevision(5)};
    EXPECT(fifth.has_value());
    if (fifth) {
        EXPECT(fifth->pinned);
        EXPECT(fifth->label == "preset");
        // Its parent (4) was pruned, so the reference was cleared instead of dangling.
        EXPECT(!fifth->parentRevId.has_value());
    }

    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db == nullptr)
        return;

    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE scope_type = 'ui_settings' "
                           "AND scope_key = ''") == 52);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE rev_id IN (2, 3, 4, 6, 7, 8, 9, "
                           "10)") == 0);
    EXPECT(integer(raw.db, "SELECT parent_rev_id IS NULL FROM revisions WHERE rev_id = 11") == 1);
    EXPECT(integer(raw.db, "SELECT parent_rev_id FROM revisions WHERE rev_id = 12") == 11);
    EXPECT(integer(raw.db, "SELECT parent_rev_id FROM revisions WHERE rev_id = 60") == 59);
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "v60");

    // A sibling scope is not touched by the UI scope's retention.
    const CommitResult sibling {store.commitScope(RevisionScopeType::systemPrefs, "snes",
                                                  RevisionSource::ui, "sibling", "{}",
                                                  materializeNothing)};
    EXPECT(sibling.status == CommitStatus::committed);
    EXPECT(sibling.revId == 61);
    EXPECT(revisionIds(store.listRevisions(RevisionScopeType::uiSettings, key)) == expectedIds);
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions WHERE rev_id = 61") == 1);
    EXPECT(integer(raw.db, "SELECT active_rev_id FROM scope_heads "
                           "WHERE scope_type = 'system_prefs' AND scope_key = 'snes'") == 61);
}

TEST_CASE(checkpointTruncateLeavesTheCommittedDataReadable)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    const fs::path wal {path.string() + "-wal"};

    ProfileDatabase database {path.string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;

    FakeClock clock;
    RevisionStore store {database, clock, 50};
    for (int index {1}; index <= 3; ++index) {
        const CommitResult result {
            store.commitScope(RevisionScopeType::uiSettings, std::string(), RevisionSource::ui,
                              "step", "v" + std::to_string(index), materializeUiTheme)};
        EXPECT(result.status == CommitStatus::committed);
        EXPECT(result.revId == index);
        if (result.status != CommitStatus::committed)
            return;
    }

    std::string error;
    EXPECT(database.checkpointTruncate(error));
    EXPECT(error.empty());
    EXPECT(!fs::exists(wal) || fs::file_size(wal) == 0);

    // An independent handle reads the committed rows after the checkpoint.
    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READONLY, raw));
    if (raw.db == nullptr)
        return;
    EXPECT(integer(raw.db, "SELECT count(*) FROM revisions") == 3);
    EXPECT(text(raw.db, "SELECT payload_json FROM revisions WHERE rev_id = 3") == "v3");
    EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") == "v3");
}

TEST_CASE(createdAtIsConvertedToTheSchemaTimestamp)
{
    EXPECT(RevisionStore::formatCreatedAt("20261128T155500") ==
           std::optional<std::string> {"2026-11-28T15:55:00Z"});
    EXPECT(!RevisionStore::formatCreatedAt("2026-11-28T15:55:00Z").has_value());
    EXPECT(!RevisionStore::formatCreatedAt("20261128X155500").has_value());
    EXPECT(!RevisionStore::formatCreatedAt("20261128T15550").has_value());
    EXPECT(!RevisionStore::formatCreatedAt("20261128T1555000").has_value());
}

TEST_CASE(profileSchemaPlanIsOrderedAndDerivesLatestFromTheBatches)
{
    EXPECT(ProfileSchema::latestVersion() == 2);
    EXPECT(ProfileSchema::kLatestVersion == ProfileDatabase::kSchemaVersion);
    EXPECT(ProfileSchema::batchCount() == 2);
    const ProfileSchema::SchemaBatch* batchOne {ProfileSchema::batchForTarget(1)};
    const ProfileSchema::SchemaBatch* batchTwo {ProfileSchema::batchForTarget(2)};
    EXPECT(batchOne != nullptr);
    EXPECT(batchTwo != nullptr);
    EXPECT(ProfileSchema::batchForTarget(-1) == nullptr);
    EXPECT(ProfileSchema::batchForTarget(0) == nullptr);
    EXPECT(ProfileSchema::batchForTarget(3) == nullptr);
    if (batchOne == nullptr || batchTwo == nullptr)
        return;
    EXPECT(batchOne == &ProfileSchema::batches()[0]);
    EXPECT(batchTwo == &ProfileSchema::batches()[1]);
    EXPECT(batchOne->targetVersion == 1);
    EXPECT(batchTwo->targetVersion == 2);
    EXPECT(batchOne->sql != nullptr);
    EXPECT(batchTwo->sql != nullptr);
    EXPECT(batchOne->size > 0);
    EXPECT(batchTwo->size > 0);
    if (batchOne->sql == nullptr || batchTwo->sql == nullptr)
        return;
    EXPECT(std::strlen(batchOne->sql) == batchOne->size);
    EXPECT(std::strlen(batchTwo->sql) == batchTwo->size);

    const std::string v1Sql {batchOne->sql, batchOne->size};
    const std::string v2Sql {batchTwo->sql, batchTwo->size};
    EXPECT(v1Sql.find("CREATE TABLE play_status") != std::string::npos);
    EXPECT(v1Sql.find("CREATE TABLE game_launch_files") != std::string::npos);
    EXPECT(v1Sql.find("CREATE INDEX idx_revisions_scope") != std::string::npos);
    EXPECT(v1Sql.find("user_presets") == std::string::npos);
    EXPECT(v2Sql.find("CREATE TABLE user_presets") != std::string::npos);
    EXPECT(v2Sql.find("CREATE TABLE user_game_defaults") != std::string::npos);
    EXPECT(v2Sql.find("CREATE TABLE user_system_defaults") != std::string::npos);
    EXPECT(v2Sql.find("CREATE TABLE ad_hoc_configs") != std::string::npos);
    EXPECT(v2Sql.find("CREATE INDEX idx_user_presets_system") != std::string::npos);

    const auto withoutSqlStringLiterals = [](const std::string& sql) {
        std::string stripped;
        bool inLiteral {false};
        for (std::size_t index {0}; index < sql.size(); ++index) {
            const char character {sql[index]};
            if (!inLiteral) {
                if (character == '\'') {
                    inLiteral = true;
                    stripped.push_back(' ');
                }
                else {
                    stripped.push_back(character);
                }
                continue;
            }
            if (character == '\'' && index + 1 < sql.size() && sql[index + 1] == '\'') {
                ++index;
                continue;
            }
            if (character == '\'')
                inLiteral = false;
        }
        return stripped;
    };
    const auto uppercase = [](const std::string& text) {
        std::string upper {text};
        for (char& character : upper) {
            if (character >= 'a' && character <= 'z')
                character = static_cast<char>(character - 'a' + 'A');
        }
        return upper;
    };
    for (const std::string& batch : {v1Sql, v2Sql}) {
        const std::string upper {uppercase(withoutSqlStringLiterals(batch))};
        EXPECT(upper.find("PRAGMA") == std::string::npos);
        EXPECT(upper.find("USER_VERSION") == std::string::npos);
        EXPECT(upper.find("JOURNAL_MODE") == std::string::npos);
        EXPECT(upper.find("BEGIN") == std::string::npos);
        EXPECT(upper.find("COMMIT") == std::string::npos);
        EXPECT(upper.find("ROLLBACK") == std::string::npos);
        EXPECT(upper.find("SAVEPOINT") == std::string::npos);
    }
}

TEST_CASE(schemaPlanGenerationRejectsMalformedInput)
{
#if !defined(_WIN64)
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-schema-generator"};
    const fs::path root {tempDirectory.path()};

    const auto writeFile = [&](const fs::path& directory, const std::string& relative,
                               const std::string& contents) {
        const fs::path path {directory / relative};
        fs::create_directories(path.parent_path());
        EXPECT(writeFileBytes(path, contents));
    };

    const fs::path validDir {root / "valid"};
    writeFile(validDir, "schema/001_first.sql", "CREATE TABLE first (id INTEGER);\n");
    writeFile(validDir, "schema/002_second.sql", "CREATE TABLE second (id INTEGER);\n");
    writeFile(validDir, "plan.txt", "# ordered plan\n\n001_first.sql\n002_second.sql\n");
    std::string output;
    EXPECT(
        runSchemaGenerator(validDir / "plan.txt", validDir / "schema", validDir / "out", output));
    const fs::path generatedHeader {validDir / "out/profiles/ProfileSchemaGenerated.h"};
    const fs::path generatedSource {validDir / "out/profiles/ProfileSchemaGenerated.cpp"};
    EXPECT(fs::exists(generatedHeader));
    EXPECT(fs::exists(generatedSource));
    const std::string headerText {readFileBytes(generatedHeader)};
    const std::string sourceText {readFileBytes(generatedSource)};
    EXPECT(headerText.find("kLatestVersion {2}") != std::string::npos);
    EXPECT(headerText.find("kGeneratedBatchCount {2}") != std::string::npos);
    EXPECT(sourceText.find("CREATE TABLE first (id INTEGER);") != std::string::npos);
    EXPECT(sourceText.find("CREATE TABLE second (id INTEGER);") != std::string::npos);
    EXPECT(sourceText.find("CREATE TABLE second") > sourceText.find("CREATE TABLE first"));

    struct FailureCase {
        std::string name;
        std::vector<std::pair<std::string, std::string>> batchFiles;
        std::string manifest;
        std::vector<std::string> expectedFragments;
    };
    const std::vector<FailureCase> failureCases {
        {"missing",
         {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"}},
         "001_first.sql\n002_missing.sql\n",
         {"missing"}},
        {"duplicate-file",
         {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"}},
         "001_first.sql\n001_first.sql\n",
         {"duplicate"}},
        {"duplicate-number",
         {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"},
          {"001_second.sql", "CREATE TABLE second (id INTEGER);\n"}},
         "001_first.sql\n001_second.sql\n",
         {"duplicate"}},
        {"empty", {{"001_first.sql", "  \n\n"}}, "001_first.sql\n", {"empty"}},
        {"misordered",
         {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"},
          {"002_second.sql", "CREATE TABLE second (id INTEGER);\n"}},
         "002_second.sql\n001_first.sql\n",
         {"misordered"}},
        {"gap",
         {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"},
          {"003_third.sql", "CREATE TABLE third (id INTEGER);\n"}},
         "001_first.sql\n003_third.sql\n",
         {"misordered", "missing"}},
        {"unlisted",
         {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"},
          {"002_extra.sql", "CREATE TABLE extra (id INTEGER);\n"}},
         "001_first.sql\n",
         {"unlisted"}},
        {"invalid-name",
         {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"}},
         "profile.sql\n",
         {"not a numbered"}},
    };
    for (const FailureCase& failure : failureCases) {
        const fs::path caseDir {root / failure.name};
        for (const auto& batchFile : failure.batchFiles)
            writeFile(caseDir, "schema/" + batchFile.first, batchFile.second);
        writeFile(caseDir, "plan.txt", failure.manifest);
        std::string caseOutput;
        const bool succeeded {runSchemaGenerator(caseDir / "plan.txt", caseDir / "schema",
                                                 caseDir / "out", caseOutput)};
        EXPECT(!succeeded);
        bool matched {true};
        for (const std::string& fragment : failure.expectedFragments) {
            if (caseOutput.find(fragment) == std::string::npos) {
                matched = false;
                std::printf("    generator case '%s' expected '%s' in output: %s\n",
                            failure.name.c_str(), fragment.c_str(), caseOutput.c_str());
            }
        }
        EXPECT(matched);
        EXPECT(!fs::exists(caseDir / "out/profiles/ProfileSchemaGenerated.h"));
        EXPECT(!fs::exists(caseDir / "out/profiles/ProfileSchemaGenerated.cpp"));
    }

    const fs::path directoryCase {root / "unlisted-directory"};
    writeFile(directoryCase, "schema/001_first.sql", "CREATE TABLE first (id INTEGER);\n");
    writeFile(directoryCase, "plan.txt", "001_first.sql\n");
    fs::create_directories(directoryCase / "schema/002_directory.sql");
    std::string directoryOutput;
    EXPECT(runSchemaGenerator(directoryCase / "plan.txt", directoryCase / "schema",
                              directoryCase / "out", directoryOutput));
    EXPECT(fs::exists(directoryCase / "out/profiles/ProfileSchemaGenerated.h"));
    EXPECT(fs::exists(directoryCase / "out/profiles/ProfileSchemaGenerated.cpp"));

    const fs::path treeOut {root / "tree-out"};
    std::string treeOutput;
    EXPECT(runSchemaGenerator(fs::path {ES_APP_PROFILE_SCHEMA_DIR} / "plan.txt",
                              fs::path {ES_APP_PROFILE_SCHEMA_DIR}, treeOut, treeOutput));
    EXPECT(fs::exists(treeOut / "profiles/ProfileSchemaGenerated.h"));
    EXPECT(fs::exists(treeOut / "profiles/ProfileSchemaGenerated.cpp"));
    EXPECT(
        readFileBytes(treeOut / "profiles/ProfileSchemaGenerated.h").find("kLatestVersion {2}") !=
        std::string::npos);
#endif
}

TEST_CASE(schemaValidatorValidatesVersionsShapesAndFixtureExtensions)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-schema-validator"};
    const fs::path directory {tempDirectory.path()};

    const fs::path v1Path {directory / "v1.db"};
    EXPECT(createHistoricalV1(v1Path));
    {
        RawDatabase raw;
        EXPECT(openRaw(v1Path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        int version {-1};
        std::string error {"stale"};
        EXPECT(ProfileSchema::validateDatabase(raw.db, version, error));
        EXPECT(version == 1);
        EXPECT(error.empty());
        error = "stale";
        EXPECT(ProfileSchema::validateShape(raw.db, 1, error));
        EXPECT(error.empty());
        error = "stale";
        EXPECT(!ProfileSchema::validateShape(raw.db, 2, error));
        EXPECT(error.find("user_presets") != std::string::npos);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") ==
               0);
    }

    const fs::path v2Path {directory / "v2.db"};
    EXPECT(createHistoricalV2(v2Path));
    {
        RawDatabase raw;
        EXPECT(openRaw(v2Path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(seedHistoricalV2Rows(raw.db));
        EXPECT(closeCleanly(raw, v2Path));
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(v2Path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        int version {-1};
        std::string error {"stale"};
        EXPECT(ProfileSchema::validateDatabase(raw.db, version, error));
        EXPECT(version == 2);
        EXPECT(error.empty());
        EXPECT(text(raw.db, "SELECT name FROM user_presets WHERE uuid = 'preset-1'") == "Default");
    }

    // Shape validation works before user_version is stamped and inside a write transaction.
    const fs::path pendingPath {directory / "pending-v2.db"};
    EXPECT(createHistoricalV1(pendingPath));
    {
        RawDatabase raw;
        EXPECT(openRaw(pendingPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        const ProfileSchema::SchemaBatch* batch {ProfileSchema::batchForTarget(2)};
        EXPECT(batch != nullptr);
        if (batch == nullptr)
            return;
        EXPECT(execute(raw.db, "BEGIN IMMEDIATE"));
        EXPECT(execute(raw.db, batch->sql));
        EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
        std::string error {"stale"};
        EXPECT(ProfileSchema::validateShape(raw.db, 2, error));
        EXPECT(error.empty());
        EXPECT(execute(raw.db, "PRAGMA user_version = 2"));
        int version {-1};
        error = "stale";
        EXPECT(ProfileSchema::validateDatabase(raw.db, version, error));
        EXPECT(version == 2);
        EXPECT(error.empty());
        EXPECT(execute(raw.db, "COMMIT"));
        EXPECT(closeCleanly(raw, pendingPath));
    }

    // Additional fixture triggers and SQLite internal objects do not fail validation or open.
    const fs::path triggerPath {directory / "fixture-trigger.db"};
    {
        ProfileDatabase database {triggerPath.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        std::string error;
        EXPECT(database.checkpointTruncate(error));
        EXPECT(error.empty());
    }
    removeDatabaseSidecars(triggerPath);
    {
        RawDatabase raw;
        EXPECT(openRaw(triggerPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(execute(raw.db, "CREATE TRIGGER profileflushfail BEFORE INSERT ON ui_settings "
                               "BEGIN SELECT RAISE(ABORT, 'injected'); END"));
        EXPECT(closeCleanly(raw, triggerPath));
    }
    {
        ProfileDatabase database {triggerPath.string()};
        EXPECT(database.isResolved());
        EXPECT(database.error().empty());
        if (!database.isResolved())
            return;
        EXPECT(integer(database.handle(),
                       "SELECT count(*) FROM sqlite_master WHERE type = 'trigger' AND "
                       "name = 'profileflushfail'") == 1);
        EXPECT(integer(database.handle(),
                       "SELECT count(*) FROM sqlite_master WHERE name LIKE 'sqlite_%'") >= 1);
        int version {-1};
        std::string error {"stale"};
        EXPECT(ProfileSchema::validateDatabase(database.handle(), version, error));
        EXPECT(version == 2);
        EXPECT(error.empty());
    }

    // Validation is read-only: it succeeds on a read-only handle and under query_only without
    // changing the file bytes.
    const fs::path readOnlyPath {directory / "readonly.db"};
    {
        ProfileDatabase database {readOnlyPath.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        std::string error;
        EXPECT(database.checkpointTruncate(error));
        EXPECT(error.empty());
    }
    removeDatabaseSidecars(readOnlyPath);
    const std::string readOnlyBytes {readFileBytes(readOnlyPath)};
    {
        ProfileDatabase readOnly {readOnlyPath.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        if (!readOnly.isResolved())
            return;
        int version {-1};
        std::string error {"stale"};
        EXPECT(ProfileSchema::validateDatabase(readOnly.handle(), version, error));
        EXPECT(version == 2);
        EXPECT(error.empty());
        error = "stale";
        EXPECT(ProfileSchema::validateShape(readOnly.handle(), 2, error));
        EXPECT(error.empty());
    }
    EXPECT(readFileBytes(readOnlyPath) == readOnlyBytes);
    {
        RawDatabase raw;
        EXPECT(openRaw(readOnlyPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(execute(raw.db, "PRAGMA query_only = ON"));
        int version {-1};
        std::string error {"stale"};
        EXPECT(ProfileSchema::validateDatabase(raw.db, version, error));
        EXPECT(version == 2);
        EXPECT(error.empty());
        EXPECT(!execute(raw.db, "INSERT INTO ui_settings (key, value_type, value_text) "
                                "VALUES ('x', 'string', 'y')"));
    }

    // Out-of-range versions are rejected by the shape validator too.
    {
        RawDatabase raw;
        EXPECT(openRaw(readOnlyPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        for (const int version : {-1, 0, 3}) {
            std::string error {"stale"};
            EXPECT(!ProfileSchema::validateShape(raw.db, version, error));
            EXPECT(!error.empty());
            EXPECT(error != "stale");
        }
    }
}

TEST_CASE(schemaValidatorRejectsMissingDriftedObjectsAndBadVersions)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-schema-invalid"};
    const fs::path directory {tempDirectory.path()};
    const fs::path sourcePath {directory / "source.db"};
    {
        ProfileDatabase database {sourcePath.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        std::string error;
        EXPECT(database.checkpointTruncate(error));
        EXPECT(error.empty());
    }
    removeDatabaseSidecars(sourcePath);

    int caseCounter {0};
    const auto expectInvalid = [&](const std::string& label,
                                   const std::vector<std::string>& mutations,
                                   const std::vector<std::string>& fragments) {
        const fs::path path {directory / ("mutated-" + std::to_string(++caseCounter) + ".db")};
        fs::copy_file(sourcePath, path);
        RawDatabase mutate;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, mutate));
        if (mutate.db == nullptr)
            return;
        for (const std::string& sql : mutations)
            EXPECT(execute(mutate.db, sql));
        EXPECT(closeCleanly(mutate, path));
        RawDatabase check;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, check));
        if (check.db == nullptr)
            return;
        int version {-1};
        std::string error {"stale"};
        EXPECT(!ProfileSchema::validateDatabase(check.db, version, error));
        EXPECT(version == -1);
        EXPECT(!error.empty());
        EXPECT(error != "stale");
        bool matched {true};
        for (const std::string& fragment : fragments) {
            if (error.find(fragment) == std::string::npos) {
                matched = false;
                std::printf("    validator case '%s' expected '%s' in: %s\n", label.c_str(),
                            fragment.c_str(), error.c_str());
            }
        }
        EXPECT(matched);
    };

    expectInvalid("missing-table", {"DROP TABLE play_status"}, {"play_status", "missing"});
    expectInvalid("missing-v2-table", {"DROP TABLE user_system_defaults"},
                  {"user_system_defaults", "missing"});
    expectInvalid("wrong-table-type",
                  {"DROP TABLE ui_settings",
                   "CREATE VIEW ui_settings AS SELECT 'theme' AS key, 'string' AS value_type, "
                   "'dark' AS value_text"},
                  {"ui_settings", "missing"});
    expectInvalid("missing-column",
                  {"DROP TABLE profile_meta",
                   "CREATE TABLE profile_meta (profile_id TEXT PRIMARY KEY, display_name TEXT "
                   "NOT NULL)"},
                  {"profile_meta", "avatar_id"});
    expectInvalid("wrong-column-type",
                  {"DROP TABLE ad_hoc_configs",
                   "CREATE TABLE ad_hoc_configs (system TEXT NOT NULL, game_key TEXT NOT NULL, "
                   "option_set_json INTEGER NOT NULL, source_preset_uuid TEXT NOT NULL, "
                   "PRIMARY KEY (system, game_key))"},
                  {"ad_hoc_configs", "option_set_json", "type"});
    expectInvalid("wrong-nullability",
                  {"DROP TABLE user_system_defaults",
                   "CREATE TABLE user_system_defaults (system TEXT PRIMARY KEY, preset_uuid TEXT)"},
                  {"user_system_defaults", "preset_uuid", "nullability"});
    expectInvalid("missing-index", {"DROP INDEX idx_revisions_scope"},
                  {"idx_revisions_scope", "missing"});
    expectInvalid("wrong-index-columns",
                  {"DROP INDEX idx_revisions_scope",
                   "CREATE INDEX idx_revisions_scope ON revisions(scope_key, scope_type, "
                   "rev_id DESC)"},
                  {"idx_revisions_scope", "scope_type"});
    expectInvalid("wrong-index-direction",
                  {"DROP INDEX idx_revisions_scope",
                   "CREATE INDEX idx_revisions_scope ON revisions(scope_type, scope_key, "
                   "rev_id ASC)"},
                  {"idx_revisions_scope", "DESC"});
    expectInvalid("wrong-index-table",
                  {"DROP INDEX idx_user_presets_system",
                   "CREATE INDEX idx_user_presets_system ON user_system_defaults(system)"},
                  {"idx_user_presets_system", "user_presets"});
    expectInvalid("wrong-index-uniqueness",
                  {"DROP INDEX idx_user_presets_system",
                   "CREATE UNIQUE INDEX idx_user_presets_system ON user_presets(system, name)"},
                  {"idx_user_presets_system", "definition"});

    const auto expectBadVersion = [&](const std::string& label, int badVersion,
                                      const std::string& databaseFragment,
                                      const std::string& shapeFragment) {
        const fs::path path {directory / (label + ".db")};
        fs::copy_file(sourcePath, path);
        RawDatabase mutate;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, mutate));
        if (mutate.db == nullptr)
            return;
        EXPECT(execute(mutate.db, "PRAGMA user_version = " + std::to_string(badVersion)));
        EXPECT(closeCleanly(mutate, path));
        RawDatabase check;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, check));
        if (check.db == nullptr)
            return;
        int readVersion {-99};
        std::string error {"stale"};
        EXPECT(ProfileSchema::readUserVersion(check.db, readVersion, error));
        EXPECT(readVersion == badVersion);
        EXPECT(error.empty());
        int version {-1};
        error = "stale";
        EXPECT(!ProfileSchema::validateDatabase(check.db, version, error));
        EXPECT(version == -1);
        EXPECT(error.find(databaseFragment) != std::string::npos);
        error = "stale";
        EXPECT(!ProfileSchema::validateShape(check.db, badVersion, error));
        EXPECT(error.find(shapeFragment) != std::string::npos);
        EXPECT(integer(check.db, "PRAGMA user_version") == badVersion);
    };

    expectBadVersion("negative-version", -1, "invalid schema version -1",
                     "invalid schema version -1");
    expectBadVersion("zero-version", 0, "invalid schema version 0", "invalid schema version 0");
    expectBadVersion("future-version", 3, "newer frontend", "unsupported schema version 3");
}

TEST_CASE(schemaValidatorRejectsHistoricalForeignKeyCollationAndHiddenColumnDrift)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-schema-history"};
    const fs::path directory {tempDirectory.path()};
    const fs::path historicalV1 {directory / "historical-v1.db"};
    const fs::path historicalV2 {directory / "historical-v2.db"};
    EXPECT(createHistoricalV1(historicalV1));
    EXPECT(createHistoricalV2(historicalV2));

    int caseCounter {0};
    const auto expectHistoricalDrift = [&](const fs::path& source, const std::string& label,
                                           const std::vector<std::string>& mutations,
                                           const std::vector<std::string>& fragments,
                                           int expectedVersion) {
        const fs::path path {directory / (label + "-" + std::to_string(++caseCounter) + ".db")};
        fs::copy_file(source, path);
        RawDatabase mutate;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, mutate));
        if (mutate.db == nullptr)
            return;
        for (const std::string& sql : mutations)
            EXPECT(execute(mutate.db, sql));
        EXPECT(closeCleanly(mutate, path));
        RawDatabase check;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, check));
        if (check.db == nullptr)
            return;

        std::string error {"stale"};
        EXPECT(!ProfileSchema::validateShape(check.db, expectedVersion, error));
        EXPECT(!error.empty());
        EXPECT(error != "stale");
        bool matched {true};
        for (const std::string& fragment : fragments) {
            if (error.find(fragment) == std::string::npos) {
                matched = false;
                std::printf("    historical drift '%s' expected '%s' in: %s\n", label.c_str(),
                            fragment.c_str(), error.c_str());
            }
        }
        EXPECT(matched);

        int version {-1};
        error = "stale";
        EXPECT(!ProfileSchema::validateDatabase(check.db, version, error));
        EXPECT(version == -1);
        EXPECT(error.find(fragments.front()) != std::string::npos);
    };

    expectHistoricalDrift(
        historicalV1, "foreign-key-cascade",
        {"PRAGMA foreign_keys = OFF", "DROP INDEX idx_revisions_scope", "DROP TABLE revisions",
         R"SQL(CREATE TABLE revisions (
             rev_id          INTEGER PRIMARY KEY AUTOINCREMENT,
             scope_type      TEXT NOT NULL CHECK (scope_type IN (
                               'profile_meta',
                               'ui_settings',
                               'system_prefs',
                               'game_prefs',
                               'collection',
                               'game_launch'
                             )),
             scope_key       TEXT NOT NULL,
             parent_rev_id   INTEGER REFERENCES revisions(rev_id) ON DELETE CASCADE,
             restored_from   INTEGER REFERENCES revisions(rev_id) ON DELETE SET NULL,
             created_at      TEXT NOT NULL,
             source          TEXT NOT NULL CHECK (source IN ('seed', 'migration', 'ui',
                                                             'emulator_exit', 'rollback')),
             label           TEXT,
             pinned          INTEGER NOT NULL DEFAULT 0 CHECK (pinned IN (0, 1)),
             summary         TEXT NOT NULL,
             payload_json    TEXT NOT NULL,
             payload_sha256  TEXT NOT NULL
           ))SQL",
         "CREATE INDEX idx_revisions_scope ON revisions(scope_type, scope_key, rev_id DESC)"},
        {"revisions", "parent_rev_id", "SET NULL", "CASCADE"}, 1);

    expectHistoricalDrift(historicalV1, "missing-foreign-key",
                          {"DROP TABLE custom_collection_items",
                           R"SQL(CREATE TABLE custom_collection_items (
             collection_name TEXT NOT NULL,
             system          TEXT NOT NULL,
             record_path     TEXT NOT NULL,
             PRIMARY KEY (collection_name, system, record_path)
           ))SQL"},
                          {"custom_collection_items", "collection_name", "missing", "foreign key"},
                          1);

    expectHistoricalDrift(historicalV2, "unexpected-foreign-key",
                          {"DROP TABLE user_game_defaults",
                           R"SQL(CREATE TABLE user_game_defaults (
             system       TEXT NOT NULL,
             game_key     TEXT NOT NULL,
             preset_uuid  TEXT REFERENCES user_presets(uuid),
             ad_hoc       INTEGER NOT NULL DEFAULT 0 CHECK (ad_hoc IN (0, 1)),
             PRIMARY KEY (system, game_key),
             CHECK ((ad_hoc = 0 AND preset_uuid IS NOT NULL) OR
                    (ad_hoc = 1 AND preset_uuid IS NULL))
           ))SQL"},
                          {"user_game_defaults", "preset_uuid", "unexpected foreign key"}, 2);

    expectHistoricalDrift(
        historicalV1, "index-collation-v1",
        {"DROP INDEX idx_revisions_scope",
         "CREATE INDEX idx_revisions_scope ON revisions(scope_type COLLATE NOCASE, scope_key, "
         "rev_id DESC)"},
        {"idx_revisions_scope", "scope_type", "collation", "NOCASE", "BINARY"}, 1);

    expectHistoricalDrift(
        historicalV2, "index-collation-v2",
        {"DROP INDEX idx_user_presets_system",
         "CREATE INDEX idx_user_presets_system ON user_presets(system, name COLLATE NOCASE)"},
        {"idx_user_presets_system", "name", "collation", "NOCASE", "BINARY"}, 2);

    expectHistoricalDrift(
        historicalV1, "hidden-generated-column",
        {"ALTER TABLE profile_meta ADD COLUMN generated_name TEXT GENERATED ALWAYS AS "
         "(display_name || ' ' || avatar_id) STORED"},
        {"profile_meta", "generated_name", "unexpected extra column"}, 1);
}

// The current schema and the revision chains are unit-tested here; the per-profile stores that
// use them are covered by their own unit test suites.
