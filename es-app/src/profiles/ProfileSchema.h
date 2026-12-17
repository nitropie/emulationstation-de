//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSchema.h
//
//  The embedded profile store schema plan and its version-aware validator. The numbered SQL
//  batches are the single source for schema creation and upgrades; the validator checks the
//  required tables, columns and indexes of a version without writing to the database, so it can
//  be reused by open-time preflight, in-transaction step checks and backup verification.
//

#ifndef ES_APP_PROFILES_PROFILE_SCHEMA_H
#define ES_APP_PROFILES_PROFILE_SCHEMA_H

#include "profiles/ProfileSchemaGenerated.h"

#include <sqlite3.h>

#include <cstddef>
#include <string>

namespace ProfileSchema
{
    // The latest version represented by the plan.
    inline constexpr int latestVersion() { return kLatestVersion; }

    // Ordered batches in ascending target version, derived from the embedded plan.
    const SchemaBatch* batches();
    std::size_t batchCount();
    // The batch that upgrades to `targetVersion`, or null when no such batch exists.
    const SchemaBatch* batchForTarget(int targetVersion);

    // Reads the signed PRAGMA user_version. Clears `error` on entry; false only when the value
    // cannot be read.
    bool readUserVersion(sqlite3* db, int& version, std::string& error);
    // Validates that `db` has every required table, column shape and index of `version` (1 to
    // latest) without reading or writing user_version. Clears `error` on entry. Read-only.
    bool validateShape(sqlite3* db, int version, std::string& error);
    // Reads and validates the stored version and its shape. Rejects malformed, uninitialized and
    // future versions. On success `version` is the validated stored version. Read-only.
    bool validateDatabase(sqlite3* db, int& version, std::string& error);
} // namespace ProfileSchema

#endif // ES_APP_PROFILES_PROFILE_SCHEMA_H
