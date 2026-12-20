//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSnapshotTests.cpp
//
//  Tests for the private pre-upgrade snapshot helper: online backup of committed WAL content,
//  closed standalone verification against the starting schema version, atomic private
//  publication, replacement of stale same-version snapshots, unsafe path refusal and bounded
//  contention/failure cleanup. Failure injection is compiled only into the test object variants.
//

#include "TestHarness.h"

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileSnapshot.h"
#include "profiles/RevisionStore.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#if !defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
#error "Profile snapshot tests require the test-only hook build definition"
#endif

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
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
    using ProfileDatabaseTestSupport::contentSnapshot;
    using ProfileDatabaseTestSupport::createHistoricalV1;
    using ProfileDatabaseTestSupport::execute;
    using ProfileDatabaseTestSupport::FixedClock;
    using ProfileDatabaseTestSupport::integer;
    using ProfileDatabaseTestSupport::openRaw;
    using ProfileDatabaseTestSupport::RawDatabase;
    using ProfileDatabaseTestSupport::readFileBytes;
    using ProfileDatabaseTestSupport::schemaSnapshot;
    using ProfileDatabaseTestSupport::seedHistoricalV1Rows;
    using ProfileDatabaseTestSupport::text;
    using ProfileDatabaseTestSupport::writeFileBytes;
    using ProfileSnapshot::createPreUpgradeSnapshot;

    bool upsertProfileMeta(sqlite3* db, const std::string& displayName)
    {
        const char* sql {"INSERT INTO profile_meta (profile_id, display_name, avatar_id) "
                         "VALUES ('profile-id', ?, 'fox') ON CONFLICT(profile_id) DO UPDATE SET "
                         "display_name = excluded.display_name"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, displayName.c_str(), -1, SQLITE_TRANSIENT);
        const bool ok {sqlite3_step(statement) == SQLITE_DONE};
        sqlite3_finalize(statement);
        return ok;
    }

    bool materializeProfileMeta(sqlite3* db, const std::string&, std::string& error)
    {
        if (upsertProfileMeta(db, "WAL Profile")) {
            error.clear();
            return true;
        }
        error = "cannot materialize the profile metadata";
        return false;
    }

    bool materializeUiTheme(sqlite3* db, const std::string& payloadJson, std::string& error)
    {
        const char* sql {
            "INSERT INTO ui_settings (key, value_type, value_text) VALUES ('theme', 'string', ?) "
            "ON CONFLICT(key) DO UPDATE SET value_type = excluded.value_type, "
            "value_text = excluded.value_text"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        sqlite3_bind_text(statement, 1, payloadJson.c_str(), static_cast<int>(payloadJson.size()),
                          SQLITE_TRANSIENT);
        const bool ok {sqlite3_step(statement) == SQLITE_DONE};
        sqlite3_finalize(statement);
        if (!ok) {
            error = "cannot materialize the ui setting";
            return false;
        }
        error.clear();
        return true;
    }

    bool materializeGamePref(sqlite3* db, const std::string& payloadJson, std::string& error)
    {
        const char* sql {
            "INSERT INTO game_prefs (system, record_type, record_path, collectionsortname) "
            "VALUES ('snes', 'game', 'Game.sfc', ?) "
            "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
            "collectionsortname = excluded.collectionsortname"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        sqlite3_bind_text(statement, 1, payloadJson.c_str(), static_cast<int>(payloadJson.size()),
                          SQLITE_TRANSIENT);
        const bool ok {sqlite3_step(statement) == SQLITE_DONE};
        sqlite3_finalize(statement);
        if (!ok) {
            error = "cannot materialize the game preference";
            return false;
        }
        error.clear();
        return true;
    }

    fs::path targetPathFor(const fs::path& databasePath)
    {
        return fs::path {databasePath.string() + ".pre-upgrade"};
    }

    fs::path sidecarPathFor(const fs::path& path, const char* suffix)
    {
        return fs::path {path.string() + suffix};
    }

    unsigned int fileMode(const fs::path& path)
    {
        struct stat status {};
        if (::stat(path.c_str(), &status) != 0)
            return 0;
        return static_cast<unsigned int>(status.st_mode & 0777);
    }

    std::vector<std::string> temporarySnapshotFiles(const fs::path& directory,
                                                    const std::string& baseName)
    {
        std::vector<std::string> names;
        const std::string prefix {baseName + ".pre-upgrade.tmp-"};
        std::error_code ignored;
        for (const fs::directory_entry& entry : fs::directory_iterator(directory, ignored)) {
            const std::string name {entry.path().filename().string()};
            if (name.rfind(prefix, 0) == 0)
                names.push_back(name);
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    void expectNoSidecars(const fs::path& path)
    {
        EXPECT(!fs::exists(sidecarPathFor(path, "-wal")));
        EXPECT(!fs::exists(sidecarPathFor(path, "-shm")));
        EXPECT(!fs::exists(sidecarPathFor(path, "-journal")));
    }

    std::string reopenedDisplayName(const fs::path& path, const int expectedVersion)
    {
        ProfileDatabase reopened {path.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(reopened.isResolved());
        if (!reopened.isResolved())
            return {};
        EXPECT(reopened.schemaVersion() == expectedVersion);
        return text(reopened.handle(), "SELECT display_name FROM profile_meta");
    }

    bool insertOverrideBlob(sqlite3* db, const std::string& sha256, const std::string& content)
    {
        const char* sql {"INSERT INTO override_blobs (sha256, content) VALUES (?, ?)"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, sha256.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_blob(statement, 2, content.data(), static_cast<int>(content.size()),
                          SQLITE_TRANSIENT);
        const bool ok {sqlite3_step(statement) == SQLITE_DONE};
        sqlite3_finalize(statement);
        return ok;
    }

    bool replaceInPlace(const std::string& path, const std::string& from, const std::string& to)
    {
        if (from.empty() || from.size() != to.size())
            return false;
        const std::string bytes {readFileBytes(path)};
        const std::size_t position {bytes.find(from)};
        if (position == std::string::npos)
            return false;
        std::fstream file {path, std::ios::binary | std::ios::in | std::ios::out};
        if (!file)
            return false;
        file.seekp(static_cast<std::streamoff>(position));
        file.write(to.data(), static_cast<std::streamsize>(to.size()));
        const bool ok {file.good()};
        file.close();
        return ok;
    }

    bool corruptPageContaining(const std::string& path, const std::string& marker)
    {
        const std::string bytes {readFileBytes(path)};
        const std::size_t position {bytes.find(marker)};
        if (position == std::string::npos || bytes.size() < 100)
            return false;
        std::uint32_t pageSize {
            (static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[16])) << 8) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[17]))};
        if (pageSize == 1)
            pageSize = 65536;
        if (pageSize < 512)
            return false;
        const std::size_t page {position / pageSize + 1};
        const std::size_t offset {(page - 1) * pageSize};
        if (page <= 1 || offset + 64 > bytes.size())
            return false;
        std::fstream file {path, std::ios::binary | std::ios::in | std::ios::out};
        if (!file)
            return false;
        file.seekp(static_cast<std::streamoff>(offset));
        const std::string damage(64, '\xFF');
        file.write(damage.data(), static_cast<std::streamsize>(damage.size()));
        const bool ok {file.good()};
        file.close();
        return ok;
    }
#endif
} // namespace

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
TEST_CASE(snapshotIncludesWalOnlyRowsRevisionsAndPreservesSource)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-wal"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    std::string error {"stale"};

    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        FixedClock clock;
        RevisionStore revisions {database, clock, 50};
        EXPECT(revisions
                   .commitScope(RevisionScopeType::profileMeta, std::string(), RevisionSource::ui,
                                "profile metadata", "wal-profile", materializeProfileMeta)
                   .status == CommitStatus::committed);
        EXPECT(revisions
                   .commitScope(RevisionScopeType::uiSettings, std::string(), RevisionSource::ui,
                                "first theme", "wal-dark", materializeUiTheme)
                   .status == CommitStatus::committed);
        EXPECT(revisions
                   .commitScope(RevisionScopeType::gamePrefs, "snes:game:Game.sfc",
                                RevisionSource::ui, "first sort", "wal-sort", materializeGamePref)
                   .status == CommitStatus::committed);
        const CommitResult last {revisions.commitScope(RevisionScopeType::uiSettings, std::string(),
                                                       RevisionSource::ui, "final theme",
                                                       "wal-only-final", materializeUiTheme)};
        EXPECT(last.status == CommitStatus::committed);
        EXPECT(last.revId == 4);

        // The last writes are committed only to the WAL; the main file has not been checkpointed.
        EXPECT(text(database.handle(), "PRAGMA journal_mode") == "wal");
        EXPECT(fs::exists(sidecarPathFor(path, "-wal")));
        EXPECT(fs::file_size(sidecarPathFor(path, "-wal")) > 0);

        const unsigned int sourceMode {fileMode(path)};
        const std::string sourceBytes {readFileBytes(path)};
        const std::string walBytes {readFileBytes(sidecarPathFor(path, "-wal"))};

        EXPECT(createPreUpgradeSnapshot(database.handle(), database.path(),
                                        ProfileDatabase::kSchemaVersion, error));
        EXPECT(error.empty());

        // The source connection, file bytes, WAL bytes and mode are unchanged; its version and
        // journal mode are still intact.
        EXPECT(text(database.handle(), "PRAGMA journal_mode") == "wal");
        EXPECT(integer(database.handle(), "PRAGMA user_version") ==
               ProfileDatabase::kSchemaVersion);
        EXPECT(fileMode(path) == sourceMode);
        EXPECT(readFileBytes(path) == sourceBytes);
        EXPECT(fs::exists(sidecarPathFor(path, "-wal")));
        EXPECT(readFileBytes(sidecarPathFor(path, "-wal")) == walBytes);
        EXPECT(text(database.handle(), "SELECT value_text FROM ui_settings WHERE key = 'theme'") ==
               "wal-only-final");

        const fs::path target {targetPathFor(path)};
        EXPECT(fs::exists(target));
        EXPECT(fileMode(target) == 0600);
        expectNoSidecars(target);
        EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    }

    // Independently reopened original still contains the materialized rows, revision heads and
    // WAL-committed value.
    {
        RawDatabase original;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, original));
        if (original.db != nullptr) {
            EXPECT(integer(original.db, "PRAGMA user_version") == ProfileDatabase::kSchemaVersion);
            EXPECT(text(original.db, "SELECT display_name FROM profile_meta") == "WAL Profile");
            EXPECT(text(original.db, "SELECT value_text FROM ui_settings WHERE key = 'theme'") ==
                   "wal-only-final");
            EXPECT(integer(original.db, "SELECT active_rev_id FROM scope_heads WHERE scope_type = "
                                        "'ui_settings'") == 4);
            EXPECT(integer(original.db, "SELECT count(*) FROM revisions") == 4);
            EXPECT(closeCleanly(original, path));
        }
    }

    // Independently reopened published snapshot has the WAL-only value, original rows and heads.
    {
        ProfileDatabase snapshot {targetPathFor(path).string(),
                                  ProfileDatabase::OpenMode::readOnly};
        EXPECT(snapshot.isResolved());
        if (!snapshot.isResolved())
            return;
        EXPECT(snapshot.schemaVersion() == ProfileDatabase::kSchemaVersion);
        sqlite3* handle {snapshot.handle()};
        EXPECT(integer(handle, "PRAGMA user_version") == ProfileDatabase::kSchemaVersion);
        EXPECT(text(handle, "SELECT display_name FROM profile_meta") == "WAL Profile");
        EXPECT(text(handle, "SELECT value_text FROM ui_settings WHERE key = 'theme'") ==
               "wal-only-final");
        EXPECT(text(handle, "SELECT collectionsortname FROM game_prefs WHERE system = 'snes' AND "
                            "record_path = 'Game.sfc'") == "wal-sort");
        EXPECT(integer(handle, "SELECT count(*) FROM revisions") == 4);
        EXPECT(integer(handle,
                       "SELECT active_rev_id FROM scope_heads WHERE scope_type = 'ui_settings'") ==
               4);
        EXPECT(integer(handle,
                       "SELECT active_rev_id FROM scope_heads WHERE scope_type = 'game_prefs' AND "
                       "scope_key = 'snes:game:Game.sfc'") == 3);
        EXPECT(text(handle, "SELECT payload_json FROM revisions WHERE rev_id = 4") ==
               "wal-only-final");
        EXPECT(text(handle, "SELECT label FROM revisions WHERE rev_id = 4").empty());
        EXPECT(integer(handle, "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND "
                               "name = 'user_presets'") == 1);
    }
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    expectNoSidecars(targetPathFor(path));
}

