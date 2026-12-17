//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileMigrationRunnerTests.cpp
//
//  Tests for the shared transactional profile migration runner: preflight refusal without
//  changes, pending-WAL preservation, one verified snapshot before older upgrades, data-version
//  and version guards, rollback of failing batches, post-commit journal configuration failures,
//  safe resume and snapshot reuse. Fault injection hooks compile only into test object variants.
//

#include "TestHarness.h"

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileSchema.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#if !defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
#error "Profile migration tests require the test-only hook build definition"
#endif

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#endif

namespace
{
#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
    namespace fs = std::filesystem;

    using ProfileDatabaseTestSupport::closeCleanly;
    using ProfileDatabaseTestSupport::createHistoricalV1;
    using ProfileDatabaseTestSupport::execute;
    using ProfileDatabaseTestSupport::integer;
    using ProfileDatabaseTestSupport::openRaw;
    using ProfileDatabaseTestSupport::RawDatabase;
    using ProfileDatabaseTestSupport::readFileBytes;
    using ProfileDatabaseTestSupport::removeDatabaseSidecars;
    using ProfileDatabaseTestSupport::seedHistoricalV1Rows;
    using ProfileDatabaseTestSupport::TempDirectory;
    using ProfileDatabaseTestSupport::text;
    using ProfileDatabaseTestSupport::writeFileBytes;

    fs::path snapshotPathFor(const fs::path& databasePath)
    {
        return fs::path {databasePath.string() + ".pre-upgrade"};
    }

    void createV1WithRows(const fs::path& path)
    {
        EXPECT(createHistoricalV1(path));
        RawDatabase raw;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db == nullptr)
            return;
        EXPECT(seedHistoricalV1Rows(raw.db));
        EXPECT(closeCleanly(raw, path));
    }

    void createCurrentClean(const fs::path& path)
    {
        {
            ProfileDatabase database {path.string()};
            EXPECT(database.isResolved());
            if (database.isResolved()) {
                std::string error;
                EXPECT(database.checkpointTruncate(error));
                EXPECT(error.empty());
            }
        }
        removeDatabaseSidecars(path);
    }

    bool commitPendingWalChange(const fs::path& path, const std::string& sql)
    {
        RawDatabase raw;
        if (!openRaw(path, SQLITE_OPEN_READWRITE, raw))
            return false;
        if (sqlite3_db_config(raw.db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr) != SQLITE_OK)
            return false;
        if (!execute(raw.db, "PRAGMA journal_mode = WAL"))
            return false;
        if (!execute(raw.db, sql))
            return false;
        return raw.close() == SQLITE_OK;
    }

    bool hasSnapshotTemporaryFiles(const fs::path& directory, const std::string& baseName)
    {
        const std::string prefix {baseName + ".pre-upgrade.tmp-"};
        std::error_code ignored;
        for (const fs::directory_entry& entry : fs::directory_iterator(directory, ignored)) {
            const std::string name {entry.path().filename().string()};
            if (name.rfind(prefix, 0) == 0)
                return true;
        }
        return false;
    }

    void expectSnapshotAbsent(const fs::path& databasePath)
    {
        EXPECT(!fs::exists(snapshotPathFor(databasePath)));
        EXPECT(!hasSnapshotTemporaryFiles(databasePath.parent_path(),
                                          databasePath.filename().string()));
    }

    void expectNoDatabaseSidecars(const fs::path& databasePath)
    {
        for (const char* suffix : {"-wal", "-shm", "-journal"})
            EXPECT(!fs::exists(databasePath.string() + suffix));
    }

    void expectV2SchemaPersisted(sqlite3* db)
    {
        int version {-1};
        std::string error {"stale"};
        EXPECT(ProfileSchema::validateDatabase(db, version, error));
        EXPECT(version == 2);
        EXPECT(error.empty());
        EXPECT(integer(db, "PRAGMA user_version") == 2);
        EXPECT(integer(db, "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND "
                           "name = 'user_presets'") == 1);
    }
