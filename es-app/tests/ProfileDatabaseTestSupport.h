//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileDatabaseTestSupport.h
//
//  Shared fixtures for the tests that build a profile.db: a fixed clock, temporary directories and
//  direct row seeding for the materialized tables. Tests read the result through a separate
//  connection or a reopened ProfileDatabase, never through the object under test.
//

#ifndef ES_APP_TESTS_PROFILE_DATABASE_TEST_SUPPORT_H
#define ES_APP_TESTS_PROFILE_DATABASE_TEST_SUPPORT_H

#include "MetaData.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/RevisionStore.h"

#include <atomic>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN64)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace ProfileDatabaseTestSupport
{
    class FixedClock final : public ProfileState::Clock
    {
    public:
        std::string utcTimestamp() override { return mTimestamp; }

        std::string mTimestamp {"20260101T000000"};
    };

    inline unsigned long currentProcessId()
    {
#if defined(_WIN64)
        return static_cast<unsigned long>(_getpid());
#else
        return static_cast<unsigned long>(::getpid());
#endif
    }

    inline std::filesystem::path uniqueTempDirectoryPath(const std::string& prefix)
    {
        static std::atomic<unsigned int> counter {0};
        return std::filesystem::temp_directory_path() /
               (prefix + "-" + std::to_string(currentProcessId()) + "-" +
                std::to_string(counter.fetch_add(1, std::memory_order_relaxed) + 1));
    }

    // A PID-scoped temporary directory removed when the object leaves scope.
    class TempDirectory
    {
    public:
        explicit TempDirectory(const std::string& prefix)
            : mPath {uniqueTempDirectoryPath(prefix)}
        {
            std::error_code ignored;
            std::filesystem::remove_all(mPath, ignored);
            std::filesystem::create_directories(mPath, ignored);
        }
        ~TempDirectory()
        {
            std::error_code ignored;
            std::filesystem::remove_all(mPath, ignored);
        }
        TempDirectory(const TempDirectory&) = delete;
        TempDirectory& operator=(const TempDirectory&) = delete;

        const std::filesystem::path& path() const { return mPath; }

    private:
        std::filesystem::path mPath;
    };

    inline std::filesystem::path makeTempDirectory(const std::string& prefix)
    {
        const std::filesystem::path path {uniqueTempDirectoryPath(prefix)};
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
        std::filesystem::create_directories(path, ignored);
        return path;
    }

    // The catalog keeps naming profile.json; the database lives next to it.
    inline std::filesystem::path metadataPathFor(const std::filesystem::path& databasePath)
    {
        return databasePath.parent_path() / (databasePath.stem().string() + ".json");
    }

    inline bool execute(sqlite3* db, const std::string& sql)
    {
        return sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    // An independent connection, so a read proves the bytes on disk rather than the store's
    // state. Closing is explicit where a clean reopen is part of the test.
    struct RawDatabase {
        RawDatabase() = default;
        ~RawDatabase()
        {
            if (db != nullptr)
                sqlite3_close(db);
        }
        RawDatabase(const RawDatabase&) = delete;
        RawDatabase& operator=(const RawDatabase&) = delete;

        bool open(const std::filesystem::path& path, int flags)
        {
            close();
            return sqlite3_open_v2(path.string().c_str(), &db, flags, nullptr) == SQLITE_OK;
        }

        int close()
        {
            const int status {db != nullptr ? sqlite3_close(db) : SQLITE_OK};
            db = nullptr;
            return status;
        }

        sqlite3* handle() const { return db; }

        sqlite3* db {nullptr};
    };

    inline bool openRaw(const std::filesystem::path& path, int flags, RawDatabase& handle)
    {
        return handle.open(path, flags);
    }

    inline std::string readFileBytes(const std::filesystem::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        std::ostringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    inline bool writeFileBytes(const std::filesystem::path& path, const std::string& bytes)
    {
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return file.good();
    }

    // Writes bytes that are not a SQLite database.
    inline bool writeCorruptProfileFile(const std::filesystem::path& path)
    {
        return writeFileBytes(path, std::string(117, 'x'));
    }

    inline void removeDatabaseSidecars(const std::filesystem::path& path)
    {
        std::error_code ignored;
        for (const char* suffix : {"-wal", "-shm"})
            std::filesystem::remove(path.string() + suffix, ignored);
    }

    inline bool checkpointAndClose(RawDatabase& handle)
    {
        if (handle.db == nullptr)
            return false;
        const bool checkpointed {execute(handle.db, "PRAGMA wal_checkpoint(TRUNCATE)")};
        const int closeStatus {handle.close()};
        return checkpointed && closeStatus == SQLITE_OK;
    }

    // Checkpoints the WAL and closes the connection, leaving a cleanly stopped database file.
    inline bool closeCleanly(RawDatabase& handle, const std::filesystem::path& path)
    {
        if (!checkpointAndClose(handle))
            return false;
        removeDatabaseSidecars(path);
        return true;
    }

    inline sqlite3_int64 integer(sqlite3* db, const std::string& sql)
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

    inline std::string text(sqlite3* db, const std::string& sql)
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

    inline std::vector<std::string> textColumn(sqlite3* db, const std::string& sql)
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

    // Exact sqlite_master SQL text, ordered by object type and name. Kept formatting-sensitive so
    // fresh, migrated and historical baselines must store identical DDL text.
    inline std::string schemaSnapshot(sqlite3* db)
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

    // Whitespace-collapsed per-object DDL for cross-language parity checks.
    inline std::string normalizedSchemaDdl(sqlite3* db)
    {
        std::string snapshot;
        for (const std::string& row : textColumn(
                 db, "SELECT type || ':' || name || ':' || COALESCE(sql, '') FROM sqlite_master "
                     "WHERE name NOT LIKE 'sqlite_%' ORDER BY type, name")) {
            std::string normalized;
            bool pendingSpace {false};
            for (const unsigned char character : row) {
                if (std::isspace(character)) {
                    pendingSpace = !normalized.empty();
                    continue;
                }
                if (pendingSpace) {
                    normalized.push_back(' ');
                    pendingSpace = false;
                }
                normalized.push_back(static_cast<char>(character));
            }
            snapshot += normalized;
            snapshot.push_back('\n');
        }
        return snapshot;
    }

    // A deterministic rendering of every user table's columns and rows, retaining SQLite value
    // types and lengths so NULL, empty text and numeric values stay distinguishable.
    inline std::string contentSnapshot(sqlite3* db)
    {
        const auto quoteIdentifier = [](const std::string& value) {
            std::string quoted {"\""};
            for (const char character : value) {
                if (character == '"')
                    quoted += "\"\"";
                else
                    quoted.push_back(character);
            }
            quoted.push_back('"');
            return quoted;
        };
        const auto quoteLiteral = [](const std::string& value) {
            std::string quoted {"'"};
            for (const char character : value) {
                if (character == '\'')
                    quoted += "''";
                else
                    quoted.push_back(character);
            }
            quoted.push_back('\'');
            return quoted;
        };

        std::string snapshot;
        const std::vector<std::string> tables {
            textColumn(db, "SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE "
                           "'sqlite_%' ORDER BY name")};
        for (const std::string& table : tables) {
            snapshot += "table:" + table + "\n";
            const std::vector<std::string> columns {
                textColumn(db, "SELECT name FROM pragma_table_info(" + quoteLiteral(table) +
                                   ") ORDER BY cid")};
            for (std::size_t index {0}; index < columns.size(); ++index) {
                if (index != 0)
                    snapshot.push_back('\t');
                snapshot += columns[index];
            }
            snapshot.push_back('\n');
            if (columns.empty())
                continue;

            std::string select {"SELECT "};
            for (std::size_t index {0}; index < columns.size(); ++index) {
                if (index != 0)
                    select += ", ";
                select += quoteIdentifier(columns[index]);
            }
            select += " FROM " + quoteIdentifier(table) + " ORDER BY ";
            for (std::size_t index {0}; index < columns.size(); ++index) {
                if (index != 0)
                    select += ", ";
                select += std::to_string(index + 1);
            }
            sqlite3_stmt* statement {nullptr};
            if (sqlite3_prepare_v2(db, select.c_str(), -1, &statement, nullptr) != SQLITE_OK) {
                snapshot += "!unreadable-table\n";
                continue;
            }
            while (sqlite3_step(statement) == SQLITE_ROW) {
                const int columnCount {sqlite3_column_count(statement)};
                for (int column {0}; column < columnCount; ++column) {
                    if (column != 0)
                        snapshot.push_back('\t');
                    switch (sqlite3_column_type(statement, column)) {
                        case SQLITE_NULL:
                            snapshot += "N";
                            break;
                        case SQLITE_INTEGER:
                            snapshot +=
                                "i" + std::to_string(sqlite3_column_int64(statement, column));
                            break;
                        case SQLITE_FLOAT: {
                            const unsigned char* value {sqlite3_column_text(statement, column)};
                            snapshot += "f";
                            if (value != nullptr)
                                snapshot += reinterpret_cast<const char*>(value);
                            break;
                        }
                        case SQLITE_TEXT: {
                            const unsigned char* value {sqlite3_column_text(statement, column)};
                            const int bytes {sqlite3_column_bytes(statement, column)};
                            snapshot += "t" + std::to_string(bytes) + ":";
                            if (value != nullptr)
                                snapshot.append(reinterpret_cast<const char*>(value),
                                                static_cast<std::size_t>(bytes));
                            break;
                        }
                        case SQLITE_BLOB: {
                            const void* value {sqlite3_column_blob(statement, column)};
                            const int bytes {sqlite3_column_bytes(statement, column)};
                            snapshot += "b" + std::to_string(bytes) + ":";
                            if (value != nullptr)
                                snapshot.append(static_cast<const char*>(value),
                                                static_cast<std::size_t>(bytes));
                            break;
                        }
                    }
                }
                snapshot.push_back('\n');
            }
            sqlite3_finalize(statement);
        }
        return snapshot;
    }

    // The pre-unification v1 schema and v2 launch-preset additions, frozen as an independent
    // historical baseline. These statements intentionally do not read the shared migration plan.
    inline const std::vector<const char*>& historicalV1Statements()
    {
        static const std::vector<const char*> statements {
            R"(CREATE TABLE play_status (
             system        TEXT NOT NULL,
             record_type   TEXT NOT NULL CHECK (record_type IN ('game', 'folder')),
             record_path   TEXT NOT NULL,
             favorite      INTEGER NOT NULL DEFAULT 0 CHECK (favorite IN (0, 1)),
             completed     INTEGER NOT NULL DEFAULT 0 CHECK (completed IN (0, 1)),
             playcount     INTEGER NOT NULL DEFAULT 0 CHECK (playcount >= 0),
             playtime_sec  INTEGER NOT NULL DEFAULT 0 CHECK (playtime_sec >= 0),
             lastplayed    TEXT,
             PRIMARY KEY (system, record_type, record_path)
           ))",
            R"(CREATE TABLE revisions (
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
             parent_rev_id   INTEGER REFERENCES revisions(rev_id) ON DELETE SET NULL,
             restored_from   INTEGER REFERENCES revisions(rev_id) ON DELETE SET NULL,
             created_at      TEXT NOT NULL,
             source          TEXT NOT NULL CHECK (source IN ('seed', 'migration', 'ui',
                                                             'emulator_exit', 'rollback')),
             label           TEXT,
             pinned          INTEGER NOT NULL DEFAULT 0 CHECK (pinned IN (0, 1)),
             summary         TEXT NOT NULL,
             payload_json    TEXT NOT NULL,
             payload_sha256  TEXT NOT NULL
           ))",
            R"(CREATE INDEX idx_revisions_scope ON revisions(scope_type, scope_key, rev_id DESC))",
            R"(CREATE TABLE scope_heads (
             scope_type     TEXT NOT NULL,
             scope_key      TEXT NOT NULL,
             active_rev_id  INTEGER NOT NULL REFERENCES revisions(rev_id),
             PRIMARY KEY (scope_type, scope_key)
           ))",
            R"(CREATE TABLE profile_meta (
             profile_id    TEXT PRIMARY KEY,
             display_name  TEXT NOT NULL,
             avatar_id     TEXT NOT NULL
           ))",
            R"(CREATE TABLE ui_settings (
             key         TEXT PRIMARY KEY,
             value_type  TEXT NOT NULL CHECK (value_type IN ('bool', 'int', 'float', 'string')),
             value_text  TEXT NOT NULL
           ))",
            R"(CREATE TABLE system_prefs (
             system                 TEXT PRIMARY KEY,
             alternative_emulator   TEXT,
             launch_on_other_screen INTEGER NOT NULL DEFAULT 1
                                    CHECK (launch_on_other_screen IN (0, 1))
           ))",
            R"(CREATE TABLE game_prefs (
             system             TEXT NOT NULL,
             record_type        TEXT NOT NULL CHECK (record_type IN ('game', 'folder')),
             record_path        TEXT NOT NULL,
             hidden             INTEGER NOT NULL DEFAULT 0 CHECK (hidden IN (0, 1)),
             hidemetadata       INTEGER NOT NULL DEFAULT 0 CHECK (hidemetadata IN (0, 1)),
             collectionsortname TEXT,
             screen             TEXT,
             controller         TEXT,
             altemulator        TEXT,
             PRIMARY KEY (system, record_type, record_path)
           ))",
            R"(CREATE TABLE custom_collections (
             name TEXT PRIMARY KEY
           ))",
            R"(CREATE TABLE custom_collection_items (
             collection_name TEXT NOT NULL REFERENCES custom_collections(name)
                             ON DELETE CASCADE,
             system          TEXT NOT NULL,
             record_path     TEXT NOT NULL,
             PRIMARY KEY (collection_name, system, record_path)
           ))",
            R"(CREATE TABLE override_blobs (
             sha256   TEXT PRIMARY KEY,
             content  BLOB NOT NULL
           ))",
            R"(CREATE TABLE game_launch_configs (
             system             TEXT NOT NULL,
             record_path        TEXT NOT NULL,
             alt_emulator       TEXT,
             launch_args_json   TEXT,
             env_overrides_json TEXT,
             shader_preset      TEXT,
             controller_profile TEXT,
             PRIMARY KEY (system, record_path)
           ))",
            R"(CREATE TABLE game_launch_files (
             rev_id    INTEGER NOT NULL REFERENCES revisions(rev_id) ON DELETE CASCADE,
             emulator  TEXT NOT NULL,
             rel_path  TEXT NOT NULL,
             sha256    TEXT NOT NULL REFERENCES override_blobs(sha256),
             PRIMARY KEY (rev_id, emulator, rel_path)
           ))",
        };
        return statements;
    }

    inline const std::vector<const char*>& historicalV2Statements()
    {
        static const std::vector<const char*> statements {
            R"(CREATE TABLE user_presets (
             uuid             TEXT PRIMARY KEY,
             name             TEXT NOT NULL,
             system           TEXT NOT NULL,
             launcher_label   TEXT NOT NULL,
             option_set_json  TEXT NOT NULL
           ))",
            R"(CREATE INDEX idx_user_presets_system ON user_presets(system, name))",
            R"(CREATE TABLE user_game_defaults (
             system       TEXT NOT NULL,
             game_key     TEXT NOT NULL,
             preset_uuid  TEXT,
             ad_hoc       INTEGER NOT NULL DEFAULT 0 CHECK (ad_hoc IN (0, 1)),
             PRIMARY KEY (system, game_key),
             CHECK ((ad_hoc = 0 AND preset_uuid IS NOT NULL) OR
                    (ad_hoc = 1 AND preset_uuid IS NULL))
           ))",
            R"(CREATE TABLE user_system_defaults (
             system       TEXT PRIMARY KEY,
             preset_uuid  TEXT NOT NULL
           ))",
            R"(CREATE TABLE ad_hoc_configs (
             system             TEXT NOT NULL,
             game_key           TEXT NOT NULL,
             option_set_json    TEXT NOT NULL,
             source_preset_uuid TEXT NOT NULL,
             PRIMARY KEY (system, game_key)
           ))",
        };
        return statements;
    }

    // Builds a cleanly stopped historical database directly at schemaVersion (1 or 2) from the
    // frozen baseline, without creating a newer schema and downgrading it.
    inline bool createHistoricalDatabase(const std::filesystem::path& path, int schemaVersion)
    {
        if (schemaVersion != 1 && schemaVersion != 2)
            return false;
        std::error_code ignored;
        if (path.has_parent_path())
            std::filesystem::create_directories(path.parent_path(), ignored);
        removeDatabaseSidecars(path);
        RawDatabase raw;
        if (!raw.open(path, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE))
            return false;
        sqlite3* db {raw.handle()};
        bool ok {execute(db, "PRAGMA journal_mode = WAL") &&
                 text(db, "PRAGMA journal_mode") == "wal" &&
                 execute(db, "PRAGMA foreign_keys = ON") && execute(db, "BEGIN IMMEDIATE")};
        if (ok) {
            for (const char* statement : historicalV1Statements()) {
                if (!execute(db, statement)) {
                    ok = false;
                    break;
                }
            }
        }
        if (ok && schemaVersion >= 2) {
            for (const char* statement : historicalV2Statements()) {
                if (!execute(db, statement)) {
                    ok = false;
                    break;
                }
            }
        }
        if (ok)
            ok = execute(db, "PRAGMA user_version = " + std::to_string(schemaVersion));
        if (ok)
            ok = execute(db, "COMMIT");
        else
            execute(db, "ROLLBACK");
        if (ok)
            ok = execute(db, "PRAGMA wal_checkpoint(TRUNCATE)");
        const int closeStatus {raw.close()};
        removeDatabaseSidecars(path);
        return ok && closeStatus == SQLITE_OK;
    }

    inline bool createHistoricalV1(const std::filesystem::path& path)
    {
        return createHistoricalDatabase(path, 1);
    }

    inline bool createHistoricalV2(const std::filesystem::path& path)
    {
        return createHistoricalDatabase(path, 2);
    }

    // Known v1 rows spanning every v1 table and its references.
    inline bool seedHistoricalV1Rows(sqlite3* db)
    {
        static const char* const statements[] {
            "INSERT INTO profile_meta (profile_id, display_name, avatar_id) "
            "VALUES ('profile-id', 'Historical', 'fox')",
            "INSERT INTO ui_settings (key, value_type, value_text) "
            "VALUES ('theme', 'string', 'dark')",
            "INSERT INTO system_prefs (system, alternative_emulator, launch_on_other_screen) "
            "VALUES ('snes', 'lr-snes9x', 0)",
            "INSERT INTO game_prefs (system, record_type, record_path, hidden, hidemetadata, "
            "collectionsortname, screen, controller, altemulator) "
            "VALUES ('snes', 'game', 'Game.sfc', 1, 0, 'sort', 'snes', 'pad', 'alt-emu')",
            "INSERT INTO play_status (system, record_type, record_path, favorite, completed, "
            "playcount, playtime_sec, lastplayed) "
            "VALUES ('snes', 'game', 'Game.sfc', 1, 1, 7, 1800, '20240102T030405')",
            "INSERT INTO revisions (rev_id, scope_type, scope_key, parent_rev_id, restored_from, "
            "created_at, source, label, pinned, summary, payload_json, payload_sha256) "
            "VALUES (1, 'profile_meta', '', NULL, NULL, '2024-01-02T03:04:05Z', 'seed', NULL, 0, "
            "'seed metadata', '{\"display_name\":\"Historical\"}', 'hash-meta')",
            "INSERT INTO revisions (rev_id, scope_type, scope_key, parent_rev_id, restored_from, "
            "created_at, source, label, pinned, summary, payload_json, payload_sha256) "
            "VALUES (2, 'ui_settings', '', 1, NULL, '2024-01-02T03:04:06Z', 'ui', 'theme', 1, "
            "'set theme', 'dark', 'hash-ui')",
            "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) "
            "VALUES ('profile_meta', '', 1)",
            "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) "
            "VALUES ('ui_settings', '', 2)",
            "INSERT INTO custom_collections (name) VALUES ('Favorites')",
            "INSERT INTO custom_collection_items (collection_name, system, record_path) "
            "VALUES ('Favorites', 'snes', 'Game.sfc')",
            "INSERT INTO override_blobs (sha256, content) VALUES ('blob-sha', X'010203')",
            "INSERT INTO game_launch_configs (system, record_path, alt_emulator, "
            "launch_args_json, env_overrides_json, shader_preset, controller_profile) "
            "VALUES ('snes', 'Game.sfc', 'lr-snes9x', '[\"--fullscreen\"]', '{\"A\":\"B\"}', "
            "'crt', 'pad')",
            "INSERT INTO game_launch_files (rev_id, emulator, rel_path, sha256) "
            "VALUES (1, 'lr-snes9x', 'saves/game.sav', 'blob-sha')",
        };
        for (const char* statement : statements) {
            if (!execute(db, statement))
                return false;
        }
        return true;
    }

    // Known v2 rows spanning the four launch-preset tables.
    inline bool seedHistoricalV2Rows(sqlite3* db)
    {
        static const char* const statements[] {
            "INSERT INTO user_presets (uuid, name, system, launcher_label, option_set_json) "
            "VALUES ('preset-1', 'Default', 'snes', 'RetroArch', '{\"a\":1}')",
            "INSERT INTO user_game_defaults (system, game_key, preset_uuid, ad_hoc) "
            "VALUES ('snes', 'Game.sfc', 'preset-1', 0)",
            "INSERT INTO user_system_defaults (system, preset_uuid) VALUES ('snes', 'preset-1')",
            "INSERT INTO ad_hoc_configs (system, game_key, option_set_json, "
            "source_preset_uuid) VALUES ('snes', 'Other.sfc', '{\"b\":2}', 'preset-1')",
        };
        for (const char* statement : statements) {
            if (!execute(db, statement))
                return false;
        }
        return true;
    }

    // Creates the v1 database at `path` (when absent) and seeds the profile_meta row. Profile
    // mode itself never seeds: a missing row stays unresolved, so a fixture has to insert it.
    // The values are plain fixture text.
    inline bool seedProfileMetadata(const std::filesystem::path& path,
                                    const std::string& profileId,
                                    const std::string& displayName = "David",
                                    const std::string& avatarId = "fox")
    {
        ProfileDatabase database {path.string()};
        if (!database.isResolved())
            return false;

        const char* sql {
            "INSERT INTO profile_meta (profile_id, display_name, avatar_id) VALUES (?, ?, ?) "
            "ON CONFLICT(profile_id) DO UPDATE SET display_name = excluded.display_name, "
            "avatar_id = excluded.avatar_id"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(database.handle(), sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, profileId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, displayName.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 3, avatarId.c_str(), -1, SQLITE_TRANSIENT);
        const bool ok {sqlite3_step(statement) == SQLITE_DONE};
        sqlite3_finalize(statement);
        return ok;
    }

    inline bool insertPlayStatus(sqlite3* db,
                                 const std::string& system,
                                 const char* recordType,
                                 const std::string& recordPath,
                                 int favorite,
                                 int completed,
                                 long long playcount,
                                 long long playtimeSec,
                                 const std::string& lastplayed)
    {
        const char* sql {
            "INSERT INTO play_status (system, record_type, record_path, favorite, completed, "
            "playcount, playtime_sec, lastplayed) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
            "favorite = excluded.favorite, completed = excluded.completed, "
            "playcount = excluded.playcount, playtime_sec = excluded.playtime_sec, "
            "lastplayed = excluded.lastplayed"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, system.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, recordType, -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 3, recordPath.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 4, favorite);
        sqlite3_bind_int(statement, 5, completed);
        sqlite3_bind_int64(statement, 6, playcount);
        sqlite3_bind_int64(statement, 7, playtimeSec);
        if (lastplayed.empty())
            sqlite3_bind_null(statement, 8);
        else
            sqlite3_bind_text(statement, 8, lastplayed.c_str(), -1, SQLITE_TRANSIENT);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    inline bool insertGamePrefs(sqlite3* db,
                                const std::string& system,
                                const char* recordType,
                                const std::string& recordPath,
                                int hidden,
                                int hidemetadata,
                                const std::string& collectionsortname,
                                const std::string& screen,
                                const std::string& controller,
                                const std::string& altemulator)
    {
        const char* sql {
            "INSERT INTO game_prefs (system, record_type, record_path, hidden, hidemetadata, "
            "collectionsortname, screen, controller, altemulator) VALUES (?, ?, ?, ?, ?, ?, ?, ?, "
            "?) "
            "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
            "hidden = excluded.hidden, hidemetadata = excluded.hidemetadata, "
            "collectionsortname = excluded.collectionsortname, screen = excluded.screen, "
            "controller = excluded.controller, altemulator = excluded.altemulator"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, system.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, recordType, -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 3, recordPath.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 4, hidden);
        sqlite3_bind_int(statement, 5, hidemetadata);
        auto nullable = [&](int index, const std::string& value) {
            if (value.empty()) {
                sqlite3_bind_null(statement, index);
                return;
            }
            sqlite3_bind_text(statement, index, value.c_str(), -1, SQLITE_TRANSIENT);
        };
        nullable(6, collectionsortname);
        nullable(7, screen);
        nullable(8, controller);
        nullable(9, altemulator);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    inline bool insertSystemPrefs(sqlite3* db,
                                  const std::string& system,
                                  const std::string& alternativeEmulator,
                                  int launchOnOtherScreen)
    {
        const char* sql {
            "INSERT INTO system_prefs (system, alternative_emulator, launch_on_other_screen) "
            "VALUES (?, ?, ?) ON CONFLICT(system) DO UPDATE SET "
            "alternative_emulator = excluded.alternative_emulator, "
            "launch_on_other_screen = excluded.launch_on_other_screen"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, system.c_str(), -1, SQLITE_TRANSIENT);
        if (alternativeEmulator.empty())
            sqlite3_bind_null(statement, 2);
        else
            sqlite3_bind_text(statement, 2, alternativeEmulator.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 3, launchOnOtherScreen);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    // A MetaDataList for one record type with the given personal values applied.
    inline void applyPlayStatus(MetaDataList& record,
                                const std::string& favorite = "false",
                                const std::string& completed = "false",
                                const std::string& playcount = "0",
                                const std::string& playtime = "0",
                                const std::string& lastplayed = "0")
    {
        record.set("favorite", favorite);
        record.set("completed", completed);
        record.set("playcount", playcount);
        record.set("playtime", playtime);
        record.set("lastplayed", lastplayed);
    }

    inline void applyPrefs(MetaDataList& record,
                           const std::string& hidden = "false",
                           const std::string& hidemetadata = "false",
                           const std::string& collectionsortname = "",
                           const std::string& screen = "",
                           const std::string& controller = "",
                           const std::string& altemulator = "")
    {
        record.set("hidden", hidden);
        record.set("hidemetadata", hidemetadata);
        record.set("collectionsortname", collectionsortname);
        record.set("screen", screen);
        record.set("controller", controller);
        record.set("altemulator", altemulator);
    }
} // namespace ProfileDatabaseTestSupport

#endif // ES_APP_TESTS_PROFILE_DATABASE_TEST_SUPPORT_H