TEST_CASE(snapshotHistoricalV1ReadOnlySourceVerifiesStartingVersion)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-v1"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    EXPECT(createHistoricalV1(path));
    std::string beforeContent;
    {
        RawDatabase seed;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, seed));
        if (seed.db == nullptr)
            return;
        EXPECT(seedHistoricalV1Rows(seed.db));
        beforeContent = contentSnapshot(seed.db);
        EXPECT(closeCleanly(seed, path));
    }
    const std::string beforeBytes {readFileBytes(path)};
    const unsigned int beforeMode {fileMode(path)};
    ProfileDatabase source {path.string(), ProfileDatabase::OpenMode::readOnly};
    EXPECT(source.isResolved());
    EXPECT(source.schemaVersion() == 1);
    if (!source.isResolved())
        return;

    std::string error {"stale"};
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), 1, error));
    EXPECT(error.empty());
    EXPECT(readFileBytes(path) == beforeBytes);
    EXPECT(fileMode(path) == beforeMode);
    expectNoSidecars(path);

    const fs::path target {targetPathFor(path)};
    EXPECT(fileMode(target) == 0600);
    expectNoSidecars(target);
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    {
        ProfileDatabase snapshot {target.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(snapshot.isResolved());
        if (!snapshot.isResolved())
            return;
        EXPECT(snapshot.schemaVersion() == 1);
        EXPECT(integer(snapshot.handle(), "PRAGMA user_version") == 1);
        EXPECT(text(snapshot.handle(), "SELECT display_name FROM profile_meta") == "Historical");
        EXPECT(integer(snapshot.handle(), "SELECT count(*) FROM sqlite_master WHERE name = "
                                          "'user_presets'") == 0);
        EXPECT(contentSnapshot(snapshot.handle()) == beforeContent);
    }

    // A wrong starting version is rejected and leaves the published snapshot untouched.
    const std::string targetBytes {readFileBytes(target)};
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(), 2, error));
    EXPECT(error.find("failed schema verification") != std::string::npos ||
           error.find("schema version") != std::string::npos);
    EXPECT(readFileBytes(target) == targetBytes);
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
}