#endif
} // namespace

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
TEST_CASE(migrationPreflightRejectsInvalidVersionsMismatchedShapesAndNonEmptyV0)
{
    TempDirectory directory {"es-de-migration-preflight"};
    const fs::path root {directory.path()};

    // A signed negative version is refused without touching the file or creating a snapshot.
    const fs::path negative {root / "negative.db"};
    createCurrentClean(negative);
    {
        RawDatabase raw;
        EXPECT(openRaw(negative, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(execute(raw.db, "PRAGMA user_version = -1"));
            EXPECT(closeCleanly(raw, negative));
        }
    }
    const std::string negativeBytes {readFileBytes(negative)};
    {
        ProfileDatabase database {negative.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("invalid schema version -1") != std::string::npos);
        EXPECT(database.loadErrors().size() == 1);
    }
    EXPECT(readFileBytes(negative) == negativeBytes);
    expectSnapshotAbsent(negative);
    expectNoDatabaseSidecars(negative);

    // A future version is refused before snapshot or journal changes.
    const fs::path future {root / "future.db"};
    createCurrentClean(future);
    {
        RawDatabase raw;
        EXPECT(openRaw(future, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(execute(raw.db, "PRAGMA user_version = 3"));
            EXPECT(closeCleanly(raw, future));
        }
    }
    const std::string futureBytes {readFileBytes(future)};
    {
        ProfileDatabase database {future.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("newer frontend") != std::string::npos);
    }
    EXPECT(readFileBytes(future) == futureBytes);
    expectSnapshotAbsent(future);
    expectNoDatabaseSidecars(future);

    // A message-only constraint on v0 with unrelated table, index, view and trigger objects.
    const fs::path objectsPath {root / "v0-objects.db"};
    {
        RawDatabase raw;
        EXPECT(openRaw(objectsPath, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, raw));
        if (raw.db != nullptr) {
            EXPECT(execute(raw.db, "CREATE TABLE unrelated_table (id INTEGER)"));
            EXPECT(execute(raw.db, "CREATE INDEX idx_unrelated ON unrelated_table(id)"));
            EXPECT(execute(raw.db, "CREATE VIEW unrelated_view AS SELECT id FROM unrelated_table"));
            EXPECT(execute(raw.db, "CREATE TRIGGER unrelated_trigger AFTER INSERT ON "
                                   "unrelated_table BEGIN SELECT 1; END"));
            EXPECT(integer(raw.db, "PRAGMA user_version") == 0);
            EXPECT(closeCleanly(raw, objectsPath));
        }
    }
    const std::string objectsBytes {readFileBytes(objectsPath)};
    EXPECT(!objectsBytes.empty());
    {
        ProfileDatabase database {objectsPath.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("unversioned") != std::string::npos);
    }
    EXPECT(readFileBytes(objectsPath) == objectsBytes);
    expectSnapshotAbsent(objectsPath);

    // A non-empty SQLite file with no application objects still does not start from zero.
    const fs::path headerOnly {root / "v0-header-only.db"};
    {
        RawDatabase raw;
        EXPECT(openRaw(headerOnly, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, raw));
        if (raw.db != nullptr) {
            EXPECT(execute(raw.db, "CREATE TABLE temporary_marker (id INTEGER)"));
            EXPECT(execute(raw.db, "DROP TABLE temporary_marker"));
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name NOT LIKE "
                                   "'sqlite_%'") == 0);
            EXPECT(integer(raw.db, "PRAGMA user_version") == 0);
            EXPECT(closeCleanly(raw, headerOnly));
        }
    }
    const std::string headerOnlyBytes {readFileBytes(headerOnly)};
    EXPECT(fs::file_size(headerOnly) > 0);
    {
        ProfileDatabase database {headerOnly.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("non-empty") != std::string::npos);
    }
    EXPECT(readFileBytes(headerOnly) == headerOnlyBytes);
    expectSnapshotAbsent(headerOnly);

    // A v1-shaped file stamped with version 2 is missing the v2 objects and is refused.
    const fs::path v1StampedV2 {root / "v1-stamped-v2.db"};
    createV1WithRows(v1StampedV2);
    {
        RawDatabase raw;
        EXPECT(openRaw(v1StampedV2, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(execute(raw.db, "PRAGMA user_version = 2"));
            EXPECT(closeCleanly(raw, v1StampedV2));
        }
    }
    const std::string v1StampedV2Bytes {readFileBytes(v1StampedV2)};
    {
        ProfileDatabase database {v1StampedV2.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("user_presets") != std::string::npos);
    }
    EXPECT(readFileBytes(v1StampedV2) == v1StampedV2Bytes);
    expectSnapshotAbsent(v1StampedV2);
    expectNoDatabaseSidecars(v1StampedV2);

    // A v2-shaped file stamped with version 1 is a version/shape mismatch, not an upgrade.
    const fs::path v2StampedV1 {root / "v2-stamped-v1.db"};
    createCurrentClean(v2StampedV1);
    {
        RawDatabase raw;
        EXPECT(openRaw(v2StampedV1, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(execute(raw.db, "PRAGMA user_version = 1"));
            EXPECT(closeCleanly(raw, v2StampedV1));
        }
    }
    const std::string v2StampedV1Bytes {readFileBytes(v2StampedV1)};
    {
        ProfileDatabase database {v2StampedV1.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("does not match") != std::string::npos);
    }
    EXPECT(readFileBytes(v2StampedV1) == v2StampedV1Bytes);
    expectSnapshotAbsent(v2StampedV1);
    expectNoDatabaseSidecars(v2StampedV1);
}

TEST_CASE(migrationFreshEmptyFilesStartAtVersionZeroAndSkipSnapshot)
{
    TempDirectory directory {"es-de-migration-fresh"};
    const fs::path root {directory.path()};

    const fs::path emptyFile {root / "empty.db"};
    EXPECT(writeFileBytes(emptyFile, std::string {}));
    EXPECT(fs::exists(emptyFile));
    EXPECT(fs::file_size(emptyFile) == 0);
    {
        ProfileDatabase database {emptyFile.string()};
        EXPECT(database.isResolved());
        EXPECT(database.error().empty());
        EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);
        EXPECT(database.handle() != nullptr);
        if (database.handle() != nullptr) {
            expectV2SchemaPersisted(database.handle());
            EXPECT(text(database.handle(), "PRAGMA journal_mode") == "wal");
            EXPECT(integer(database.handle(), "PRAGMA synchronous") == 2);
            EXPECT(integer(database.handle(), "PRAGMA foreign_keys") == 1);
            EXPECT(integer(database.handle(), "PRAGMA busy_timeout") == 5000);
        }
    }
    expectSnapshotAbsent(emptyFile);

    // Reopening the now-current file remains idempotent and still creates no snapshot.
    {
        ProfileDatabase database {emptyFile.string()};
        EXPECT(database.isResolved());
        EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);
        if (database.isResolved())
            expectV2SchemaPersisted(database.handle());
    }
    expectSnapshotAbsent(emptyFile);

    const fs::path missingFile {root / "missing.db"};
    {
        ProfileDatabase database {missingFile.string()};
        EXPECT(database.isResolved());
        EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);
        if (database.isResolved())
            expectV2SchemaPersisted(database.handle());
    }
    EXPECT(fs::exists(missingFile));
    expectSnapshotAbsent(missingFile);
}

