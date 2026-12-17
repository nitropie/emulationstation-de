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

#include "Log.h"
#include "profiles/ProfileSchema.h"
#include "profiles/ProfileSqlite.h"

#include <sys/stat.h>

#include <cstring>
#include <utility>

namespace
{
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
    : mPath {std::move(dbPath)}
    , mMode {mode}
{
    open();
}

ProfileDatabase::~ProfileDatabase() { close(); }

void ProfileDatabase::open()
{
    int flags {mMode == OpenMode::readWrite ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE :
                                              SQLITE_OPEN_READONLY};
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
            const std::string reason {db != nullptr ? sqlite3_errmsg(db) : "cannot open the file"};
            if (db != nullptr)
                sqlite3_close(db);
            reject("cannot open " + mPath + ": " + reason);
            return;
        }
    }
    else {
        status = sqlite3_open_v2(mPath.c_str(), &db, flags, nullptr);
        if (status != SQLITE_OK) {
            const std::string reason {db != nullptr ? sqlite3_errmsg(db) : "cannot open the file"};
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
               std::to_string(mSchemaVersion) + ")");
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
        // A read-only open never migrates; any valid supported historical version (1 to latest)
        // keeps its stored version and is validated with the shared version-aware validator.
        std::string error;
        if (!ProfileSchema::validateShape(mDb, mSchemaVersion, error)) {
            reject(error);
            return;
        }
        mResolved = true;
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
        reject("cannot switch the WAL journal mode: the database reported \"" + journalMode + "\"");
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
    // A file that is not a SQLite database fails here, before anything is written.
    if (!ProfileSchema::readUserVersion(mDb, version, error)) {
        reject("cannot read the profile database schema version: " +
               (error.empty() ? std::string {sqlite3_errmsg(mDb)} : error));
        return false;
    }
    mSchemaVersion = version;
    return true;
}

bool ProfileDatabase::verifySchemaV1()
{
    std::string error;
    if (!ProfileSchema::validateShape(mDb, 1, error)) {
        reject(error);
        return false;
    }
    return true;
}

bool ProfileDatabase::verifySchema()
{
    std::string error;
    if (!ProfileSchema::validateShape(mDb, kSchemaVersion, error)) {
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

    // Transitional per-version wrapper until the migration runner replaces the create/upgrade
    // methods with the shared plan loop.
    const ProfileSchema::SchemaBatch* batch {ProfileSchema::batchForTarget(1)};
    if (batch == nullptr) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        if (!rollbackError.empty())
            LOG(LogDebug) << "ProfileDatabase::createSchemaV1(): rollback failed: "
                          << rollbackError;
        reject("cannot create the v1 profile database schema: the schema plan has no batch 1");
        return false;
    }
    if (!ProfileSqlite::exec(mDb, batch->sql, error)) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        if (!rollbackError.empty())
            LOG(LogDebug) << "ProfileDatabase::createSchemaV1(): rollback failed: "
                          << rollbackError;
        reject("cannot create the v1 profile database schema: " + error);
        return false;
    }

    const std::string stamp {"PRAGMA user_version = " + std::to_string(batch->targetVersion)};
    if (!ProfileSqlite::exec(mDb, stamp.c_str(), error) || !transaction.commit(error)) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        if (!rollbackError.empty())
            LOG(LogDebug) << "ProfileDatabase::createSchemaV1(): rollback failed: "
                          << rollbackError;
        reject("cannot record the v1 profile database schema version: " + error);
        return false;
    }

    mSchemaVersion = batch->targetVersion;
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

    // Transitional per-version wrapper until the migration runner replaces the create/upgrade
    // methods with the shared plan loop.
    const ProfileSchema::SchemaBatch* batch {ProfileSchema::batchForTarget(2)};
    if (batch == nullptr) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        if (!rollbackError.empty())
            LOG(LogDebug) << "ProfileDatabase::applySchemaV2(): rollback failed: " << rollbackError;
        reject("cannot migrate the profile database to schema 2: the schema plan has no batch 2");
        return false;
    }
    if (!ProfileSqlite::exec(mDb, batch->sql, error)) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        if (!rollbackError.empty())
            LOG(LogDebug) << "ProfileDatabase::applySchemaV2(): rollback failed: " << rollbackError;
        reject("cannot migrate the profile database to schema 2: " + error);
        return false;
    }

    const std::string stamp {"PRAGMA user_version = " + std::to_string(batch->targetVersion)};
    if (!ProfileSqlite::exec(mDb, stamp.c_str(), error) || !transaction.commit(error)) {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        if (!rollbackError.empty())
            LOG(LogDebug) << "ProfileDatabase::applySchemaV2(): rollback failed: " << rollbackError;
        reject("cannot record the profile database schema version 2: " + error);
        return false;
    }

    mSchemaVersion = batch->targetVersion;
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
    const int status {sqlite3_wal_checkpoint_v2(mDb, nullptr, SQLITE_CHECKPOINT_TRUNCATE,
                                                &logFrames, &checkpointedFrames)};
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
