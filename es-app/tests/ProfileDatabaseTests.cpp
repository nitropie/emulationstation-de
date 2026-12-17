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
#include "profiles/RevisionStore.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    std::string readFileBytes(const fs::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    void writeFileBytes(const fs::path& path, const std::string& bytes)
    {
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << bytes;
    }

    class FakeClock : public ProfileState::Clock
    {
    public:
        std::string utcTimestamp() override { return timestamp; }

        std::string timestamp {"20261128T155500"};
    };

    // An independent connection, so a read proves the bytes on disk rather than the store's state.
    struct RawDatabase {
        ~RawDatabase()
        {
            if (db != nullptr)
                sqlite3_close(db);
        }

        sqlite3* db {nullptr};
    };

    bool openRaw(const fs::path& path, int flags, RawDatabase& handle)
    {
        return sqlite3_open_v2(path.string().c_str(), &handle.db, flags, nullptr) == SQLITE_OK;
    }

    bool execute(sqlite3* db, const std::string& sql)
    {
        return sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    sqlite3_int64 integer(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
            return -1;
        sqlite3_int64 value {-1};
        if (sqlite3_step(statement) == SQLITE_ROW)
            value = sqlite3_column_int64(statement, 0);
        sqlite3_finalize(statement);
        return value;
    }

    std::string text(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
            return std::string {};
        std::string value;
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            if (column != nullptr)
                value = std::string {reinterpret_cast<const char*>(column),
                                     static_cast<std::size_t>(sqlite3_column_bytes(statement, 0))};
        }
        sqlite3_finalize(statement);
        return value;
    }

    std::vector<std::string> textColumn(sqlite3* db, const std::string& sql)
    {
        std::vector<std::string> values;
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
            return values;
        while (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            values.emplace_back(
                column == nullptr ?
                    std::string {} :
                    std::string {reinterpret_cast<const char*>(column),
                                 static_cast<std::size_t>(sqlite3_column_bytes(statement, 0))});
        }
        sqlite3_finalize(statement);
        return values;
    }

    std::string schemaSnapshot(sqlite3* db)
    {
        const std::vector<std::string> objects {textColumn(
            db, "SELECT type || ':' || name || ':' || COALESCE(sql, '') FROM sqlite_master "
                "WHERE name NOT LIKE 'sqlite_%' ORDER BY type, name")};
        std::string snapshot;
        for (const std::string& object : objects) {
            snapshot += object;
            snapshot.push_back('\n');
        }
        return snapshot;
    }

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

TEST_CASE(freshCreateEqualsStepwiseMigrationAndKeepsV1Data)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-db"};
    const fs::path directory {tempDirectory.path()};
    const fs::path freshPath {directory / "fresh.db"};
    const fs::path stepwisePath {directory / "stepwise.db"};

    std::string freshSchema;
    {
        ProfileDatabase fresh {freshPath.string()};
        EXPECT(fresh.isResolved());
        if (!fresh.isResolved())
            return;
        EXPECT(integer(fresh.handle(), "PRAGMA user_version") == 2);
        freshSchema = schemaSnapshot(fresh.handle());
    }

    // Build a real v1 database from the same schema statements and seed v1 rows that must survive.
    {
        ProfileDatabase seed {stepwisePath.string()};
        EXPECT(seed.isResolved());
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(stepwisePath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(execute(raw.db, "DROP INDEX idx_user_presets_system"));
        EXPECT(execute(raw.db, "DROP TABLE user_game_defaults"));
        EXPECT(execute(raw.db, "DROP TABLE user_system_defaults"));
        EXPECT(execute(raw.db, "DROP TABLE ad_hoc_configs"));
        EXPECT(execute(raw.db, "DROP TABLE user_presets"));
        EXPECT(execute(raw.db, "INSERT INTO profile_meta (profile_id, display_name, avatar_id) "
                               "VALUES ('profile-id', 'Migrated', 'dog')"));
        EXPECT(execute(raw.db, "INSERT INTO game_prefs (system, record_type, record_path, hidden, "
                               "hidemetadata, collectionsortname, screen, controller, altemulator) "
                               "VALUES ('snes', 'game', 'Game.sfc', 0, 0, NULL, NULL, NULL, "
                               "'lr-snes9x')"));
        EXPECT(execute(raw.db, "PRAGMA user_version = 1"));
        EXPECT(execute(raw.db, "PRAGMA wal_checkpoint(TRUNCATE)"));
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(stepwisePath, SQLITE_OPEN_READONLY, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") ==
               0);
    }

    // A read-only open of the older file reads the v1 tables without migrating it.
    const fs::path v1ReadOnlyPath {directory / "v1-readonly.db"};
    fs::copy_file(stepwisePath, v1ReadOnlyPath);
    const std::string v1ReadOnlyBytes {readFileBytes(v1ReadOnlyPath)};
    {
        ProfileDatabase readOnly {v1ReadOnlyPath.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.schemaVersion() == 1);
        if (readOnly.isResolved())
            EXPECT(text(readOnly.handle(), "SELECT display_name FROM profile_meta") == "Migrated");
    }
    EXPECT(readFileBytes(v1ReadOnlyPath) == v1ReadOnlyBytes);

    {
        ProfileDatabase migrated {stepwisePath.string()};
        EXPECT(migrated.isResolved());
        EXPECT(migrated.error().empty());
        EXPECT(migrated.schemaVersion() == 2);
        if (!migrated.isResolved())
            return;
        EXPECT(integer(migrated.handle(), "PRAGMA user_version") == 2);
        EXPECT(schemaSnapshot(migrated.handle()) == freshSchema);
        EXPECT(text(migrated.handle(), "SELECT display_name FROM profile_meta") == "Migrated");
        EXPECT(text(migrated.handle(), "SELECT altemulator FROM game_prefs WHERE system = 'snes' "
                                       "AND record_path = 'Game.sfc'") == "lr-snes9x");
        EXPECT(integer(migrated.handle(), "SELECT count(*) FROM user_presets") == 0);
        EXPECT(integer(migrated.handle(), "SELECT count(*) FROM user_game_defaults") == 0);
        EXPECT(integer(migrated.handle(), "SELECT count(*) FROM user_system_defaults") == 0);
        EXPECT(integer(migrated.handle(), "SELECT count(*) FROM ad_hoc_configs") == 0);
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
    writeFileBytes(corrupt, std::string(117, 'x'));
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

// The current schema and the revision chains are unit-tested here; the per-profile stores that
// use them are covered by their own unit test suites.
