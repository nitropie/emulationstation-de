//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSnapshot.h
//
//  Internal pre-upgrade snapshot helper: copies the live profile database through SQLite's online
//  backup API, verifies the closed standalone copy and publishes it atomically beside the
//  database. Writable-open integration happens in the migration runner ticket.
//

#ifndef ES_APP_PROFILES_PROFILE_SNAPSHOT_H
#define ES_APP_PROFILES_PROFILE_SNAPSHOT_H

#include <sqlite3.h>

#include <string>

#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
#include <chrono>
#include <functional>
#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
#include <sys/stat.h>
#include <sys/types.h>
#endif
#endif

namespace ProfileSnapshot
{
    // Creates a private snapshot for `startingVersion` and publishes it to
    // <databasePath>.pre-upgrade. Uses the live source handle directly so the migration runner can
    // call this before open resolves. The handle must be non-null and outside a transaction.
    // Clears `error` on entry; returns true only after the verified copy is published and its
    // directory entry is durable. Platforms without an equivalent private publication path
    // refuse safely and leave every target untouched.
    bool createPreUpgradeSnapshot(sqlite3* sourceDatabase,
                                  const std::string& databasePath,
                                  int startingVersion,
                                  std::string& error);

#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
    // Test-only seams, compiled only into the test object variants. Shipped es-app-objects has no
    // hook storage or injected entry point.
    struct TestHooks {
        // Bounds the online backup wait in this test process. Production defaults to 2000 ms;
        // tests can shorten the bound without changing the shipped timeout.
        std::chrono::milliseconds backupTimeout {2000};
        // Runs after the private destination exists and before the backup starts; tests can lock
        // the destination to exercise bounded contention.
        std::function<void(const std::string& temporaryPath)> beforeBackup;
        // Runs after the private destination file exists and is anchored, before the temporary
        // sidecar guard and SQLite destination open; tests can inject a conflicting sidecar here.
        std::function<void(const std::string& temporaryPath)> beforeDestinationOpen;
        // Runs after each sqlite3_backup_step call. Returning false aborts the backup; tests can
        // also commit a concurrent source write here to exercise backup restart.
        std::function<bool(int stepStatus)> afterBackupStep;
        // Runs after the copy is closed and before verification, so tests can corrupt or replace
        // it.
        std::function<void(const std::string& temporaryPath)> beforeVerification;
        // Runs after verification and before publication. Returning false aborts publication.
        std::function<bool(const std::string& temporaryPath)> beforePublication;
        // Runs after the atomic rename and before the directory durability sync. Returning false
        // forces a post-publication failure.
        std::function<bool(const std::string& targetPath)> afterPublication;
    };

    bool createPreUpgradeSnapshot(sqlite3* sourceDatabase,
                                  const std::string& databasePath,
                                  int startingVersion,
                                  std::string& error,
                                  const TestHooks* hooks);

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
    // Exposes the pure final-directory status predicate so foreign ownership can be tested
    // without privileges.
    bool isTrustedSnapshotDirectory(const struct stat& status, uid_t effectiveUid);
#endif
#endif
} // namespace ProfileSnapshot

#endif // ES_APP_PROFILES_PROFILE_SNAPSHOT_H
