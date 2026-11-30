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

#include <sys/stat.h>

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

    bool execSql(sqlite3* db, const char* sql, std::string& error)
    {
        char* message {nullptr};
        const int status {sqlite3_exec(db, sql, nullptr, nullptr, &message)};
        if (status == SQLITE_OK)
            return true;

        error = message != nullptr ? message : sqlite3_errmsg(db);
        if (message != nullptr)
            sqlite3_free(message);
        return false;
    }

    // True when an object of `type` ("table" or "index") with that exact name exists.
    bool objectExists(sqlite3* db, const char* type, const char* name, bool& exists)
    {
        exists = false;
        sqlite3_stmt* statement {nullptr};
        const char* sql {"SELECT 1 FROM sqlite_master WHERE type = ? AND name = ?"};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;

        bool ok {true};
        sqlite3_bind_text(statement, 1, type, -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 2, name, -1, SQLITE_STATIC);
        const int status {sqlite3_step(statement)};
        if (status == SQLITE_ROW)
            exists = true;
        else if (status != SQLITE_DONE)
            ok = false;

        sqlite3_finalize(statement);
        return ok;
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
        if (!configureJournal())
            return;
        if (!createSchemaV1())
            return;
    }
    else {
        if (!verifySchemaV1())
            return;
        if (!configureJournal())
            return;
    }

    mResolved = true;
}

bool ProfileDatabase::configureConnection()
{
    std::string error;
    // The per-connection settings do not touch the file.
    if (!execSql(mDb, "PRAGMA foreign_keys = ON", error)) {
        reject("cannot enable foreign keys: " + error);
        return false;
    }
    if (!execSql(mDb, "PRAGMA busy_timeout = 5000", error)) {
        reject("cannot set the busy timeout: " + error);
        return false;
    }
    return true;
}

bool ProfileDatabase::configureJournal()
{
    std::string error;
    // Only a resolved file is switched to WAL, which rewrites the database header.
    if (!execSql(mDb, "PRAGMA journal_mode = WAL", error)) {
        reject("cannot switch the WAL journal mode: " + error);
        return false;
    }
    if (!execSql(mDb, "PRAGMA synchronous = FULL", error)) {
        reject("cannot set the synchronous mode: " + error);
        return false;
    }
    return true;
}

bool ProfileDatabase::readSchemaVersion()
{
    sqlite3_stmt* statement {nullptr};
    if (sqlite3_prepare_v2(mDb, "PRAGMA user_version", -1, &statement, nullptr) != SQLITE_OK) {
        // A file that is not a SQLite database fails here, before anything is written.
        reject("cannot read the profile database schema version: " +
               std::string {sqlite3_errmsg(mDb)});
        return false;
    }

    const int status {sqlite3_step(statement)};
    if (status == SQLITE_ROW)
        mSchemaVersion = sqlite3_column_int(statement, 0);
    sqlite3_finalize(statement);

    if (status != SQLITE_ROW) {
        reject("cannot read the profile database schema version: " +
               std::string {sqlite3_errmsg(mDb)});
        return false;
    }
    return true;
}

bool ProfileDatabase::verifySchemaV1()
{
    for (const char* table : kSchemaV1Tables) {
        bool exists {false};
        if (!objectExists(mDb, "table", table, exists)) {
            reject("cannot inspect the profile database schema: " +
                   std::string {sqlite3_errmsg(mDb)});
            return false;
        }
        if (!exists) {
            reject("the v1 profile database is missing the table " + std::string {table});
            return false;
        }
    }

    for (const char* index : kSchemaV1Indexes) {
        bool exists {false};
        if (!objectExists(mDb, "index", index, exists)) {
            reject("cannot inspect the profile database schema: " +
                   std::string {sqlite3_errmsg(mDb)});
            return false;
        }
        if (!exists) {
            reject("the v1 profile database is missing the index " + std::string {index});
            return false;
        }
    }
    return true;
}

bool ProfileDatabase::createSchemaV1()
{
    std::string error;
    if (!execSql(mDb, "BEGIN IMMEDIATE", error)) {
        reject("cannot start the schema transaction: " + error);
        return false;
    }

    for (const char* statement : kSchemaV1) {
        if (!execSql(mDb, statement, error)) {
            execSql(mDb, "ROLLBACK", error);
            reject("cannot create the v1 profile database schema: " + error);
            return false;
        }
    }

    if (!execSql(mDb, "PRAGMA user_version = 1", error) || !execSql(mDb, "COMMIT", error)) {
        execSql(mDb, "ROLLBACK", error);
        reject("cannot record the v1 profile database schema version: " + error);
        return false;
    }

    mSchemaVersion = kSchemaVersion;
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