TEST_CASE(snapshotReplacesStaleSameVersionSnapshot)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-replace"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "First"));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());

    const fs::path target {targetPathFor(path)};
    const std::string firstBytes {readFileBytes(target)};
    EXPECT(fileMode(target) == 0600);
    EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "First");

    // A row change at the same schema version must replace, not retain, the stale copy.
    EXPECT(upsertProfileMeta(source.handle(), "Second"));
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    EXPECT(readFileBytes(target) != firstBytes);
    EXPECT(fileMode(target) == 0600);
    EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "Second");
    expectNoSidecars(target);
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
}

TEST_CASE(snapshotRejectsUnsafePathsSymlinksNonregularTargetsAndSidecars)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-unsafe"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "Source"));
    const fs::path target {targetPathFor(path)};

    // A symlink target is refused without following or damaging its victim.
    const fs::path victim {root / "victim.txt"};
    EXPECT(writeFileBytes(victim, "victim bytes"));
    fs::create_symlink(victim, target);
    std::string error;
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error));
    EXPECT(error.find("symlink") != std::string::npos);
    EXPECT(readFileBytes(victim) == "victim bytes");
    EXPECT(fs::is_symlink(target));
    std::error_code linkError;
    const fs::path linkTarget {fs::read_symlink(target, linkError)};
    EXPECT(!linkError);
    if (!linkError)
        EXPECT(linkTarget == victim);
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    fs::remove(target);

    // A nonregular target directory is refused and its contents are untouched.
    fs::create_directory(target);
    EXPECT(writeFileBytes(target / "keep.txt", "keep"));
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error));
    EXPECT(error.find("not a regular file") != std::string::npos);
    EXPECT(readFileBytes(target / "keep.txt") == "keep");
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    fs::remove_all(target);

    // Existing target and conflicting sidecar are both preserved on refusal.
    EXPECT(writeFileBytes(target, "prior snapshot"));
    EXPECT(writeFileBytes(sidecarPathFor(target, "-wal"), "unrelated sidecar"));
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error));
    EXPECT(error.find("sidecar") != std::string::npos);
    EXPECT(readFileBytes(target) == "prior snapshot");
    EXPECT(readFileBytes(sidecarPathFor(target, "-wal")) == "unrelated sidecar");
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    fs::remove(sidecarPathFor(target, "-wal"));
    fs::remove(target);

    // An unsafe path with a dot component is refused without creating a target.
    const fs::path unsafeDirectory {root / "unsafe"};
    fs::create_directories(unsafeDirectory);
    const std::string unsafePath {unsafeDirectory.string() + "/./profile.db"};
    ProfileDatabase unsafeSource {unsafePath};
    EXPECT(unsafeSource.isResolved());
    if (unsafeSource.isResolved()) {
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(unsafeSource.handle(), unsafeSource.path(),
                                         ProfileDatabase::kSchemaVersion, error));
        EXPECT(error.find("unsafe component") != std::string::npos);
        EXPECT(!fs::exists(unsafeDirectory / "profile.db.pre-upgrade"));
        EXPECT(temporarySnapshotFiles(unsafeDirectory, "profile.db").empty());
    }

    // A source path that becomes a symlink after opening is refused.
    const fs::path movedPath {root / "moved.db"};
    fs::rename(path, movedPath);
    const std::string movedBytes {readFileBytes(movedPath)};
    fs::create_symlink(movedPath, path);
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error));
    EXPECT(error.find("symlink") != std::string::npos);
    EXPECT(fs::is_symlink(path));
    EXPECT(readFileBytes(movedPath) == movedBytes);
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
}

