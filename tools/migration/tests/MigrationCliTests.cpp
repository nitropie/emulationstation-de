//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  MigrationCliTests.cpp
//
//  Exercises the actual es-de-migration executable on fresh staging, verifies the staged
//  database independently through the read-only ProfileDatabase path, and checks missing
//  metadata refusal.
//

#include "TestHarness.h"

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileSchema.h"

#include <sqlite3.h>

#if defined(__linux__)
#include <sys/stat.h>
#include <sys/wait.h>
#endif

#include <fcntl.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sProfileId {"bbb35f7a-a579-4721-8510-2f777c27225a"};
    constexpr const char* sCreatedAt {"2026-11-29T12:34:56Z"};

    fs::path dataDir() { return fs::path {MIGRATION_TEST_DATA_DIR} / "profile-db"; }

    struct CliFixture {
        fs::path root;
        fs::path profile;
        fs::path appdata;
        fs::path staging;

        explicit CliFixture(const std::string& name)
        {
            static int counter {0};
            root = fs::temp_directory_path() /
                   ("es-de-migration-cli-" + name + "-" + std::to_string(++counter));
            fs::remove_all(root);
            profile = root / sProfileId;
            appdata = profile / "home" / "ES-DE";
            staging = root / "staging";
            fs::create_directories(appdata);
            fs::create_directories(staging);
        }

        ~CliFixture() { fs::remove_all(root); }

        void copyFixture(const std::string& name)
        {
            const fs::path source {dataDir() / name};
            for (const fs::directory_entry& entry : fs::recursive_directory_iterator(source)) {
                const fs::path relative {fs::relative(entry.path(), source)};
                const std::string first {*relative.begin()};
                const fs::path target {(first == "profile-state" || first == "settings") ?
                                           appdata / relative :
                                           profile / relative};
                if (entry.is_directory())
                    fs::create_directories(target);
                else
                    fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing);
            }
        }

        void writeRequest()
        {
            std::ofstream request {staging / "request.json"};
            request << "{\"schema\":\"nitropie.profile-db-request\",\"version\":1,"
                       "\"profileId\":\""
                    << sProfileId << "\",\"profilesRoot\":\"" << root.string()
                    << "\",\"metadataPath\":\"" << (profile / "profile.json").string()
                    << "\",\"appdataPath\":\"" << appdata.string() << "\",\"databasePath\":\""
                    << (profile / "profile.db").string() << "\",\"bundlePath\":\""
                    << (profile / "bundle.json").string() << "\",\"createdAt\":\"" << sCreatedAt
                    << "\"}";
        }

        std::string report() const
        {
            std::ifstream file {staging / "report.json"};
            return {std::istreambuf_iterator<char> {file}, std::istreambuf_iterator<char> {}};
        }
    };

    std::string text(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        std::string value;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK &&
            sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            if (column != nullptr)
                value = reinterpret_cast<const char*>(column);
        }
        sqlite3_finalize(statement);
        return value;
    }

    long long integer(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        long long value {-1};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) == SQLITE_OK &&
            sqlite3_step(statement) == SQLITE_ROW)
            value = sqlite3_column_int64(statement, 0);
        sqlite3_finalize(statement);
        return value;
    }

    bool contains(const std::string& text, const std::string& needle)
    {
        return text.find(needle) != std::string::npos;
    }

#if defined(__linux__)
    int runMigrationBinary(const std::vector<std::string>& arguments)
    {
        std::vector<std::string> full {std::string {MIGRATION_TEST_EXECUTABLE}};
        full.insert(full.end(), arguments.begin(), arguments.end());
        std::vector<char*> argv;
        argv.reserve(full.size() + 1);
        for (std::string& argument : full)
            argv.push_back(argument.data());
        argv.push_back(nullptr);
        const pid_t child {::fork()};
        if (child < 0)
            return -1;
        if (child == 0) {
            ::execv(full[0].c_str(), argv.data());
            ::_exit(127);
        }
        int status {0};
        if (::waitpid(child, &status, 0) != child)
            return -1;
        if (WIFEXITED(status))
            return WEXITSTATUS(status);
        return -1;
    }
#endif
} // namespace