TEST_CASE(migrationOlderWritableTakesOneVerifiedSnapshotAndSkipsItWhenNotEligible)
{
    TempDirectory directory {"es-de-migration-snapshot"};
    const fs::path root {directory.path()};

    const fs::path path {root / "profile.db"};
    createV1WithRows(path);
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        EXPECT(database.error().empty());
        EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);
        if (database.isResolved()) {
            expectV2SchemaPersisted(database.handle());
            EXPECT(text(database.handle(), "SELECT display_name FROM profile_meta") ==
                   "Historical");
        }
    }
    const fs::path snapshot {snapshotPathFor(path)};
    EXPECT(fs::exists(snapshot));
    EXPECT(!hasSnapshotTemporaryFiles(root, path.filename().string()));
    {
        ProfileDatabase snapshotDatabase {snapshot.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(snapshotDatabase.isResolved());
        EXPECT(snapshotDatabase.schemaVersion() == 1);
        if (snapshotDatabase.isResolved()) {
            EXPECT(text(snapshotDatabase.handle(), "SELECT display_name FROM profile_meta") ==
                   "Historical");
            EXPECT(integer(snapshotDatabase.handle(),
                           "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") == 0);
        }
    }
    const std::string snapshotBytes {readFileBytes(snapshot)};
    struct stat snapshotBefore {};
    EXPECT(::lstat(snapshot.c_str(), &snapshotBefore) == 0);

    // Reopening the already-current database does not replace the snapshot.
    {
        ProfileDatabase reopened {path.string()};
        EXPECT(reopened.isResolved());
        EXPECT(reopened.schemaVersion() == ProfileDatabase::kSchemaVersion);
    }
    EXPECT(readFileBytes(snapshot) == snapshotBytes);
    struct stat snapshotAfter {};
    EXPECT(::lstat(snapshot.c_str(), &snapshotAfter) == 0);
    EXPECT(snapshotAfter.st_dev == snapshotBefore.st_dev);
    EXPECT(snapshotAfter.st_ino == snapshotBefore.st_ino);

    // Read-only opens of older files never snapshot or migrate.
    const fs::path readOnlyPath {root / "readonly-v1.db"};
    createV1WithRows(readOnlyPath);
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
    expectSnapshotAbsent(readOnlyPath);

    // A refused older file does not create a snapshot either.
    const fs::path refusedPath {root / "refused-v1.db"};
    createV1WithRows(refusedPath);
    {
        RawDatabase raw;
        EXPECT(openRaw(refusedPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(execute(raw.db, "DROP TABLE game_prefs"));
            EXPECT(closeCleanly(raw, refusedPath));
        }
    }
    const std::string refusedBytes {readFileBytes(refusedPath)};
    {
        ProfileDatabase refused {refusedPath.string()};
        EXPECT(!refused.isResolved());
        EXPECT(refused.handle() == nullptr);
        EXPECT(refused.error().find("game_prefs") != std::string::npos);
    }
    EXPECT(readFileBytes(refusedPath) == refusedBytes);
    expectSnapshotAbsent(refusedPath);
}

TEST_CASE(readOnlyLiveWalReadsCommittedFramesWithoutSnapshotOrJournalChange)
{
    TempDirectory directory {"es-de-migration-readonly-wal"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createV1WithRows(path);
    EXPECT(commitPendingWalChange(path, "INSERT INTO ui_settings (key, value_type, value_text) "
                                        "VALUES ('pending', 'string', 'wal-value')"));
    const fs::path wal {path.string() + "-wal"};
    EXPECT(fs::exists(wal));
    EXPECT(fs::file_size(wal) > 0);
    const std::string mainBytes {readFileBytes(path)};
    const std::string walBytes {readFileBytes(wal)};

    {
        ProfileDatabase readOnly {path.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.error().empty());
        EXPECT(readOnly.schemaVersion() == 1);
        EXPECT(readOnly.handle() != nullptr);
        if (readOnly.handle() != nullptr) {
            EXPECT(text(readOnly.handle(),
                        "SELECT value_text FROM ui_settings WHERE key = 'pending'") == "wal-value");
            EXPECT(integer(readOnly.handle(),
                           "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") == 0);
            EXPECT(!execute(readOnly.handle(),
                            "INSERT INTO ui_settings (key, value_type, value_text) "
                            "VALUES ('denied', 'string', 'x')"));
        }
    }
    EXPECT(readFileBytes(path) == mainBytes);
    EXPECT(fs::exists(wal));
    EXPECT(readFileBytes(wal) == walBytes);
    expectSnapshotAbsent(path);
}

TEST_CASE(migrationSnapshotFailureRefusesBeforeDdlAndPreservesPriorSnapshotAndPendingWal)
{
    TempDirectory directory {"es-de-migration-snapshot-failure"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createV1WithRows(path);
    EXPECT(commitPendingWalChange(path, "INSERT INTO ui_settings (key, value_type, value_text) "
                                        "VALUES ('pending', 'string', 'wal-value')"));
    const fs::path wal {path.string() + "-wal"};
    const fs::path snapshot {snapshotPathFor(path)};
    EXPECT(fs::exists(wal));
    EXPECT(fs::file_size(wal) > 0);
    EXPECT(writeFileBytes(snapshot, "prior snapshot bytes"));
    EXPECT(::chmod(snapshot.c_str(), 0600) == 0);
    const fs::path conflict {snapshot.string() + "-wal"};
    EXPECT(writeFileBytes(conflict, "foreign snapshot sidecar"));
    struct stat snapshotBefore {};
    EXPECT(::lstat(snapshot.c_str(), &snapshotBefore) == 0);
    struct stat conflictBefore {};
    EXPECT(::lstat(conflict.c_str(), &conflictBefore) == 0);
    const mode_t conflictMode {conflictBefore.st_mode & 0777};
    const std::string mainBytes {readFileBytes(path)};
    const std::string walBytes {readFileBytes(wal)};

    {
        ProfileDatabase database {path.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("pre-upgrade snapshot") != std::string::npos);
        EXPECT(database.error().find("sidecar") != std::string::npos);
        EXPECT(database.error().find("user_presets") == std::string::npos);
    }
    EXPECT(readFileBytes(path) == mainBytes);
    EXPECT(fs::exists(wal));
    EXPECT(readFileBytes(wal) == walBytes);
    EXPECT(readFileBytes(snapshot) == "prior snapshot bytes");
    struct stat snapshotAfter {};
    EXPECT(::lstat(snapshot.c_str(), &snapshotAfter) == 0);
    EXPECT(snapshotAfter.st_dev == snapshotBefore.st_dev);
    EXPECT(snapshotAfter.st_ino == snapshotBefore.st_ino);
    EXPECT(readFileBytes(conflict) == "foreign snapshot sidecar");
    struct stat conflictAfter {};
    EXPECT(::lstat(conflict.c_str(), &conflictAfter) == 0);
    EXPECT(conflictAfter.st_dev == conflictBefore.st_dev);
    EXPECT(conflictAfter.st_ino == conflictBefore.st_ino);
    EXPECT((conflictAfter.st_mode & 0777) == conflictMode);
    EXPECT(!hasSnapshotTemporaryFiles(root, path.filename().string()));
    {
        RawDatabase raw;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                                   "'user_presets'") == 0);
            EXPECT(text(raw.db, "SELECT value_text FROM ui_settings WHERE key = 'pending'") ==
                   "wal-value");
            EXPECT(closeCleanly(raw, path));
        }
    }

    // Once the conflict is removed, a fresh writable attempt verifies the pending-WAL content
    // into the snapshot and upgrades the file.
    fs::remove(conflict);
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);
        if (database.isResolved())
            expectV2SchemaPersisted(database.handle());
    }
    {
        ProfileDatabase snapshotDatabase {snapshot.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(snapshotDatabase.isResolved());
        EXPECT(snapshotDatabase.schemaVersion() == 1);
        if (snapshotDatabase.isResolved()) {
            EXPECT(text(snapshotDatabase.handle(),
                        "SELECT value_text FROM ui_settings WHERE key = 'pending'") == "wal-value");
        }
    }
}