TEST_CASE(snapshotFailureInjectionPreservesPriorSnapshotAndCleansTemporaryFiles)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-failure"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "First"));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());

    const fs::path target {targetPathFor(path)};
    const std::string priorBytes {readFileBytes(target)};
    EXPECT(upsertProfileMeta(source.handle(), "Second"));
    const std::string baseName {path.filename().string()};

    // Backup failure.
    {
        ProfileSnapshot::TestHooks hooks;
        hooks.afterBackupStep = [](const int) { return false; };
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        EXPECT(error.find("backup") != std::string::npos);
        EXPECT(readFileBytes(target) == priorBytes);
        EXPECT(temporarySnapshotFiles(root, baseName).empty());
    }

    // Verification failure: wrong starting version in the closed copy.
    {
        ProfileSnapshot::TestHooks hooks;
        hooks.beforeVerification = [&](const std::string& temporaryPath) {
            RawDatabase raw;
            EXPECT(openRaw(temporaryPath, SQLITE_OPEN_READWRITE, raw));
            if (raw.db != nullptr) {
                EXPECT(execute(raw.db, "PRAGMA user_version = 1"));
                EXPECT(closeCleanly(raw, temporaryPath));
            }
        };
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        EXPECT(error.find("schema version 1") != std::string::npos);
        EXPECT(error.find("expected 2") != std::string::npos);
        EXPECT(readFileBytes(target) == priorBytes);
        EXPECT(temporarySnapshotFiles(root, baseName).empty());
    }

    // Verification failure: malformed/corrupt closed copy.
    {
        ProfileSnapshot::TestHooks hooks;
        hooks.beforeVerification = [&](const std::string& temporaryPath) {
            EXPECT(writeFileBytes(temporaryPath, "not a sqlite database"));
        };
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        EXPECT(error.find("failed schema verification") != std::string::npos);
        EXPECT(readFileBytes(target) == priorBytes);
        EXPECT(temporarySnapshotFiles(root, baseName).empty());
    }

    // Prepublication failure.
    {
        ProfileSnapshot::TestHooks hooks;
        hooks.beforePublication = [](const std::string&) { return false; };
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        EXPECT(error.find("publication") != std::string::npos);
        EXPECT(readFileBytes(target) == priorBytes);
        EXPECT(temporarySnapshotFiles(root, baseName).empty());
    }

    // Postpublication failure keeps the verified new snapshot and reports the failure.
    {
        ProfileSnapshot::TestHooks hooks;
        hooks.afterPublication = [](const std::string&) { return false; };
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        EXPECT(error.find("published") != std::string::npos);
        EXPECT(error.find("durability") != std::string::npos);
        EXPECT(readFileBytes(target) != priorBytes);
        EXPECT(fileMode(target) == 0600);
        EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "Second");
        EXPECT(temporarySnapshotFiles(root, baseName).empty());
        expectNoSidecars(target);
    }
}

