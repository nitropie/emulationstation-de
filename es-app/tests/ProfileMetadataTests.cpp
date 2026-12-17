//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileMetadataTests.cpp
//
//  Test cases for the SQLite-backed profile metadata: id matching, name validation, unknown
//  avatars, the read-only chooser connection and unusable databases. The SQLite profile has no
//  backup files; legacy JSON recovery is handled offline by es-de-migration.
//

#include "TestHarness.h"

#include "profiles/AvatarManifest.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileStateFile.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sProfileA {"bbb35f7a-a579-4721-8510-2f777c27225a"};

    std::string testData(const std::string& name)
    {
        std::ifstream file {fs::path {ES_APP_TEST_DATA_DIR} / "profile" / name};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    std::string readFile(const fs::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    void writeFile(const fs::path& path, const std::string& contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << contents;
    }

    std::string nameWithLength(const std::string& unit, const std::size_t count)
    {
        std::string name;
        for (std::size_t index {0}; index < count; ++index)
            name += unit;
        return name;
    }

    bool execute(sqlite3* db, const std::string& sql)
    {
        return sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    }
} // namespace

TEST_CASE(unknownAvatarDisplaysDefaultAndIsKept)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-meta-avatar")};
    const fs::path database {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(database, sProfileA, "David",
                                                           "future-avatar"));

    const fs::path manifestPath {directory / "avatars.json"};
    writeFile(manifestPath, testData("avatars.json"));
    std::string manifestError;
    const auto manifest {ProfileAvatars::Manifest::load(
        manifestPath.string(), ProfileState::systemFileOperations(), manifestError)};
    EXPECT(manifest.has_value());

    ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(database).string(),
                              sProfileA, ProfileState::systemFileOperations()};
    EXPECT(metadata.isResolved());
    EXPECT(metadata.loadErrors().empty());
    EXPECT(metadata.displayName() == "David");
    EXPECT(metadata.avatarId() == "future-avatar");
    EXPECT(metadata.displayedAvatar(*manifest) == "fox");

    // The chooser connection is read-only.
    std::string error;
    EXPECT(!metadata.setDisplayName("David II", error));
    EXPECT(!error.empty());
    EXPECT(!metadata.hasPendingWrites());
}

TEST_CASE(invalidNamesAreRejected)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-meta-names")};
    const fs::path database {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(database, sProfileA, "David"));

    ProfileDatabase db {database.string()};
    EXPECT(db.isResolved());
    ProfileDatabaseTestSupport::FixedClock clock;
    RevisionStore revisions {db, clock};
    ProfileMetadata metadata {sProfileA, db, revisions};
    EXPECT(metadata.isResolved());

    const std::string longName {nameWithLength("a", 33)};
    const std::string controlName {std::string {"bad"} + '\n' + "name"};

    const std::vector<std::string> rejected {"",       "   ",       "\t \n",
                                             longName, controlName, nameWithLength("\xC3\xA9", 33)};

    for (const std::string& name : rejected) {
        std::string error;
        EXPECT(!metadata.setDisplayName(name, error));
        EXPECT(!error.empty());
        EXPECT(!metadata.hasPendingWrites());
        EXPECT(metadata.displayName() == "David");
    }

    std::string error;
    EXPECT(metadata.setDisplayName(nameWithLength("\xC3\xA9", 32), error));
    EXPECT(error.empty());
    EXPECT(metadata.hasPendingWrites());
}

TEST_CASE(namesAreTrimmed)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-meta-trim")};
    const fs::path database {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(database, sProfileA, "David"));

    ProfileDatabase db {database.string()};
    ProfileDatabaseTestSupport::FixedClock clock;
    RevisionStore revisions {db, clock};
    ProfileMetadata metadata {sProfileA, db, revisions};

    std::string error;
    EXPECT(metadata.setDisplayName("  David  ", error));
    EXPECT(error.empty());
    EXPECT(metadata.displayName() == "David");
    EXPECT(!metadata.hasPendingWrites());
    EXPECT(metadata.flush().status == ProfileState::FlushStatus::nothingToDo);
}

