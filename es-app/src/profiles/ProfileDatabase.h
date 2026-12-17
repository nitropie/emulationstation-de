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
//  a file written by a newer frontend is unresolved and is never modified or downgraded. An older
//  schema is migrated one step at a time on a read-write open; in read-only mode the file is never
//  created or migrated and an older file stays untouched and readable. A cleanly stopped WAL file
//  (no -wal, or an empty one) is read as an immutable snapshot, since a read-only connection cannot
//  create the shared-memory index a normal WAL open needs.
//

#ifndef ES_APP_PROFILES_PROFILE_DATABASE_H
#define ES_APP_PROFILES_PROFILE_DATABASE_H

#include "profiles/ProfileSchema.h"

#include <sqlite3.h>

#include <string>
#include <vector>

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
    // is left byte-identical on disk.
    ProfileDatabase(std::string dbPath, OpenMode mode = OpenMode::readWrite);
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
    bool verifySchema();
    bool verifySchemaV1();
    bool createSchemaV1();
    bool migrateSchema();
    bool applySchemaV2();
    void close();
    void reject(const std::string& reason);

    std::string mPath;
    OpenMode mMode {OpenMode::readWrite};
    sqlite3* mDb {nullptr};
    bool mResolved {false};
    int mSchemaVersion {-1};
    std::string mError;
    std::vector<std::string> mLoadErrors;
};

#endif // ES_APP_PROFILES_PROFILE_DATABASE_H