TEST_CASE(snapshotRestartsOnConcurrentWriterAndPreservesCommittedValue)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-writer"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "Concurrent"));
    EXPECT(execute(source.handle(), "INSERT INTO ui_settings (key, value_type, value_text) "
                                    "VALUES ('theme', 'string', 'before-writer')"));
    EXPECT(
        execute(source.handle(),
                "INSERT INTO override_blobs (sha256, content) VALUES ('large', zeroblob(131072))"));

    bool writerTriggered {false};
    bool writerSucceeded {false};
    ProfileSnapshot::TestHooks hooks;
    hooks.afterBackupStep = [&](const int stepStatus) {
        if (!writerTriggered && stepStatus == SQLITE_OK) {
            writerTriggered = true;
            RawDatabase writer;
            if (openRaw(path, SQLITE_OPEN_READWRITE, writer)) {
                EXPECT(execute(writer.db, "PRAGMA busy_timeout = 5000"));
                writerSucceeded =
                    execute(writer.db, "UPDATE ui_settings SET value_text = 'writer-updated' "
                                       "WHERE key = 'theme'");
                writer.close();
            }
        }
        return true;
    };

    std::string error {"stale"};
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error, &hooks));
    EXPECT(error.empty());
    EXPECT(writerTriggered);
    EXPECT(writerSucceeded);
    EXPECT(text(source.handle(), "SELECT value_text FROM ui_settings WHERE key = 'theme'") ==
           "writer-updated");
    const fs::path target {targetPathFor(path)};
    EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "Concurrent");
    {
        ProfileDatabase snapshot {target.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(snapshot.isResolved());
        if (snapshot.isResolved()) {
            EXPECT(
                text(snapshot.handle(), "SELECT value_text FROM ui_settings WHERE key = 'theme'") ==
                "writer-updated");
            EXPECT(integer(snapshot.handle(), "SELECT length(content) FROM override_blobs "
                                              "WHERE sha256 = 'large'") == 131072);
        }
    }
    EXPECT(fileMode(target) == 0600);
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    expectNoSidecars(target);
}

TEST_CASE(snapshotFailsWithinBoundWhenDestinationIsLocked)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-lock"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "Locked"));

    bool hookCalled {false};
    RawDatabase lockHandle;
    ProfileSnapshot::TestHooks hooks;
    hooks.backupTimeout = std::chrono::milliseconds {200};
    hooks.beforeBackup = [&](const std::string& temporaryPath) {
        hookCalled = true;
        EXPECT(openRaw(temporaryPath, SQLITE_OPEN_READWRITE, lockHandle));
        if (lockHandle.db != nullptr) {
            EXPECT(execute(lockHandle.db, "BEGIN EXCLUSIVE"));
            EXPECT(execute(lockHandle.db, "CREATE TABLE blocker (id INTEGER)"));
        }
    };

    std::string error {"stale"};
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(hookCalled);
    EXPECT(error.find("busy") != std::string::npos || error.find("locked") != std::string::npos ||
           error.find("timed out") != std::string::npos);
    if (lockHandle.db != nullptr) {
        EXPECT(execute(lockHandle.db, "ROLLBACK"));
        lockHandle.close();
    }
    EXPECT(!fs::exists(targetPathFor(path)));
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    EXPECT(text(source.handle(), "SELECT display_name FROM profile_meta") == "Locked");
}

TEST_CASE(snapshotFailsWhenRepeatedWritesPreventBackupCompletion)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-repeat"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "Repeated"));
    EXPECT(execute(source.handle(), "INSERT INTO ui_settings (key, value_type, value_text) "
                                    "VALUES ('theme', 'string', 'initial')"));
    EXPECT(execute(source.handle(), "INSERT INTO override_blobs (sha256, content) VALUES ('large', "
                                    "zeroblob(131072))"));

    int writes {0};
    ProfileSnapshot::TestHooks hooks;
    hooks.afterBackupStep = [&](const int stepStatus) {
        if (stepStatus == SQLITE_OK) {
            RawDatabase writer;
            if (openRaw(path, SQLITE_OPEN_READWRITE, writer)) {
                EXPECT(execute(writer.db, "PRAGMA busy_timeout = 5000"));
                if (execute(writer.db, "UPDATE ui_settings SET value_text = hex(randomblob(4)) "
                                       "WHERE key = 'theme'")) {
                    ++writes;
                }
                writer.close();
            }
        }
        return true;
    };

    std::string error {"stale"};
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(writes > 0);
    EXPECT(error.find("changed repeatedly") != std::string::npos ||
           error.find("no progress") != std::string::npos ||
           error.find("timed out") != std::string::npos);
    EXPECT(!fs::exists(targetPathFor(path)));
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
}

TEST_CASE(snapshotRejectsSubstitutedCopyAndUnsafeParentDirectory)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-substitute"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "First"));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    const fs::path target {targetPathFor(path)};
    const std::string priorBytes {readFileBytes(target)};

    // A substituted regular 0600 copy after verification must not be published, and cleanup
    // must leave the unrelated replacement file alone.
    const fs::path substitutePath {root / "substitute.db"};
    {
        ProfileDatabase substitute {substitutePath.string()};
        EXPECT(substitute.isResolved());
        EXPECT(upsertProfileMeta(substitute.handle(), "Substitute"));
        std::string checkpointError;
        EXPECT(substitute.checkpointTruncate(checkpointError));
    }
    EXPECT(!fs::exists(sidecarPathFor(substitutePath, "-wal")));
    const std::string substituteBytes {readFileBytes(substitutePath)};
    std::string substitutedTempPath;
    ProfileSnapshot::TestHooks hooks;
    hooks.beforePublication = [&](const std::string& temporaryPath) {
        substitutedTempPath = temporaryPath;
        fs::remove(temporaryPath);
        EXPECT(fs::copy_file(substitutePath, temporaryPath));
        fs::permissions(temporaryPath, fs::perms::owner_read | fs::perms::owner_write,
                        fs::perm_options::replace);
        return true;
    };
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(error.find("replaced") != std::string::npos ||
           error.find("owned") != std::string::npos ||
           error.find("not the owned") != std::string::npos);
    EXPECT(readFileBytes(target) == priorBytes);
    EXPECT(!substitutedTempPath.empty());
    if (!substitutedTempPath.empty()) {
        EXPECT(fs::exists(substitutedTempPath));
        EXPECT(readFileBytes(substitutedTempPath) == substituteBytes);
        EXPECT(fileMode(substitutedTempPath) == 0600);
    }

    // A symlinked parent directory in the database path is refused before any target or private
    // sibling is created in the real directory.
    const fs::path realParent {root / "real-parent"};
    const fs::path linkedParent {root / "linked-parent"};
    fs::create_directories(realParent);
    const fs::path realDatabase {realParent / "profile.db"};
    ProfileDatabase parentSource {realDatabase.string()};
    EXPECT(parentSource.isResolved());
    if (parentSource.isResolved()) {
        EXPECT(upsertProfileMeta(parentSource.handle(), "Parent"));
        EXPECT(writeFileBytes(realParent / "keep.txt", "keep"));
        fs::create_directory_symlink(realParent, linkedParent);
        const std::string linkedDatabasePath {linkedParent.string() + "/profile.db"};
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(parentSource.handle(), linkedDatabasePath,
                                         ProfileDatabase::kSchemaVersion, error));
        EXPECT(error.find("symlink") != std::string::npos ||
               error.find("unsafe directory") != std::string::npos);
        EXPECT(!fs::exists(realParent / "profile.db.pre-upgrade"));
        EXPECT(readFileBytes(realParent / "keep.txt") == "keep");
        EXPECT(temporarySnapshotFiles(realParent, "profile.db").empty());
        EXPECT(fs::is_symlink(linkedParent));
    }
}

