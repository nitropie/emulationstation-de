//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileDatabase.cpp
//
//  Opens the profile database, applies the connection settings and creates the v1 schema. The
//  version is read before the journal mode is switched: changing the journal mode writes the
//  database header, and a rejected file must stay byte-identical on disk.
//

#include "profiles/ProfileDatabase.h"

#include "profiles/ProfileSqlite.h"

#include <sys/stat.h>

#include <cstddef>
#include <cstring>
#include <utility>

namespace
{
    // The v1 schema, design section 4. parent_rev_id and restored_from are ON DELETE SET NULL so
    // that retention can prune the oldest unpinned revision of a chain under foreign_keys=ON
    // without cascading into the revisions that reference it.
    const char* const kSchemaV1[] {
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

    const char* const kSchemaV1Tables[] {
        "play_status",       "revisions",         "scope_heads",        "profile_meta",
        "ui_settings",       "system_prefs",      "game_prefs",         "custom_collections",
        "custom_collection_items", "override_blobs", "game_launch_configs", "game_launch_files",
    };

    const char* const kSchemaV1Indexes[] {"idx_revisions_scope"};

    // The v2 launch-preset store: user presets, per-game defaults (a preset or an ad-hoc
    // configuration), system defaults and per-game ad-hoc configurations. The option-set JSON is
    // opaque text; nothing in the schema or the store parses or rewrites it. The preset UUIDs may
    // name either a user preset or a device preset (device presets live in the device config and
    // are not rows in this database), so these columns intentionally carry no foreign key.
    const char* const kSchemaV2[] {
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

    const char* const kSchemaV2Tables[] {
        "user_presets",
        "user_game_defaults",
        "user_system_defaults",
        "ad_hoc_configs",
    };

    const char* const kSchemaV2Indexes[] {"idx_user_presets_system"};

    // True when an object of `type` ("table" or "index") with that exact name exists.
    bool objectExists(sqlite3* db,
                      const char* type,
                      const char* name,
                      bool& exists,
                      std::string& error)
    {
        exists = false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(db, "SELECT 1 FROM sqlite_master WHERE type = ? AND name = ?",
                               error))
            return false;
        if (!statement.bindText(1, type, error) || !statement.bindText(2, name, error))
            return false;
        const int status {statement.step(error)};
        if (status == SQLITE_ROW)
            exists = true;
        return status == SQLITE_ROW || status == SQLITE_DONE;
    }

    bool fileExists(const std::string& path)
    {
        struct stat status;
        return ::stat(path.c_str(), &status) == 0;
    }

    // True when the file has no WAL side file, or an empty one. The main database file is then
    // complete on its own.
    bool walIsEmptyOrAbsent(const std::string& dbPath)
    {
        struct stat status;
        if (::stat((dbPath + "-wal").c_str(), &status) != 0)
            return true;
        return status.st_size == 0;
    }

    // A read-only snapshot URI for a database whose main file is complete. SQLite skips the
    // shared-memory index, and writes are still rejected because the connection is read-only.
    std::string immutableUri(const std::string& path)
    {
        std::string uri {"file:"};
        for (char character : path) {
            if (character == '%')
                uri += "%25";
            else if (character == '?')
                uri += "%3F";
            else if (character == '#')
                uri += "%23";
            else
                uri.push_back(character);
        }
        uri += "?immutable=1";
        return uri;
    }
} // namespace

ProfileDatabase::ProfileDatabase(std::string dbPath, OpenMode mode)
    : mPath {std::move(dbPath)}, mMode {mode}
{
    open();
}

ProfileDatabase::~ProfileDatabase()
{
    close();
}

void ProfileDatabase::open()
{
    int flags {mMode == OpenMode::readWrite ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE
                                            : SQLITE_OPEN_READONLY};
    // Never follow a symlink planted in place of the profile's database.
    flags |= SQLITE_OPEN_NOFOLLOW;

    sqlite3* db {nullptr};
    int status {SQLITE_OK};
    if (mMode == OpenMode::readOnly) {
        // A cleanly stopped WAL database has no -wal side file, or an empty one, and a read-only
        // connection cannot create the shared-memory index a normal WAL open needs. The main file
        // is complete in that state, so it is read as an immutable snapshot; a write is still
        // rejected. A database with a non-empty WAL is opened normally so its frames are not
        // ignored.
        bool snapshot {false};
        if (fileExists(mPath) && walIsEmptyOrAbsent(mPath))
            snapshot = true;

        if (snapshot) {
            const std::string uri {immutableUri(mPath)};
            status = sqlite3_open_v2(uri.c_str(), &db,
                                     SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOFOLLOW,
                                     nullptr);
        }
        else {
            status = sqlite3_open_v2(mPath.c_str(), &db, flags, nullptr);
        }

        if (status != SQLITE_OK) {
            const std::string reason {db != nullptr ? sqlite3_errmsg(db)
                                                    : "cannot open the file"};
            if (db != nullptr)
                sqlite3_close(db);
            reject("cannot open " + mPath + ": " + reason);
            return;
        }
    }
    else {
        status = sqlite3_open_v2(mPath.c_str(), &db, flags, nullptr);
        if (status != SQLITE_OK) {
            const std::string reason {db != nullptr ? sqlite3_errmsg(db)
                                                    : "cannot open the file"};
            if (db != nullptr)
                sqlite3_close(db);
            reject("cannot open " + mPath + ": " + reason);
            return;
        }
    }
    mDb = db;

    if (!configureConnection())
        return;
    if (!readSchemaVersion())
        return;

    if (mSchemaVersion > kSchemaVersion) {
        reject("the profile database was written by a newer frontend (schema " +
               std::to_string(mSchemaVersion) + ")" );
        return;
    }
    if (mSchemaVersion < 0) {
        reject("the profile database has an invalid schema version " +
               std::to_string(mSchemaVersion));
        return;
    }

    if (mSchemaVersion == 0) {
        if (mMode == OpenMode::readOnly) {
            reject("the profile database is not initialized");
            return;
        }
        if (!createSchemaV1())
            return;
        if (!migrateSchema())
            return;
        if (!verifySchema())
            return;
        if (!configureJournal())
            return;
        mResolved = true;
        return;
    }

    if (mSchemaVersion == kSchemaVersion) {
        if (!verifySchema())
            return;
        // A read-only connection never changes the journal mode (which rewrites the database
        // header); only a read-write open activates and verifies WAL.
        if (mMode == OpenMode::readWrite && !configureJournal())
            return;
        mResolved = true;
        return;
    }

    if (mMode == OpenMode::readOnly) {
        if (mSchemaVersion == 1) {
            if (!verifySchemaV1())
                return;
            mResolved = true;
            return;
        }
        reject("the profile database has unsupported schema version " +
               std::to_string(mSchemaVersion));
        return;
    }

    if (mSchemaVersion == 1) {
        if (!verifySchemaV1())
            return;
    }
    else {
        reject("the profile database has unsupported schema version " +
               std::to_string(mSchemaVersion));
        return;
    }

    if (!migrateSchema())
        return;
    if (!verifySchema())
        return;
    if (!configureJournal())
        return;

    mResolved = true;
}

bool ProfileDatabase::configureConnection()
{
    std::string error;
    // The per-connection settings do not touch the file.
    if (!ProfileSqlite::exec(mDb, "PRAGMA foreign_keys = ON", error)) {
        reject("cannot enable foreign keys: " + error);
        return false;
    }
    if (!ProfileSqlite::exec(mDb, "PRAGMA busy_timeout = 5000", error)) {
        reject("cannot set the busy timeout: " + error);
        return false;
    }
    return true;
}

bool ProfileDatabase::configureJournal()
{
    std::string error;
    // Only a resolved read-write file is switched to WAL, which rewrites the database header.
    std::string journalMode;
    bool readMode {false};
    {
        ProfileSqlite::Statement mode;
        if (!mode.prepare(mDb, "PRAGMA journal_mode = WAL", error)) {
            reject("cannot switch the WAL journal mode: " + error);
            return false;
        }
        const int modeStatus {mode.step(error)};
        if (modeStatus == SQLITE_ROW) {
            journalMode = mode.columnText(0);
            readMode = true;
        }
    }
    if (!readMode) {
        reject("cannot switch the WAL journal mode: " +
               (error.empty() ? std::string {"no journal mode returned"} : error));
        return false;
    }
    const auto equalsIgnoreCase = [](const std::string& left, const char* right) {
        const std::size_t length {std::strlen(right)};
        if (left.size() != length)
            return false;
        for (std::size_t index {0}; index < length; ++index) {
            const char leftChar {left[index] >= 'A' && left[index] <= 'Z' ?
                                     static_cast<char>(left[index] - 'A' + 'a') :
                                     left[index]};
            if (leftChar != right[index])
                return false;
        }
        return true;
    };
    if (!equalsIgnoreCase(journalMode, "wal")) {
        reject("cannot switch the WAL journal mode: the database reported \"" + journalMode +
               "\"");
        return false;
    }
    if (!ProfileSqlite::exec(mDb, "PRAGMA synchronous = FULL", error)) {
        reject("cannot set the synchronous mode: " + error);
        return false;
    }
    return true;
}

bool ProfileDatabase::readSchemaVersion()
{
    std::string error;
    int version {-1};
    bool read {false};
    {
        ProfileSqlite::Statement statement;
        if (!statement.prepare(mDb, "PRAGMA user_version", error)) {
            // A file that is not a SQLite database fails here, before anything is written.
            reject("cannot read the profile database schema version: " + error);
            return false;
        }
        const int status {statement.step(error)};
        if (status == SQLITE_ROW) {
            version = statement.columnInt(0);
            read = true;
        }
    }
    if (!read) {
        reject("cannot read the profile database schema version: " +
               (error.empty() ? std::string {sqlite3_errmsg(mDb)} : error));
        return false;
    }
    mSchemaVersion = version;
    return true;
}

namespace
{
    bool verifyObjects(sqlite3* db,
                       const char* type,
                       const char* const* names,
                       const std::size_t count,
                       const char* label,
                       std::string& error)
    {
        for (std::size_t index {0}; index < count; ++index) {
            bool exists {false};
            std::string inspectError;
            if (!objectExists(db, type, names[index], exists, inspectError)) {
                error = "cannot inspect the profile database schema: " + inspectError;
                return false;
            }
            if (!exists) {
                error = std::string {"the "} + label + " profile database is missing the " + type +
                        " " + names[index];
                return false;
            }
        }
        return true;
    }
} // namespace

bool ProfileDatabase::verifySchemaV1()
{
    std::string error;
    if (!verifyObjects(mDb, "table", kSchemaV1Tables,
                       sizeof(kSchemaV1Tables) / sizeof(kSchemaV1Tables[0]), "v1", error) ||
        !verifyObjects(mDb, "index", kSchemaV1Indexes,
                       sizeof(kSchemaV1Indexes) / sizeof(kSchemaV1Indexes[0]), "v1", error)) {
        reject(error);
        return false;
    }
    return true;
}

bool ProfileDatabase::verifySchema()
{
    std::string error;
    if (!verifyObjects(mDb, "table", kSchemaV1Tables,
                       sizeof(kSchemaV1Tables) / sizeof(kSchemaV1Tables[0]), "current", error) ||
        !verifyObjects(mDb, "table", kSchemaV2Tables,
                       sizeof(kSchemaV2Tables) / sizeof(kSchemaV2Tables[0]), "current", error) ||
        !verifyObjects(mDb, "index", kSchemaV1Indexes,
                       sizeof(kSchemaV1Indexes) / sizeof(kSchemaV1Indexes[0]), "current", error) ||
        !verifyObjects(mDb, "index", kSchemaV2Indexes,
                       sizeof(kSchemaV2Indexes) / sizeof(kSchemaV2Indexes[0]), "current", error)) {
        reject(error);
        return false;
    }
    return true;
}

bool ProfileDatabase::createSchemaV1()
{
    std::string error;
    ProfileSqlite::Transaction transaction {mDb};
    if (!transaction.begin(error)) {
        reject("cannot start the schema transaction: " + error);
        return false;
    }

    for (const char* statement : kSchemaV1) {
        if (!ProfileSqlite::exec(mDb, statement, error)) {
            std::string rollbackError;
            transaction.rollback(rollbackError);
            reject("cannot create the v1 profile database schema: " + error);
            return false;
        }
    }

    if (!ProfileSqlite::exec(mDb, "PRAGMA user_version = 1", error) ||
        !transaction.commit(error)) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        reject("cannot record the v1 profile database schema version: " + error);
        return false;
    }