TEST_CASE(refusedPreflightOpenPreservesPendingWalFramesAndCleanBytes)
{
    TempDirectory directory {"es-de-migration-pending-wal"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createCurrentClean(path);
    EXPECT(commitPendingWalChange(path, "DROP TABLE game_prefs"));
    const fs::path wal {path.string() + "-wal"};
    EXPECT(fs::exists(wal));
    EXPECT(fs::file_size(wal) > 0);
    const std::string mainBytes {readFileBytes(path)};
    const std::string walBytes {readFileBytes(wal)};

    {
        ProfileDatabase database {path.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("game_prefs") != std::string::npos);
    }
    EXPECT(readFileBytes(path) == mainBytes);
    EXPECT(fs::exists(wal));
    EXPECT(readFileBytes(wal) == walBytes);
    expectSnapshotAbsent(path);

    // The committed WAL frames still describe the dropped table to an independent connection.
    {
        RawDatabase raw;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                                   "'game_prefs'") == 0);
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                                   "'user_presets'") == 1);
            EXPECT(execute(raw.db, "PRAGMA wal_checkpoint(TRUNCATE)"));
            EXPECT(raw.close() == SQLITE_OK);
        }
    }
}

TEST_CASE(migrationDetectsInterveningWriterBeforeDdl)
{
    TempDirectory directory {"es-de-migration-writer"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createV1WithRows(path);

    bool writerCommitted {false};
    int hookedVersion {0};
    ProfileDatabaseTestHooks hooks;
    hooks.beforeStep = [&](const int targetVersion, sqlite3*) {
        hookedVersion = targetVersion;
        if (targetVersion != 2)
            return;
        RawDatabase writer;
        if (openRaw(path, SQLITE_OPEN_READWRITE, writer)) {
            writerCommitted =
                execute(writer.db, "INSERT INTO ui_settings (key, value_type, value_text) "
                                   "VALUES ('external', 'string', 'writer')");
            EXPECT(writer.close() == SQLITE_OK);
        }
    };
    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite, &hooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("another writer") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    EXPECT(hookedVersion == 2);
    EXPECT(writerCommitted);
    {
        ProfileDatabase readOnly {path.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.schemaVersion() == 1);
        if (readOnly.isResolved()) {
            EXPECT(text(readOnly.handle(),
                        "SELECT value_text FROM ui_settings WHERE key = 'external'") == "writer");
            EXPECT(integer(readOnly.handle(),
                           "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") == 0);
        }
    }
    const fs::path snapshot {snapshotPathFor(path)};
    EXPECT(fs::exists(snapshot));
    {
        ProfileDatabase snapshotDatabase {snapshot.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(snapshotDatabase.isResolved());
        EXPECT(snapshotDatabase.schemaVersion() == 1);
        if (snapshotDatabase.isResolved()) {
            EXPECT(integer(snapshotDatabase.handle(),
                           "SELECT count(*) FROM ui_settings WHERE key = 'external'") == 0);
        }
    }
}

TEST_CASE(migrationRechecksSourceVersionInsideTransaction)
{
    TempDirectory directory {"es-de-migration-version-recheck"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createV1WithRows(path);

    bool versionChanged {false};
    int hookedVersion {0};
    ProfileDatabaseTestHooks hooks;
    hooks.beforeStep = [&](const int targetVersion, sqlite3* db) {
        if (targetVersion != 2)
            return;
        hookedVersion = targetVersion;
        versionChanged = execute(db, "PRAGMA user_version = 2");
    };
    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite, &hooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("schema version changed from 1 to 2") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    EXPECT(hookedVersion == 2);
    EXPECT(versionChanged);
    EXPECT(fs::exists(snapshotPathFor(path)));
    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db != nullptr) {
        EXPECT(integer(raw.db, "PRAGMA user_version") == 2);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                               "'user_presets'") == 0);
        EXPECT(closeCleanly(raw, path));
    }
}

