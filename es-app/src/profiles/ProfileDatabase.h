//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileDatabase.h
//
//  The profile's SQLite database: one connection, the current schema and the open-time safety
//  checks.
//
//  A profile owns exactly one database, P/<profile-id>/profile.db, and ES-DE is its only writer.
//  The file is opened in WAL mode with synchronous=FULL so that a crash or a power loss on an SD
//  card leaves either the old or the new state. The schema version lives in PRAGMA user_version;
//  a file written by a newer frontend is unresolved and is never modified or downgraded. A
//  missing or truly empty writable file starts at version 0 and runs the shared schema plan; an
//  older valid file first receives one verified private profile.db.pre-upgrade snapshot beside it
//  for manual recovery and is then upgraded one transactional plan batch at a time. In read-only
//  mode the file is never created, snapshotted or migrated and an older file stays untouched and
//  readable. A cleanly stopped WAL file (no -wal, or an empty one) is read as an immutable
//  snapshot, since a read-only connection cannot create the shared-memory index a normal WAL open
//  needs. A refused connection leaves the database file and any pending WAL frames untouched.
//

#ifndef ES_APP_PROFILES_PROFILE_DATABASE_H
#define ES_APP_PROFILES_PROFILE_DATABASE_H

#include "profiles/ProfileSchema.h"

#include <sqlite3.h>

#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
#include <functional>
#endif

#include <string>
#include <vector>

#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
// Test-only fault-injection seams, compiled only into the test object variants. Shipped
// es-app-objects, es-de and es-de-migration carry no hook storage or injected entry point.
struct ProfileDatabaseTestHooks {
    // Runs before the transaction for one batch starts.
    std::function<void(int targetVersion, sqlite3* db)> beforeStep;
    // Runs inside the batch transaction before its SQL is executed.
    std::function<void(int targetVersion, sqlite3* db)> beforeBatchSql;
    // Runs inside the batch transaction after its SQL and before target-shape validation.
    std::function<void(int targetVersion, sqlite3* db)> afterBatchSql;
    // When set, replaces the default PRAGMA user_version stamp for the target version.
    std::function<bool(int targetVersion, sqlite3* db, std::string& error)> stampVersion;
    // Runs inside the batch transaction after version readback and before COMMIT.
    std::function<void(int targetVersion, sqlite3* db)> beforeCommit;
    // When it returns a non-empty string, replaces the journal or synchronous PRAGMA statement.
    std::function<std::string(const char* statement)> journalStatement;
};
#endif

class ProfileDatabase
{
public:
    enum class OpenMode {
        // Creates the file and the current schema when the file is new, and migrates older files.
        readWrite,
        // Reads an existing current-schema file (and the v1 tables of an older file without
        // migrating it). A missing, uninitialized or newer file is unresolved.
        readOnly
    };

    // The schema version written by this frontend, derived from the embedded migration plan.
    static constexpr int kSchemaVersion {ProfileSchema::kLatestVersion};

    // Opens the database and either resolves it or records why it cannot be used. A rejected file
    // is left byte-identical on disk, including any pending WAL frames.
    ProfileDatabase(std::string dbPath, OpenMode mode = OpenMode::readWrite);
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    ProfileDatabase(std::string dbPath, OpenMode mode, const ProfileDatabaseTestHooks* hooks);
#endif
    ~ProfileDatabase();

    ProfileDatabase(const ProfileDatabase&) = delete;
    ProfileDatabase& operator=(const ProfileDatabase&) = delete;

    bool isResolved() const { return mResolved; }
    const std::string& error() const { return mError; }
    // Every reason the file was rejected, for diagnostics.
    const std::vector<std::string>& loadErrors() const { return mLoadErrors; }

    // Null unless the database is resolved.
    sqlite3* handle() const { return mDb; }
    const std::string& path() const { return mPath; }
    OpenMode mode() const { return mMode; }
    // The version read at open, or -1 when it could not be read.
    int schemaVersion() const { return mSchemaVersion; }

    // Rolls the WAL into the database file and truncates it. Called on a clean shutdown and
    // before a profile switch so the next reader sees one complete file. False with a reason when
    // the checkpoint failed.
    bool checkpointTruncate(std::string& error);

private:
    void open();
    bool configureConnection();
    bool configureJournal();
    bool readSchemaVersion();
    bool validateSchemaShape();
    bool validateFreshDatabase(bool missingOrEmpty);
    bool takePreUpgradeSnapshot();
    bool migrateSchema();
    bool applySchemaBatch(const ProfileSchema::SchemaBatch& batch, int expectedDataVersion);
    bool setNoCheckpointOnClose(bool enabled);
    bool resolve();
    void close();
    void removeNewlyCreatedSidecars();
    void reject(const std::string& reason);

#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    const ProfileDatabaseTestHooks* testHooks() const { return mTestHooks; }
#endif

    std::string mPath;
    OpenMode mMode {OpenMode::readWrite};
    sqlite3* mDb {nullptr};
    bool mResolved {false};
    int mSchemaVersion {-1};
    int mExpectedDataVersion {-1};
    bool mHadWalSidecarBeforeOpen {false};
    bool mHadShmSidecarBeforeOpen {false};
    bool mHadJournalSidecarBeforeOpen {false};
    bool mHadPendingWalBeforeOpen {false};
    std::string mError;
    std::vector<std::string> mLoadErrors;
#if defined(ES_DE_PROFILE_DATABASE_TEST_HOOKS)
    const ProfileDatabaseTestHooks* mTestHooks {nullptr};
#endif
};

#endif // ES_APP_PROFILES_PROFILE_DATABASE_H