    mSchemaVersion = 1;
    return true;
}

bool ProfileDatabase::migrateSchema()
{
    while (mSchemaVersion < kSchemaVersion) {
        switch (mSchemaVersion) {
            case 1:
                if (!applySchemaV2())
                    return false;
                break;
            default:
                reject("the profile database has no migration from schema " +
                       std::to_string(mSchemaVersion));
                return false;
        }
    }
    return true;
}

bool ProfileDatabase::applySchemaV2()
{
    std::string error;
    ProfileSqlite::Transaction transaction {mDb};
    if (!transaction.begin(error)) {
        reject("cannot start the schema migration transaction: " + error);
        return false;
    }

    for (const char* statement : kSchemaV2) {
        if (!ProfileSqlite::exec(mDb, statement, error)) {
            std::string rollbackError;
            transaction.rollback(rollbackError);
            reject("cannot migrate the profile database to schema 2: " + error);
            return false;
        }
    }

    if (!ProfileSqlite::exec(mDb, "PRAGMA user_version = 2", error) ||
        !transaction.commit(error)) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        reject("cannot record the profile database schema version 2: " + error);
        return false;
    }

    mSchemaVersion = 2;
    return true;
}

bool ProfileDatabase::checkpointTruncate(std::string& error)
{
    if (!mResolved || mDb == nullptr) {
        error = "the profile database is not open";
        return false;
    }

    int logFrames {0};
    int checkpointedFrames {0};
    const int status {sqlite3_wal_checkpoint_v2(
        mDb, nullptr, SQLITE_CHECKPOINT_TRUNCATE, &logFrames, &checkpointedFrames)};
    if (status != SQLITE_OK) {
        error = "cannot checkpoint the profile database: " + std::string {sqlite3_errmsg(mDb)};
        return false;
    }
    return true;
}

void ProfileDatabase::close()
{
    if (mDb != nullptr) {
        sqlite3_close(mDb);
        mDb = nullptr;
    }
}

void ProfileDatabase::reject(const std::string& reason)
{
    mError = reason;
    mLoadErrors.push_back(reason);
    mResolved = false;
    close();
}
