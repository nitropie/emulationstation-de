//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileDatabase.cpp
//
//  Opens the profile database, validates the stored version and shape before any persistent
//  change, snapshots a valid writable older file, runs the shared transactional migration plan
//  and only then configures WAL with synchronous=FULL. Refused connections disable close-time
//  checkpoints while unresolved so pending WAL frames stay untouched.
//

#include "profiles/ProfileDatabase.h"

#include "Log.h"
#include "profiles/ProfileSchema.h"
#include "profiles/ProfileSnapshot.h"
#include "profiles/ProfileSqlite.h"

#include <sys/stat.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <utility>

namespace
{
    bool fileExists(const std::string& path)
    {
        struct stat status;
        return ::stat(path.c_str(), &status) == 0;
    }

    bool fileMissingOrEmpty(const std::string& path)
    {
        struct stat status {};
        if (::stat(path.c_str(), &status) == 0)
            return S_ISREG(status.st_mode) && status.st_size == 0;
        return errno == ENOENT;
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

    bool readDataVersionValue(sqlite3* db, int& dataVersion, std::string& error)
    {
        error.clear();
        ProfileSqlite::Statement statement;
        if (!statement.prepare(db, "PRAGMA data_version", error))
            return false;
        const int status {statement.step(error)};
        if (status != SQLITE_ROW) {
            if (error.empty())
                error = "no data_version was returned";
            return false;
        }
        dataVersion = statement.columnInt(0);
        return true;
    }

    void rollbackTransaction(ProfileSqlite::Transaction& transaction, const char* method)
    {
        std::string rollbackError;
        transaction.rollback(rollbackError);
        if (!rollbackError.empty())
            LOG(LogDebug) << method << "(): rollback failed: " << rollbackError;
    }
} // namespace

ProfileDatabase::ProfileDatabase(std::string dbPath, OpenMode mode)
    : mPath {std::move(dbPath)}
    , mMode {mode}
{
    open();
}

#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
ProfileDatabase::ProfileDatabase(std::string dbPath,
                                 OpenMode mode,
                                 const ProfileDatabaseTestHooks* hooks)
    : mPath {std::move(dbPath)}
    , mMode {mode}
    , mTestHooks {hooks}
{
    open();
}
#endif

ProfileDatabase::~ProfileDatabase() { close(); }

void ProfileDatabase::open()
{
    const bool freshMissingOrEmpty {mMode == OpenMode::readWrite ? fileMissingOrEmpty(mPath) :
                                                                   false};
    if (mMode == OpenMode::readWrite) {
        mHadWalSidecarBeforeOpen = fileExists(mPath + "-wal");
        if (mHadWalSidecarBeforeOpen) {
            struct stat status {};
            mHadPendingWalBeforeOpen =
                ::stat((mPath + "-wal").c_str(), &status) == 0 && status.st_size > 0;
        }
        mHadShmSidecarBeforeOpen = fileExists(mPath + "-shm");
        mHadJournalSidecarBeforeOpen = fileExists(mPath + "-journal");
    }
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

    if (!setNoCheckpointOnClose(true))
        return;
    if (!configureConnection())
        return;
    if (!readSchemaVersion())
        return;

    if (mSchemaVersion < 0) {
        reject("the profile database has an invalid schema version " +
               std::to_string(mSchemaVersion));
        return;
    }
    if (mSchemaVersion > kSchemaVersion) {
        reject("the profile database was written by a newer frontend (schema " +
               std::to_string(mSchemaVersion) + ")");
        return;
    }

    if (mSchemaVersion == 0) {
        if (mMode == OpenMode::readOnly) {
            reject("the profile database is not initialized");
            return;
        }
        if (!validateFreshDatabase(freshMissingOrEmpty))
            return;
        std::string error;
        if (!readDataVersionValue(mDb, mExpectedDataVersion, error)) {
            reject("cannot read the profile database data version: " + error);
            return;
        }
        if (!migrateSchema())
            return;
        if (!configureJournal())
            return;
        resolve();
        return;
    }

    if (!validateSchemaShape())
        return;

    if (mMode == OpenMode::readOnly) {
        resolve();
        return;
    }

    if (mSchemaVersion < kSchemaVersion) {
        std::string error;
        if (!readDataVersionValue(mDb, mExpectedDataVersion, error)) {
            reject("cannot read the profile database data version: " + error);
            return;
        }
        if (!takePreUpgradeSnapshot())
            return;
        if (!migrateSchema())
            return;
    }

    if (!configureJournal())
        return;
    resolve();
}

bool ProfileDatabase::setNoCheckpointOnClose(const bool enabled)
{
    const int status {
        sqlite3_db_config(mDb, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, enabled ? 1 : 0, nullptr)};
    if (status != SQLITE_OK) {
        reject("cannot configure the profile database close behaviour: SQLite returned " +
               std::to_string(status));
        return false;
    }
    return true;
}

bool ProfileDatabase::resolve()
{
    if (!setNoCheckpointOnClose(false))
        return false;
    mResolved = true;
    return true;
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
    std::string modeStatement {"PRAGMA journal_mode = WAL"};
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    if (testHooks() != nullptr && testHooks()->journalStatement) {
        const std::string replacement {testHooks()->journalStatement(modeStatement.c_str())};
        if (!replacement.empty())
            modeStatement = replacement;
    }
#endif
    std::string journalMode;
    bool readMode {false};
    {
        ProfileSqlite::Statement mode;
        if (!mode.prepare(mDb, modeStatement.c_str(), error)) {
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

    std::string syncStatement {"PRAGMA synchronous = FULL"};
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    if (testHooks() != nullptr && testHooks()->journalStatement) {
        const std::string replacement {testHooks()->journalStatement(syncStatement.c_str())};
        if (!replacement.empty())
            syncStatement = replacement;
    }
#endif
    error.clear();
    if (!ProfileSqlite::exec(mDb, syncStatement.c_str(), error)) {
        reject("cannot set the synchronous mode: " + error);
        return false;
    }
    int syncMode {-1};
    {
        ProfileSqlite::Statement synchronous;
        error.clear();
        if (!synchronous.prepare(mDb, "PRAGMA synchronous", error) ||
            synchronous.step(error) != SQLITE_ROW) {
            reject("cannot verify the synchronous mode: " +
                   (error.empty() ? std::string {"no synchronous mode returned"} : error));
            return false;
        }
        syncMode = synchronous.columnInt(0);
    }
    if (syncMode != 2) {
        reject("cannot verify the synchronous mode: expected FULL (2), got " +
               std::to_string(syncMode));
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

bool ProfileDatabase::validateSchemaShape()
{
    std::string error;
    if (!ProfileSchema::validateShape(mDb, mSchemaVersion, error)) {
        reject(error);
        return false;
    }
    for (int version {mSchemaVersion + 1}; version <= kSchemaVersion; ++version) {
        std::string higherError;
        if (ProfileSchema::validateShape(mDb, version, higherError)) {
            reject("the profile database schema version " + std::to_string(mSchemaVersion) +
                   " does not match the stored schema shape (matches schema " +
                   std::to_string(version) + ")");
            return false;
        }
    }
    return true;
}

bool ProfileDatabase::validateFreshDatabase(const bool missingOrEmpty)
{
    if (!missingOrEmpty) {
        reject("the profile database is an unversioned non-empty file");
        return false;
    }
    std::string error;
    ProfileSqlite::Statement objects;
    if (!objects.prepare(mDb, "SELECT count(*) FROM sqlite_master WHERE name NOT LIKE 'sqlite_%'",
                         error) ||
        objects.step(error) != SQLITE_ROW) {
        reject("cannot inspect the uninitialized profile database: " +
               (error.empty() ? std::string {sqlite3_errmsg(mDb)} : error));
        return false;
    }
    if (objects.columnInt(0) != 0) {
        reject("the profile database is unversioned and contains unrelated schema objects");
        return false;
    }
    return true;
}

bool ProfileDatabase::takePreUpgradeSnapshot()
{
    std::string error;
    if (!ProfileSnapshot::createPreUpgradeSnapshot(mDb, mPath, mSchemaVersion, error)) {
        reject("cannot create the pre-upgrade snapshot: " + error);
        return false;
    }
    return true;
}

bool ProfileDatabase::migrateSchema()
{
    while (mSchemaVersion < kSchemaVersion) {
        const int targetVersion {mSchemaVersion + 1};
        const ProfileSchema::SchemaBatch* batch {ProfileSchema::batchForTarget(targetVersion)};
        if (batch == nullptr) {
            reject("the profile database has no migration to schema " +
                   std::to_string(targetVersion));
            return false;
        }
        if (!applySchemaBatch(*batch, mExpectedDataVersion))
            return false;
    }
    return true;
}

bool ProfileDatabase::applySchemaBatch(const ProfileSchema::SchemaBatch& batch,
                                       const int expectedDataVersion)
{
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    if (testHooks() != nullptr && testHooks()->beforeStep)
        testHooks()->beforeStep(batch.targetVersion, mDb);
#endif
    std::string error;
    ProfileSqlite::Transaction transaction {mDb};
    if (!transaction.begin(error)) {
        reject("cannot start the schema migration transaction to version " +
               std::to_string(batch.targetVersion) + ": " + error);
        return false;
    }
    const auto fail = [&](const std::string& reason) {
        rollbackTransaction(transaction, "ProfileDatabase::applySchemaBatch");
        reject(reason);
        return false;
    };

    int storedVersion {-1};
    if (!ProfileSchema::readUserVersion(mDb, storedVersion, error)) {
        return fail("cannot read the profile database schema version before migrating to " +
                    std::to_string(batch.targetVersion) + ": " + error);
    }
    const int expectedVersion {batch.targetVersion - 1};
    if (storedVersion != expectedVersion) {
        return fail("the profile database schema version changed from " +
                    std::to_string(expectedVersion) + " to " + std::to_string(storedVersion) +
                    " before migrating to " + std::to_string(batch.targetVersion));
    }
    int dataVersion {0};
    if (!readDataVersionValue(mDb, dataVersion, error)) {
        return fail("cannot read the profile database data version: " + error);
    }
    if (dataVersion != expectedDataVersion) {
        return fail("the profile database was modified by another writer before migrating to " +
                    std::to_string(batch.targetVersion));
    }

#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    if (testHooks() != nullptr && testHooks()->beforeBatchSql)
        testHooks()->beforeBatchSql(batch.targetVersion, mDb);
#endif
    error.clear();
    if (!ProfileSqlite::exec(mDb, batch.sql, error)) {
        return fail("cannot migrate the profile database to schema " +
                    std::to_string(batch.targetVersion) + ": " + error);
    }
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    if (testHooks() != nullptr && testHooks()->afterBatchSql)
        testHooks()->afterBatchSql(batch.targetVersion, mDb);
#endif
    error.clear();
    if (!ProfileSchema::validateShape(mDb, batch.targetVersion, error)) {
        return fail("cannot validate the migrated profile database schema " +
                    std::to_string(batch.targetVersion) + ": " + error);
    }

    error.clear();
    bool stamped {false};
    const std::string stamp {"PRAGMA user_version = " + std::to_string(batch.targetVersion)};
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    if (testHooks() != nullptr && testHooks()->stampVersion) {
        stamped = testHooks()->stampVersion(batch.targetVersion, mDb, error);
    }
    else {
#endif
        stamped = ProfileSqlite::exec(mDb, stamp.c_str(), error);
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    }
#endif
    if (!stamped) {
        return fail("cannot record the profile database schema version " +
                    std::to_string(batch.targetVersion) + ": " + error);
    }
    int readBack {-1};
    if (!ProfileSchema::readUserVersion(mDb, readBack, error)) {
        return fail("cannot verify the profile database schema version " +
                    std::to_string(batch.targetVersion) + ": " + error);
    }
    if (readBack != batch.targetVersion) {
        return fail("the profile database schema version read back as " + std::to_string(readBack) +
                    " instead of " + std::to_string(batch.targetVersion));
    }
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    if (testHooks() != nullptr && testHooks()->beforeCommit)
        testHooks()->beforeCommit(batch.targetVersion, mDb);
#endif

    std::string commitError;
    std::string rollbackError;
    if (!transaction.commit(commitError, rollbackError)) {
        if (!rollbackError.empty())
            LOG(LogDebug) << "ProfileDatabase::applySchemaBatch(): rollback failed: "
                          << rollbackError;
        reject("cannot commit the profile database schema " + std::to_string(batch.targetVersion) +
               ": " + commitError);
        return false;
    }
    mSchemaVersion = batch.targetVersion;

    if (!readDataVersionValue(mDb, mExpectedDataVersion, error)) {
        reject("cannot read the profile database data version after committing schema " +
               std::to_string(batch.targetVersion) + ": " + error);
        return false;
    }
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
    removeNewlyCreatedSidecars();
}

void ProfileDatabase::removeNewlyCreatedSidecars()
{
    if (mMode != OpenMode::readWrite || mHadPendingWalBeforeOpen)
        return;
    if (!mHadWalSidecarBeforeOpen) {
        const std::string wal {mPath + "-wal"};
        struct stat status {};
        if (::stat(wal.c_str(), &status) == 0 && S_ISREG(status.st_mode) && status.st_size == 0)
            std::remove(wal.c_str());
    }
    struct stat walStatus {};
    const bool cleanWal {::stat((mPath + "-wal").c_str(), &walStatus) != 0 ||
                         (S_ISREG(walStatus.st_mode) && walStatus.st_size == 0)};
    if (cleanWal && !mHadShmSidecarBeforeOpen)
        std::remove((mPath + "-shm").c_str());
    if (!mHadJournalSidecarBeforeOpen) {
        const std::string journal {mPath + "-journal"};
        struct stat status {};
        if (::stat(journal.c_str(), &status) == 0 && S_ISREG(status.st_mode) && status.st_size == 0)
            std::remove(journal.c_str());
    }
}