TEST_CASE(snapshotRejectsIntegrityFailureAfterSchemaVerification)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-integrity"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "Integrity"));
    const std::string marker {"INTEGRITY-MARKER-0123456789"};
    EXPECT(
        insertOverrideBlob(source.handle(), "integrity-marker", marker + std::string(8000, 'A')));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    const fs::path target {targetPathFor(path)};
    const std::string priorBytes {readFileBytes(target)};
    EXPECT(upsertProfileMeta(source.handle(), "Second"));

    bool corrupted {false};
    ProfileSnapshot::TestHooks hooks;
    hooks.beforeVerification = [&](const std::string& temporaryPath) {
        corrupted = corruptPageContaining(temporaryPath, marker);
    };
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(corrupted);
    EXPECT(error.find("integrity") != std::string::npos);
    EXPECT(error.find("failed schema verification") == std::string::npos);
    EXPECT(readFileBytes(target) == priorBytes);
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    expectNoSidecars(target);
}

TEST_CASE(snapshotRejectsInPlaceModificationAfterVerification)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-inplace"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "First"));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    const fs::path target {targetPathFor(path)};
    const std::string priorBytes {readFileBytes(target)};
    EXPECT(upsertProfileMeta(source.handle(), "Second"));

    bool modified {false};
    ProfileSnapshot::TestHooks hooks;
    hooks.beforePublication = [&](const std::string& temporaryPath) {
        modified = replaceInPlace(temporaryPath, "Second", "Tamper");
        return true;
    };
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(modified);
    EXPECT(error.find("changed after verification") != std::string::npos);
    EXPECT(readFileBytes(target) == priorBytes);
    EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "First");
    EXPECT(temporarySnapshotFiles(root, path.filename().string()).empty());
    expectNoSidecars(target);
}

TEST_CASE(snapshotPreservesSeparatelyCreatedSidecarOnConflict)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-sidecar"};
    const fs::path root {directory.path()};
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "First"));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    const fs::path target {targetPathFor(path)};
    const std::string priorBytes {readFileBytes(target)};
    EXPECT(upsertProfileMeta(source.handle(), "Second"));

    fs::path createdSidecar;
    struct stat before {};
    bool sidecarCreated {false};
    ProfileSnapshot::TestHooks hooks;
    hooks.beforeVerification = [&](const std::string& temporaryPath) {
        createdSidecar = sidecarPathFor(temporaryPath, "-wal");
        const std::string payload {"independently created sidecar"};
        EXPECT(writeFileBytes(createdSidecar, payload));
        EXPECT(fileMode(createdSidecar) == 0644);
        EXPECT(::lstat(createdSidecar.c_str(), &before) == 0);
        sidecarCreated = true;
    };
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(sidecarCreated);
    EXPECT(error.find("sidecar") != std::string::npos);
    EXPECT(readFileBytes(target) == priorBytes);
    struct stat after {};
    EXPECT(::lstat(createdSidecar.c_str(), &after) == 0);
    EXPECT(after.st_dev == before.st_dev);
    EXPECT(after.st_ino == before.st_ino);
    EXPECT(readFileBytes(createdSidecar) == "independently created sidecar");
    EXPECT(fileMode(createdSidecar) == 0644);
    const std::vector<std::string> leftoverTemps {
        temporarySnapshotFiles(root, path.filename().string())};
    EXPECT(leftoverTemps.size() == 1);
    if (leftoverTemps.size() == 1)
        EXPECT(leftoverTemps[0] == createdSidecar.filename().string());
}