TEST_CASE(mismatchedIdIsUnresolved)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-meta-id")};
    const fs::path database {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(database, sProfileA));

    ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(database).string(),
                              "3f6c2a6e-0e8a-4c5b-9d0a-6f8f0e3b1c2d",
                              ProfileState::systemFileOperations()};
    EXPECT(!metadata.isResolved());
    EXPECT(!metadata.loadErrors().empty());
    if (!metadata.loadErrors().empty()) {
        EXPECT(metadata.loadErrors().front().find("does not match the profile directory") !=
               std::string::npos);
    }
    EXPECT(metadata.flush().status == ProfileState::FlushStatus::failure);
}

TEST_CASE(writeFailureKeepsOldRowAndDirtyState)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-meta-fail")};
    const fs::path database {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(database, sProfileA, "David"));

    ProfileDatabase db {database.string()};
    ProfileDatabaseTestSupport::FixedClock clock;
    RevisionStore revisions {db, clock};
    ProfileMetadata metadata {sProfileA, db, revisions};

    std::string error;
    EXPECT(metadata.setDisplayName("David II", error));

    // A fixture-only trigger injects the write failure deterministically, without chmod or uid.
    EXPECT(execute(db.handle(), "CREATE TRIGGER fail_profile_meta BEFORE INSERT ON profile_meta "
                                "BEGIN SELECT RAISE(ABORT, 'injected profile_meta failure'); END"));

    const ProfileState::FlushResult result {metadata.flush()};
    EXPECT(result.status == ProfileState::FlushStatus::failure);
    EXPECT(!result.reason.empty());
    EXPECT(metadata.hasPendingWrites());
    EXPECT(ProfileDatabaseTestSupport::execute(db.handle(),
                                               std::string {"DROP TRIGGER fail_profile_meta"}));

    // The row is unchanged until the retry succeeds.
    {
        sqlite3_stmt* statement {nullptr};
        EXPECT(sqlite3_prepare_v2(db.handle(), "SELECT display_name FROM profile_meta", -1,
                                  &statement, nullptr) == SQLITE_OK);
        std::string name;
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* text {sqlite3_column_text(statement, 0)};
            name = text != nullptr ? reinterpret_cast<const char*>(text) : "";
        }
        sqlite3_finalize(statement);
        EXPECT(name == "David");
    }

    EXPECT(metadata.flush().status == ProfileState::FlushStatus::success);
    EXPECT(!metadata.hasPendingWrites());
    {
        sqlite3_stmt* statement {nullptr};
        EXPECT(sqlite3_prepare_v2(db.handle(), "SELECT display_name FROM profile_meta", -1,
                                  &statement, nullptr) == SQLITE_OK);
        std::string name;
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* text {sqlite3_column_text(statement, 0)};
            name = text != nullptr ? reinterpret_cast<const char*>(text) : "";
        }
        sqlite3_finalize(statement);
        EXPECT(name == "David II");
    }
}