TEST_CASE(migrationStepFailureRollsBackPartialDdlAndPreservesPrimaryError)
{
    TempDirectory directory {"es-de-migration-sql-failure"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createV1WithRows(path);

    ProfileDatabaseTestHooks hooks;
    hooks.beforeBatchSql = [&](const int targetVersion, sqlite3* db) {
        if (targetVersion == 2)
            EXPECT(execute(db, "CREATE TABLE user_game_defaults (marker TEXT)"));
    };
    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite, &hooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("already exists") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    EXPECT(fs::exists(snapshotPathFor(path)));
    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db != nullptr) {
        EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name IN "
                               "('user_presets', 'user_game_defaults')") == 0);
        EXPECT(text(raw.db, "SELECT display_name FROM profile_meta") == "Historical");
        EXPECT(closeCleanly(raw, path));
    }
}

TEST_CASE(migrationTargetShapeFailureRollsBackBeforeStampingVersion)
{
    TempDirectory directory {"es-de-migration-shape-failure"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createV1WithRows(path);

    ProfileDatabaseTestHooks hooks;
    hooks.afterBatchSql = [&](const int targetVersion, sqlite3* db) {
        if (targetVersion == 2)
            EXPECT(execute(db, "DROP TABLE user_system_defaults"));
    };
    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite, &hooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("user_system_defaults") != std::string::npos);
        EXPECT(database.error().find("cannot validate") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    EXPECT(fs::exists(snapshotPathFor(path)));
    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db != nullptr) {
        EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                               "'user_presets'") == 0);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                               "'user_system_defaults'") == 0);
        EXPECT(text(raw.db, "SELECT display_name FROM profile_meta") == "Historical");
        EXPECT(closeCleanly(raw, path));
    }
}