TEST_CASE(snapshotHonorsFinalDirectoryPermissionPolicy)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-dir-mode"};
    const fs::path root {directory.path()};
    EXPECT(::chmod(root.c_str(), 0750) == 0);
    EXPECT(fileMode(root) == 0750);
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "First"));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    const fs::path target {targetPathFor(path)};
    EXPECT(fileMode(target) == 0600);
    const std::string priorBytes {readFileBytes(target)};
    EXPECT(upsertProfileMeta(source.handle(), "Second"));
    const std::string sourceBytes {readFileBytes(path)};
    const std::string baseName {path.filename().string()};

    // Group-only write, other-write and sticky writable directories are refused before staging.
    for (const unsigned int rawMode : {0770u, 0752u, 01777u, 01770u}) {
        EXPECT(::chmod(root.c_str(), static_cast<mode_t>(rawMode)) == 0);
        bool stagingSeen {false};
        ProfileSnapshot::TestHooks hooks;
        hooks.beforeDestinationOpen = [&](const std::string&) { stagingSeen = true; };
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        EXPECT(error.find("directory") != std::string::npos);
        EXPECT(!stagingSeen);
        EXPECT(readFileBytes(target) == priorBytes);
        EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "First");
        EXPECT(readFileBytes(path) == sourceBytes);
        EXPECT(text(source.handle(), "SELECT display_name FROM profile_meta") == "Second");
        EXPECT(temporarySnapshotFiles(root, baseName).empty());
        expectNoSidecars(target);
    }

    // The bare-filename form checks the same final directory descriptor.
    {
        EXPECT(::chmod(root.c_str(), 0770) == 0);
        bool stagingSeen {false};
        ProfileSnapshot::TestHooks hooks;
        hooks.beforeDestinationOpen = [&](const std::string&) { stagingSeen = true; };
        const fs::path originalCwd {fs::current_path()};
        fs::current_path(root);
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), "profile.db",
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        fs::current_path(originalCwd);
        EXPECT(error.find("directory") != std::string::npos);
        EXPECT(!stagingSeen);
        EXPECT(readFileBytes(target) == priorBytes);
        EXPECT(readFileBytes(path) == sourceBytes);
        EXPECT(temporarySnapshotFiles(root, baseName).empty());
    }

    // A 0750 directory succeeds without changing its mode.
    EXPECT(::chmod(root.c_str(), 0750) == 0);
    error = "stale";
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    EXPECT(fileMode(root) == 0750);
    EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "Second");
    EXPECT(temporarySnapshotFiles(root, baseName).empty());
    expectNoSidecars(target);

    // An unsafe permission change before publication is refused before renameat.
    const std::string secondPriorBytes {readFileBytes(target)};
    EXPECT(upsertProfileMeta(source.handle(), "Third"));
    const std::string thirdSourceBytes {readFileBytes(path)};
    bool changedMode {false};
    ProfileSnapshot::TestHooks hooks;
    hooks.beforePublication = [&](const std::string&) {
        changedMode = ::chmod(root.c_str(), 0770) == 0;
        return true;
    };
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(changedMode);
    EXPECT(error.find("directory") != std::string::npos);
    EXPECT(readFileBytes(target) == secondPriorBytes);
    EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "Second");
    EXPECT(readFileBytes(path) == thirdSourceBytes);
    EXPECT(text(source.handle(), "SELECT display_name FROM profile_meta") == "Third");
    EXPECT(temporarySnapshotFiles(root, baseName).empty());
    expectNoSidecars(target);
    EXPECT(::chmod(root.c_str(), 0750) == 0);
}

TEST_CASE(snapshotDirectoryPredicateChecksOwnershipAndWriteBits)
{
    const uid_t effectiveUid {::geteuid()};
    struct stat status {};
    status.st_uid = effectiveUid;
    for (const unsigned int rawMode : {0700u, 0750u, 0755u, 01750u}) {
        status.st_mode = static_cast<mode_t>(S_IFDIR | rawMode);
        EXPECT(ProfileSnapshot::isTrustedSnapshotDirectory(status, effectiveUid));
    }
    for (const unsigned int rawMode : {0770u, 0752u, 01777u, 01770u}) {
        status.st_mode = static_cast<mode_t>(S_IFDIR | rawMode);
        EXPECT(!ProfileSnapshot::isTrustedSnapshotDirectory(status, effectiveUid));
    }
    status.st_mode = static_cast<mode_t>(S_IFDIR | 0750);
    status.st_uid = static_cast<uid_t>(effectiveUid == 0 ? 1 : effectiveUid + 1);
    EXPECT(!ProfileSnapshot::isTrustedSnapshotDirectory(status, effectiveUid));
    status.st_uid = effectiveUid;
    status.st_mode = static_cast<mode_t>(S_IFREG | 0750);
    EXPECT(!ProfileSnapshot::isTrustedSnapshotDirectory(status, effectiveUid));
    status.st_mode = static_cast<mode_t>(S_IFLNK | 0750);
    EXPECT(!ProfileSnapshot::isTrustedSnapshotDirectory(status, effectiveUid));
}