TEST_CASE(missingCorruptTooNewAndRowlessMetadataAreUnresolved)
{
    const fs::path directory {ProfileDatabaseTestSupport::makeTempDirectory("es-de-meta-bad")};

    // Missing database: unresolved and no file created.
    const fs::path missing {directory / "missing.db"};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(missing).string(),
                                  sProfileA, ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
        EXPECT(metadata.flush().status == ProfileState::FlushStatus::failure);
    }
    EXPECT(!fs::exists(missing));

    // Corrupt bytes stay untouched.
    const fs::path corrupt {directory / "corrupt.db"};
    writeFile(corrupt, "not a sqlite database\n");
    const std::string corruptBytes {readFile(corrupt)};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(corrupt).string(),
                                  sProfileA, ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
    }
    EXPECT(readFile(corrupt) == corruptBytes);

    // A newer schema stays untouched.
    const fs::path newer {directory / "newer.db"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(newer, sProfileA));
    {
        sqlite3* db {nullptr};
        EXPECT(sqlite3_open_v2(newer.string().c_str(), &db,
                               SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOFOLLOW, nullptr) == SQLITE_OK);
        EXPECT(execute(db, "PRAGMA user_version = 3"));
        sqlite3_close(db);
    }
    const std::string newerBytes {readFile(newer)};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(newer).string(),
                                  sProfileA, ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
    }
    EXPECT(readFile(newer) == newerBytes);

    // A valid v1 database without a profile_meta row is unresolved and not seeded.
    const fs::path rowless {directory / "rowless.db"};
    {
        ProfileDatabase db {rowless.string()};
        EXPECT(db.isResolved());
    }
    const std::string rowlessBytes {readFile(rowless)};
    EXPECT(!rowlessBytes.empty());
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(rowless).string(),
                                  sProfileA, ProfileState::systemFileOperations()};
        EXPECT(!metadata.isResolved());
        EXPECT(!metadata.loadErrors().empty());
        EXPECT(metadata.loadErrors().front().find("no profile metadata row") != std::string::npos);
    }
    EXPECT(readFile(rowless) == rowlessBytes);
}

TEST_CASE(readOnlyV1MetadataReadsProfileRowWithoutMigration)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-meta-v1"};
    const fs::path directory {tempDirectory.path()};
    const fs::path database {directory / "profile.db"};
    EXPECT(ProfileDatabaseTestSupport::createHistoricalV1(database));
    std::string beforeContent;
    {
        ProfileDatabaseTestSupport::RawDatabase seed;
        EXPECT(ProfileDatabaseTestSupport::openRaw(database, SQLITE_OPEN_READWRITE, seed));
        if (seed.db == nullptr)
            return;
        EXPECT(ProfileDatabaseTestSupport::seedHistoricalV1Rows(seed.db));
        beforeContent = ProfileDatabaseTestSupport::contentSnapshot(seed.db);
        EXPECT(!beforeContent.empty());
        EXPECT(ProfileDatabaseTestSupport::closeCleanly(seed, database));
    }
    const std::string beforeBytes {ProfileDatabaseTestSupport::readFileBytes(database)};
    {
        ProfileMetadata metadata {ProfileDatabaseTestSupport::metadataPathFor(database).string(),
                                  "profile-id", ProfileState::systemFileOperations()};
        EXPECT(metadata.isResolved());
        EXPECT(metadata.loadErrors().empty());
        EXPECT(metadata.displayName() == "Historical");
        EXPECT(metadata.avatarId() == "fox");
        std::string error;
        EXPECT(!metadata.setDisplayName("Changed", error));
        EXPECT(!error.empty());
        EXPECT(!metadata.hasPendingWrites());
    }
    EXPECT(ProfileDatabaseTestSupport::readFileBytes(database) == beforeBytes);
    EXPECT(!fs::exists(database.string() + "-wal"));
    EXPECT(!fs::exists(database.string() + "-shm"));
    EXPECT(!fs::exists(database.string() + "-journal"));

    ProfileDatabaseTestSupport::RawDatabase verify;
    EXPECT(ProfileDatabaseTestSupport::openRaw(database, SQLITE_OPEN_READWRITE, verify));
    if (verify.db != nullptr) {
        EXPECT(ProfileDatabaseTestSupport::integer(verify.db, "PRAGMA user_version") == 1);
        EXPECT(ProfileDatabaseTestSupport::contentSnapshot(verify.db) == beforeContent);
        EXPECT(ProfileDatabaseTestSupport::integer(
                   verify.db, "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") ==
               0);
        EXPECT(ProfileDatabaseTestSupport::closeCleanly(verify, database));
    }
}