TEST_CASE(migrationVersionStampWriteAndReadbackFailuresRollback)
{
    TempDirectory directory {"es-de-migration-stamp-failure"};
    const fs::path root {directory.path()};

    // Stamp write failure.
    const fs::path writePath {root / "write.db"};
    createV1WithRows(writePath);
    {
        ProfileDatabaseTestHooks hooks;
        hooks.stampVersion = [](const int, sqlite3*, std::string& error) {
            error = "injected version write failure";
            return false;
        };
        ProfileDatabase database {writePath.string(), ProfileDatabase::OpenMode::readWrite, &hooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("injected version write failure") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(writePath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                                   "'user_presets'") == 0);
            EXPECT(closeCleanly(raw, writePath));
        }
    }

    // Stamp readback mismatch.
    const fs::path readbackPath {root / "readback.db"};
    createV1WithRows(readbackPath);
    {
        ProfileDatabaseTestHooks hooks;
        hooks.stampVersion = [](const int, sqlite3* db, std::string&) {
            return execute(db, "PRAGMA user_version = 1");
        };
        ProfileDatabase database {readbackPath.string(), ProfileDatabase::OpenMode::readWrite,
                                  &hooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("read back as 1") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    {
        RawDatabase raw;
        EXPECT(openRaw(readbackPath, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                                   "'user_presets'") == 0);
            EXPECT(closeCleanly(raw, readbackPath));
        }
    }
}