TEST_CASE(snapshotRejectsLateTemporarySidecarsAtPublication)
{
    for (const char* suffix : {"-wal", "-shm", "-journal"}) {
        ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-late-sidecar"};
        const fs::path root {directory.path()};
        EXPECT(::chmod(root.c_str(), 0750) == 0);
        const fs::path path {root / "profile.db"};
        ProfileDatabase source {path.string()};
        EXPECT(source.isResolved());
        if (!source.isResolved())
            return;
        EXPECT(upsertProfileMeta(source.handle(), "First"));
        std::string error;
        EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(),
                                        ProfileDatabase::kSchemaVersion, error));
        EXPECT(error.empty());
        const fs::path target {targetPathFor(path)};
        const std::string priorBytes {readFileBytes(target)};
        EXPECT(upsertProfileMeta(source.handle(), "Second"));
        const std::string sourceBytes {readFileBytes(path)};
        const fs::path sourceWal {sidecarPathFor(path, "-wal")};
        const bool hadSourceWal {fs::exists(sourceWal)};
        const std::string sourceWalBytes {hadSourceWal ? readFileBytes(sourceWal) : std::string()};

        const std::string payload {std::string {"late sidecar "} + suffix};
        fs::path injectedSidecar;
        std::string temporaryMainPath;
        struct stat before {};
        bool injected {false};
        ProfileSnapshot::TestHooks hooks;
        hooks.beforePublication = [&](const std::string& temporaryPath) {
            temporaryMainPath = temporaryPath;
            injectedSidecar = sidecarPathFor(temporaryPath, suffix);
            EXPECT(writeFileBytes(injectedSidecar, payload));
            EXPECT(fileMode(injectedSidecar) == 0644);
            EXPECT(::lstat(injectedSidecar.c_str(), &before) == 0);
            injected = true;
            return true;
        };
        error = "stale";
        EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                         ProfileDatabase::kSchemaVersion, error, &hooks));
        EXPECT(injected);
        EXPECT(error.find("sidecar") != std::string::npos);
        EXPECT(readFileBytes(target) == priorBytes);
        EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "First");
        EXPECT(readFileBytes(path) == sourceBytes);
        EXPECT(fs::exists(sourceWal) == hadSourceWal);
        if (hadSourceWal)
            EXPECT(readFileBytes(sourceWal) == sourceWalBytes);
        EXPECT(text(source.handle(), "SELECT display_name FROM profile_meta") == "Second");
        struct stat after {};
        EXPECT(::lstat(injectedSidecar.c_str(), &after) == 0);
        EXPECT(after.st_dev == before.st_dev);
        EXPECT(after.st_ino == before.st_ino);
        EXPECT(readFileBytes(injectedSidecar) == payload);
        EXPECT(fileMode(injectedSidecar) == 0644);
        EXPECT(!temporaryMainPath.empty());
        if (!temporaryMainPath.empty())
            EXPECT(!fs::exists(temporaryMainPath));
        const std::vector<std::string> leftovers {
            temporarySnapshotFiles(root, path.filename().string())};
        EXPECT(leftovers.size() == 1);
        if (leftovers.size() == 1)
            EXPECT(leftovers[0] == injectedSidecar.filename().string());
        expectNoSidecars(target);
    }
}

TEST_CASE(snapshotRejectsTemporarySidecarBeforeOpeningDestination)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-snapshot-preopen-sidecar"};
    const fs::path root {directory.path()};
    EXPECT(::chmod(root.c_str(), 0750) == 0);
    const fs::path path {root / "profile.db"};
    ProfileDatabase source {path.string()};
    EXPECT(source.isResolved());
    if (!source.isResolved())
        return;
    EXPECT(upsertProfileMeta(source.handle(), "First"));
    std::string error;
    EXPECT(createPreUpgradeSnapshot(source.handle(), source.path(), ProfileDatabase::kSchemaVersion,
                                    error));
    EXPECT(error.empty());
    const fs::path target {targetPathFor(path)};
    const std::string priorBytes {readFileBytes(target)};
    EXPECT(upsertProfileMeta(source.handle(), "Second"));
    const std::string sourceBytes {readFileBytes(path)};
    const fs::path sourceWal {sidecarPathFor(path, "-wal")};
    const bool hadSourceWal {fs::exists(sourceWal)};
    const std::string sourceWalBytes {hadSourceWal ? readFileBytes(sourceWal) : std::string()};

    const std::string payload {"preexisting conflicting wal sidecar"};
    fs::path injectedSidecar;
    std::string temporaryMainPath;
    struct stat before {};
    bool injected {false};
    ProfileSnapshot::TestHooks hooks;
    hooks.beforeDestinationOpen = [&](const std::string& temporaryPath) {
        temporaryMainPath = temporaryPath;
        injectedSidecar = sidecarPathFor(temporaryPath, "-wal");
        EXPECT(writeFileBytes(injectedSidecar, payload));
        EXPECT(fileMode(injectedSidecar) == 0644);
        EXPECT(::lstat(injectedSidecar.c_str(), &before) == 0);
        injected = true;
    };
    error = "stale";
    EXPECT(!createPreUpgradeSnapshot(source.handle(), source.path(),
                                     ProfileDatabase::kSchemaVersion, error, &hooks));
    EXPECT(injected);
    EXPECT(error.find("sidecar") != std::string::npos);
    EXPECT(readFileBytes(target) == priorBytes);
    EXPECT(reopenedDisplayName(target, ProfileDatabase::kSchemaVersion) == "First");
    EXPECT(readFileBytes(path) == sourceBytes);
    EXPECT(fs::exists(sourceWal) == hadSourceWal);
    if (hadSourceWal)
        EXPECT(readFileBytes(sourceWal) == sourceWalBytes);
    EXPECT(text(source.handle(), "SELECT display_name FROM profile_meta") == "Second");
    struct stat after {};
    EXPECT(::lstat(injectedSidecar.c_str(), &after) == 0);
    EXPECT(after.st_dev == before.st_dev);
    EXPECT(after.st_ino == before.st_ino);
    EXPECT(readFileBytes(injectedSidecar) == payload);
    EXPECT(fileMode(injectedSidecar) == 0644);
    EXPECT(!temporaryMainPath.empty());
    if (!temporaryMainPath.empty())
        EXPECT(!fs::exists(temporaryMainPath));
    const std::vector<std::string> leftovers {
        temporarySnapshotFiles(root, path.filename().string())};
    EXPECT(leftovers.size() == 1);
    if (leftovers.size() == 1)
        EXPECT(leftovers[0] == injectedSidecar.filename().string());
    expectNoSidecars(target);
}
#endif