TEST_CASE(migrationCliActualBinaryBuildsFreshStagingAndVerifiesReadOnly)
{
#if defined(__linux__)
    CliFixture fixture {"builds"};
    fixture.copyFixture("full");
    fixture.writeRequest();
    EXPECT(!fs::exists(fixture.staging / "profile.db"));
    const int stagingFd {::open(fixture.staging.c_str(), O_RDONLY | O_DIRECTORY)};
    EXPECT(stagingFd >= 0);
    if (stagingFd < 0)
        return;
    const int exitCode {runMigrationBinary(
        {"profile-db", "--staging-fd", std::to_string(stagingFd), "--request", "request.json"})};
    ::close(stagingFd);
    EXPECT(exitCode == 0);
    EXPECT(fs::exists(fixture.staging / "profile.db"));
    EXPECT(fs::exists(fixture.staging / "report.json"));
    EXPECT(contains(fixture.report(), "\"result\":\"ok\""));
    EXPECT(!fs::exists(fixture.staging / "profile.db.failed"));
    EXPECT(!fs::exists(fixture.staging / "profile.db.pre-upgrade"));
    for (const char* suffix : {"-wal", "-shm", "-journal"}) {
        EXPECT(!fs::exists(fixture.staging / (std::string {"profile.db"} + suffix)));
        EXPECT(!fs::exists(fixture.staging / (std::string {"profile.db.pre-upgrade"} + suffix)));
    }
    for (const fs::directory_entry& entry : fs::directory_iterator(fixture.staging)) {
        const std::string name {entry.path().filename().string()};
        EXPECT(name == "request.json" || name == "profile.db" || name == "report.json");
        EXPECT(name.find(".pre-upgrade") == std::string::npos);
    }

    {
        ProfileDatabase readOnly {fixture.staging / "profile.db",
                                  ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.error().empty());
        EXPECT(readOnly.schemaVersion() == 2);
        EXPECT(readOnly.handle() != nullptr);
        if (readOnly.handle() != nullptr) {
            int validatedVersion {-1};
            std::string error {"stale"};
            EXPECT(ProfileSchema::validateDatabase(readOnly.handle(), validatedVersion, error));
            EXPECT(validatedVersion == 2);
            EXPECT(error.empty());
            error = "stale";
            EXPECT(ProfileSchema::validateShape(readOnly.handle(), 2, error));
            EXPECT(error.empty());
            EXPECT(integer(readOnly.handle(), "PRAGMA user_version") == 2);
            EXPECT(text(readOnly.handle(), "SELECT display_name FROM profile_meta") == "Dávid");
            EXPECT(text(readOnly.handle(), "SELECT avatar_id FROM profile_meta") == "wolf");
            EXPECT(integer(readOnly.handle(), "SELECT count(*) FROM play_status") == 4);
            EXPECT(integer(readOnly.handle(),
                           "SELECT playcount FROM play_status WHERE system = 'snes' AND "
                           "record_path = 'First Game (USA).sfc'") == 7);
            EXPECT(integer(readOnly.handle(),
                           "SELECT favorite FROM play_status WHERE system = 'snes' AND "
                           "record_path = 'First Game (USA).sfc'") == 1);
            EXPECT(integer(readOnly.handle(), "SELECT count(*) FROM game_prefs") == 3);
            EXPECT(integer(readOnly.handle(), "SELECT count(*) FROM user_presets") == 0);
            EXPECT(text(readOnly.handle(),
                        "SELECT summary FROM revisions WHERE scope_type = 'ui_settings'") ==
                   "Migrated from Phase 1 files");
        }
    }

    const int bundleCode {runMigrationBinary(
        {"validate-bundle", "--bundle", (fixture.profile / "bundle.json").string()})};
    EXPECT(bundleCode == 0);
#endif
}

TEST_CASE(migrationCliActualBinaryMissingMetadataFailsClosed)
{
#if defined(__linux__)
    CliFixture fixture {"missing-metadata"};
    fixture.copyFixture("full");
    fs::remove(fixture.profile / "profile.json");
    fixture.writeRequest();
    const int stagingFd {::open(fixture.staging.c_str(), O_RDONLY | O_DIRECTORY)};
    EXPECT(stagingFd >= 0);
    if (stagingFd < 0)
        return;
    const int exitCode {runMigrationBinary(
        {"profile-db", "--staging-fd", std::to_string(stagingFd), "--request", "request.json"})};
    ::close(stagingFd);
    EXPECT(exitCode == 2);
    EXPECT(!fs::exists(fixture.staging / "profile.db"));
    EXPECT(fs::exists(fixture.staging / "report.json"));
    EXPECT(contains(fixture.report(), "profile.json"));
    EXPECT(contains(fixture.report(), "\"exitCode\":2"));
    EXPECT(!fs::exists(fixture.staging / "profile.db.pre-upgrade"));
    for (const char* suffix : {"-wal", "-shm", "-journal"})
        EXPECT(!fs::exists(fixture.staging / (std::string {"profile.db"} + suffix)));
#endif
}