TEST_CASE(migrationCommitFailureRollsBackAndPreservesPrimaryError)
{
    TempDirectory directory {"es-de-migration-commit-failure"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    createV1WithRows(path);

    ProfileDatabaseTestHooks hooks;
    hooks.beforeCommit = [&](const int targetVersion, sqlite3* db) {
        if (targetVersion != 2)
            return;
        EXPECT(execute(db, "PRAGMA defer_foreign_keys = ON"));
        EXPECT(execute(db, "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) "
                           "VALUES ('ui_settings', 'invalid-commit-row', 999999)"));
    };
    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite, &hooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("cannot commit") != std::string::npos);
        EXPECT(database.error().find("FOREIGN KEY constraint failed") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    EXPECT(fs::exists(snapshotPathFor(path)));
    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db != nullptr) {
        EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                               "'user_presets'") == 0);
        EXPECT(integer(raw.db, "SELECT count(*) FROM scope_heads WHERE scope_key = "
                               "'invalid-commit-row'") == 0);
        EXPECT(integer(raw.db, "SELECT count(*) FROM scope_heads WHERE scope_type = "
                               "'ui_settings' AND scope_key = ''") == 1);
        EXPECT(text(raw.db, "SELECT display_name FROM profile_meta") == "Historical");
        EXPECT(closeCleanly(raw, path));
    }
}

TEST_CASE(migrationLaterStepFailureLeavesEarlierCommitAndResumesWithoutReplay)
{
    TempDirectory directory {"es-de-migration-resume"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    const fs::path snapshot {snapshotPathFor(path)};

    bool firstStepMarked {false};
    ProfileDatabaseTestHooks failingHooks;
    failingHooks.afterBatchSql = [&](const int targetVersion, sqlite3* db) {
        if (targetVersion != 1)
            return;
        firstStepMarked =
            execute(db, "INSERT INTO play_status (system, record_type, record_path, playcount) "
                        "VALUES ('snes', 'game', 'Marker.sfc', 7)");
    };
    failingHooks.beforeCommit = [&](const int targetVersion, sqlite3* db) {
        if (targetVersion != 2)
            return;
        EXPECT(execute(db, "PRAGMA defer_foreign_keys = ON"));
        EXPECT(execute(db, "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) "
                           "VALUES ('ui_settings', '', 999999)"));
    };
    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite,
                                  &failingHooks};
        EXPECT(!database.isResolved());
        EXPECT(database.handle() == nullptr);
        EXPECT(database.error().find("cannot commit") != std::string::npos);
        EXPECT(database.schemaVersion() == 1);
    }
    EXPECT(firstStepMarked);
    expectSnapshotAbsent(path);
    {
        RawDatabase raw;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
        if (raw.db != nullptr) {
            EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                                   "'play_status'") == 1);
            EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE name = "
                                   "'user_presets'") == 0);
            EXPECT(integer(raw.db, "SELECT playcount FROM play_status WHERE record_path = "
                                   "'Marker.sfc'") == 7);
            EXPECT(closeCleanly(raw, path));
        }
    }

    std::vector<int> replayedTargets;
    ProfileDatabaseTestHooks resumeHooks;
    resumeHooks.beforeStep = [&](const int targetVersion, sqlite3*) {
        replayedTargets.push_back(targetVersion);
    };
    {
        ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite,
                                  &resumeHooks};
        EXPECT(database.isResolved());
        EXPECT(database.error().empty());
        EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);
        if (database.isResolved()) {
            expectV2SchemaPersisted(database.handle());
            EXPECT(integer(database.handle(), "SELECT playcount FROM play_status WHERE "
                                              "record_path = 'Marker.sfc'") == 7);
        }
    }
    EXPECT(replayedTargets.size() == 1);
    if (replayedTargets.size() == 1)
        EXPECT(replayedTargets[0] == 2);
    EXPECT(fs::exists(snapshot));
    {
        ProfileDatabase snapshotDatabase {snapshot.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(snapshotDatabase.isResolved());
        EXPECT(snapshotDatabase.schemaVersion() == 1);
        if (snapshotDatabase.isResolved()) {
            EXPECT(integer(snapshotDatabase.handle(), "SELECT playcount FROM play_status WHERE "
                                                      "record_path = 'Marker.sfc'") == 7);
        }
    }
}

TEST_CASE(
    migrationJournalAndSynchronousFailuresLeaveCommittedSchemaAndRetryWithoutReplacingSnapshot)
{
    for (const char* kind : {"journal", "synchronous"}) {
        TempDirectory directory {"es-de-migration-post-commit"};
        const fs::path root {directory.path()};
        const fs::path path {root / "profile.db"};
        createV1WithRows(path);
        const bool failJournal {std::string {kind} == "journal"};
        ProfileDatabaseTestHooks failingHooks;
        failingHooks.journalStatement = [&](const char* statement) {
            const std::string sql {statement};
            if (failJournal && sql.find("journal_mode") != std::string::npos)
                return std::string {"PRAGMA journal_mode = DELETE"};
            if (!failJournal && sql.find("synchronous") != std::string::npos)
                return std::string {"PRAGMA synchronous = NORMAL"};
            return std::string {};
        };
        {
            ProfileDatabase database {path.string(), ProfileDatabase::OpenMode::readWrite,
                                      &failingHooks};
            EXPECT(!database.isResolved());
            EXPECT(database.handle() == nullptr);
            if (failJournal) {
                EXPECT(database.error().find("WAL journal mode") != std::string::npos);
            }
            else {
                EXPECT(database.error().find("synchronous") != std::string::npos);
            }
            EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);
        }
        const fs::path snapshot {snapshotPathFor(path)};
        EXPECT(fs::exists(snapshot));
        const std::string snapshotBytes {readFileBytes(snapshot)};
        struct stat snapshotBefore {};
        EXPECT(::lstat(snapshot.c_str(), &snapshotBefore) == 0);
        {
            RawDatabase raw;
            EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
            if (raw.db != nullptr) {
                expectV2SchemaPersisted(raw.db);
                EXPECT(text(raw.db, "SELECT display_name FROM profile_meta") == "Historical");
                EXPECT(closeCleanly(raw, path));
            }
        }

        {
            ProfileDatabase retry {path.string()};
            EXPECT(retry.isResolved());
            EXPECT(retry.error().empty());
            EXPECT(retry.schemaVersion() == ProfileDatabase::kSchemaVersion);
            if (retry.isResolved()) {
                expectV2SchemaPersisted(retry.handle());
                EXPECT(text(retry.handle(), "PRAGMA journal_mode") == "wal");
                EXPECT(integer(retry.handle(), "PRAGMA synchronous") == 2);
            }
        }
        EXPECT(readFileBytes(snapshot) == snapshotBytes);
        struct stat snapshotAfter {};
        EXPECT(::lstat(snapshot.c_str(), &snapshotAfter) == 0);
        EXPECT(snapshotAfter.st_dev == snapshotBefore.st_dev);
        EXPECT(snapshotAfter.st_ino == snapshotBefore.st_ino);
        {
            ProfileDatabase snapshotDatabase {snapshot.string(),
                                              ProfileDatabase::OpenMode::readOnly};
            EXPECT(snapshotDatabase.isResolved());
            EXPECT(snapshotDatabase.schemaVersion() == 1);
            if (snapshotDatabase.isResolved()) {
                EXPECT(text(snapshotDatabase.handle(), "SELECT display_name FROM profile_meta") ==
                       "Historical");
            }
        }
    }
}
#endif
