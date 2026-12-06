//  SPDX-License-Identifier: MIT
//
//  Tests for the zp2.4a profile-db migration and validate-bundle.
//

#include "TestHarness.h"

#include "MigrationProfile.h"

#include <rapidjson/document.h>
#include "Settings.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/RevisionStore.h"

#include <sqlite3.h>

#include <cstdio>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sProfileId {"bbb35f7a-a579-4721-8510-2f777c27225a"};
    constexpr const char* sCreatedAt {"2026-11-29T12:34:56Z"};

    std::string dataDir()
    {
        return std::string {MIGRATION_TEST_DATA_DIR} + "/profile-db";
    }

    struct Fixture {
        fs::path root;
        fs::path profile;
        fs::path appdata;
        fs::path staging;
        int stagingFd {-1};

        explicit Fixture(const std::string& name)
        {
            static int counter {0};
            root = fs::temp_directory_path() /
                   ("es-de-migration-profile-" + name + "-" + std::to_string(++counter));
            fs::remove_all(root);
            profile = root / sProfileId;
            appdata = profile / "home" / "ES-DE";
            staging = root / "staging";
            fs::create_directories(appdata);
            fs::create_directories(staging);
            fs::permissions(staging, fs::perms::owner_all,
                            fs::perm_options::replace);
            stagingFd = ::open(staging.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        }

        ~Fixture()
        {
            if (stagingFd >= 0)
                ::close(stagingFd);
            fs::remove_all(root);
        }

        void copyFixture(const std::string& name)
        {
            const fs::path source {fs::path {dataDir()} / name};
            for (const fs::directory_entry& entry : fs::recursive_directory_iterator(source)) {
                const fs::path relative {fs::relative(entry.path(), source)};
                const std::string first {*relative.begin()};
                const fs::path target {
                    (first == "profile-state" || first == "settings") ? appdata / relative
                                                                      : profile / relative};
                if (entry.is_directory())
                    fs::create_directories(target);
                else
                    fs::copy_file(entry.path(), target,
                                  fs::copy_options::overwrite_existing);
            }
        }

        void writeRequest(const std::string& name = "request.json")
        {
            std::ofstream request {staging / name};
            request << "{\"schema\":\"nitropie.profile-db-request\",\"version\":1,"
                       "\"profileId\":\"" << sProfileId << "\","
                       "\"profilesRoot\":\"" << root.string() << "\","
                       "\"metadataPath\":\"" << (profile / "profile.json").string() << "\","
                       "\"appdataPath\":\"" << appdata.string() << "\","
                       "\"databasePath\":\"" << (profile / "profile.db").string() << "\","
                       "\"bundlePath\":\"" << (profile / "bundle.json").string() << "\","
                       "\"createdAt\":\"" << sCreatedAt << "\"}";
        }

        int run(const MigrationProfile::Hooks& hooks = {})
        {
            return MigrationProfile::runProfileDb(stagingFd, "request.json", hooks);
        }

        std::string report()
        {
            std::ifstream file {staging / "report.json"};
            return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        }

        bool dbExists() const { return fs::exists(staging / "profile.db"); }
        bool failedExists() const { return fs::exists(staging / "profile.db.failed"); }
        bool reportExists() const { return fs::exists(staging / "report.json"); }
    };

    void writeFile(const fs::path& path, const std::string& text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path};
        file << text;
    }

    std::string readFileText(const fs::path& path)
    {
        std::ifstream file {path};
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

    sqlite3* openDb(const fs::path& path)
    {
        sqlite3* db {nullptr};
        if (sqlite3_open_v2(path.string().c_str(), &db, SQLITE_OPEN_READONLY, nullptr) !=
            SQLITE_OK) {
            if (db)
                sqlite3_close(db);
            return nullptr;
        }
        return db;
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

    bool contains(const std::string& text, const std::string& needle)
    {
        return text.find(needle) != std::string::npos;
    }

    std::string sha256(const fs::path& path)
    {
        return ProfileRevision::sha256Hex(readFileText(path));
    }

    std::string expectedUiPayload()
    {
        return "{\"DefaultSortOrder\":{\"type\":\"string\",\"value\":\"release date, "
               "ascending\"},\"FoldersOnTop\":{\"type\":\"bool\",\"value\":\"false\"},"
               "\"FutureSetting\":{\"type\":\"string\",\"value\":\"future\"},"
               "\"ScreensaverTimer\":{\"type\":\"int\",\"value\":\"1234\"},"
               "\"SystemStatusEthernet\":{\"type\":\"bool\",\"value\":\"false\"},"
               "\"Theme\":{\"type\":\"string\",\"value\":\"custom-theme\"}}";
    }
} // namespace

TEST_CASE(profileDbConvertsTheFullPhaseOneProfile)
{
    Fixture fixture {"full"};
    fixture.copyFixture("full");
    fixture.writeRequest();
    EXPECT(fixture.stagingFd >= 0);
    EXPECT(fixture.run() == 0);
    EXPECT(fixture.dbExists());
    EXPECT(fixture.reportExists());
    EXPECT(contains(fixture.report(), "\"result\":\"ok\""));
    EXPECT(!fixture.failedExists());
    EXPECT(!fs::exists(fixture.staging / "profile.db-wal"));
    EXPECT(!fs::exists(fixture.staging / "profile.db-shm"));
    EXPECT(!fs::exists(fixture.staging / "profile.db-journal"));

    sqlite3* db {openDb(fixture.staging / "profile.db")};
    EXPECT(db != nullptr);
    if (db == nullptr)
        return;

    EXPECT(integer(db, "SELECT count(*) FROM profile_meta") == 1);
    EXPECT(text(db, "SELECT display_name FROM profile_meta") == "Dávid");
    EXPECT(text(db, "SELECT avatar_id FROM profile_meta") == "wolf");

    EXPECT(integer(db, "SELECT count(*) FROM play_status") == 4);
    EXPECT(integer(db, "SELECT favorite FROM play_status WHERE system='snes' AND "
                       "record_type='game' AND record_path='First Game (USA).sfc'") == 1);
    EXPECT(integer(db, "SELECT playcount FROM play_status WHERE system='snes' AND "
                       "record_path='First Game (USA).sfc'") == 7);
    EXPECT(text(db, "SELECT lastplayed FROM play_status WHERE system='snes' AND "
                    "record_path='First Game (USA).sfc'") == "20240102T030405");
    EXPECT(integer(db, "SELECT completed FROM play_status WHERE system='snes' AND "
                       "record_path='Second Game (USA).sfc'") == 1);
    EXPECT(integer(db, "SELECT playtime_sec FROM play_status WHERE system='snes' AND "
                       "record_path='Second Game (USA).sfc'") == 1800);

    EXPECT(integer(db, "SELECT count(*) FROM game_prefs") == 3);
    EXPECT(text(db, "SELECT altemulator FROM game_prefs WHERE system='snes' AND "
                    "record_path='First Game (USA).sfc'") == "Snes9x - Old");
    EXPECT(integer(db, "SELECT hidden FROM game_prefs WHERE system='snes' AND "
                       "record_path='Hacks/Snes Hack.sfc'") == 1);
    EXPECT(integer(db, "SELECT hidemetadata FROM game_prefs WHERE system='genesis' AND "
                       "record_path='Sonic.smd'") == 1);
    EXPECT(text(db, "SELECT controller FROM game_prefs WHERE system='genesis' AND "
                    "record_path='Sonic.smd'") == "pad");

    EXPECT(integer(db, "SELECT count(*) FROM system_prefs") == 2);
    EXPECT(text(db, "SELECT alternative_emulator FROM system_prefs WHERE system='snes'") ==
           "Snes9x - Current");
    EXPECT(integer(db, "SELECT launch_on_other_screen FROM system_prefs WHERE "
                       "system='snes'") == 0);

    EXPECT(integer(db, "SELECT count(*) FROM revisions WHERE scope_type='profile_meta'") == 1);
    EXPECT(integer(db, "SELECT count(*) FROM revisions WHERE scope_type='game_prefs'") == 3);
    EXPECT(integer(db, "SELECT count(*) FROM revisions WHERE scope_type='system_prefs'") == 2);
    EXPECT(integer(db, "SELECT count(*) FROM revisions WHERE scope_type='ui_settings'") == 1);
    EXPECT(text(db, "SELECT source FROM revisions WHERE scope_type='ui_settings'") ==
           "migration");
    EXPECT(text(db, "SELECT summary FROM revisions WHERE scope_type='ui_settings'") ==
           "Migrated from Phase 1 files");
    EXPECT(text(db, "SELECT created_at FROM revisions WHERE scope_type='ui_settings'") ==
           sCreatedAt);
    EXPECT(text(db, "SELECT payload_json FROM revisions WHERE scope_type='ui_settings'") ==
           expectedUiPayload());
    EXPECT(integer(db, "SELECT count(*) FROM scope_heads") == 7);

    // The warning list: two policy keys, two skipped keys, the type mismatch, the unknown key and
    // the duplicated name.
    const std::string report {fixture.report()};
    for (const char* expected : {"\"key\":\"ROMDirectory\"", "\"key\":\"UIMode\"",
                                 "\"key\":\"Debug\"", "\"key\":\"ApplicationRelease\"",
                                 "\"key\":\"ShowHiddenGames\"", "\"key\":\"FutureSetting\"",
                                 "\"key\":\"Theme\""})
        EXPECT(contains(report, expected));

    sqlite3_close(db);
}

TEST_CASE(profileDbMetadataOnlyLeavesUiWithoutAHead)
{
    Fixture fixture {"metadata"};
    fixture.copyFixture("metadata-only");
    fixture.writeRequest();
    EXPECT(fixture.run() == 0);
    sqlite3* db {openDb(fixture.staging / "profile.db")};
    EXPECT(db != nullptr);
    if (db != nullptr) {
        EXPECT(integer(db, "SELECT count(*) FROM profile_meta") == 1);
        EXPECT(integer(db, "SELECT count(*) FROM revisions WHERE scope_type='ui_settings'") == 0);
        EXPECT(integer(db, "SELECT count(*) FROM scope_heads WHERE scope_type='ui_settings'") ==
               0);
        EXPECT(integer(db, "SELECT count(*) FROM ui_settings") == 0);
        EXPECT(integer(db, "SELECT count(*) FROM play_status") == 0);
        sqlite3_close(db);
    }
}

TEST_CASE(profileDbSeedOnlyUsesTheBundleMetadataSeed)
{
    Fixture fixture {"seed"};
    fixture.copyFixture("seed-only");
    fixture.writeRequest();
    EXPECT(fixture.run() == 0);
    sqlite3* db {openDb(fixture.staging / "profile.db")};
    EXPECT(db != nullptr);
    if (db != nullptr) {
        EXPECT(text(db, "SELECT display_name FROM profile_meta") == "Seed Name");
        EXPECT(text(db, "SELECT avatar_id FROM profile_meta") == "cat");
        EXPECT(integer(db, "SELECT count(*) FROM revisions") == 1);
        EXPECT(text(db, "SELECT source FROM revisions") == "seed");
        EXPECT(text(db, "SELECT summary FROM revisions") == "Initial profile seed");
        EXPECT(text(db, "SELECT created_at FROM revisions") == sCreatedAt);
        sqlite3_close(db);
    }
}

TEST_CASE(profileDbRefusesCorruptMetadataWithABackup)
{
    Fixture fixture {"metadata-bak"};
    fixture.copyFixture("metadata-only");
    writeFile(fixture.profile / "profile.json", "{not json");
    writeFile(fixture.profile / "profile.json.bak", readFileText(
        fs::path {dataDir()} / "metadata-only" / "profile.json"));
    fixture.writeRequest();
    EXPECT(fixture.run() == 2);
    EXPECT(!fixture.dbExists());
    EXPECT(fixture.reportExists());
    EXPECT(contains(fixture.report(), "backup exists"));
    EXPECT(contains(fixture.report(), "\"exitCode\":2"));
}

TEST_CASE(profileDbRefusesCorruptStateWithABackup)
{
    Fixture fixture {"state-bak"};
    fixture.copyFixture("full");
    writeFile(fixture.appdata / "profile-state" / "snes.json", "{not json");
    writeFile(fixture.appdata / "profile-state" / "snes.json.bak",
              readFileText(fs::path {dataDir()} / "full" / "profile-state" / "snes.json"));
    fixture.writeRequest();
    EXPECT(fixture.run() == 2);
    EXPECT(!fixture.dbExists());
    EXPECT(contains(fixture.report(), "backup exists"));
}

TEST_CASE(profileDbRefusesUnrepresentableStateAndListsEveryOccurrence)
{
    Fixture fixture {"unrepresentable"};
    fixture.copyFixture("metadata-only");
    writeFile(fixture.appdata / "profile-state" / "snes.json",
              "{\"schema\":\"nitropie.profile-state\",\"version\":1,\"system\":\"snes\","
              "\"unknownTop\":1,\"entries\":[{\"type\":\"game\",\"path\":\"A.sfc\","
              "\"extraKey\":true,\"fields\":{\"favorite\":true,\"playcount\":\"7\"}}]}");
    fixture.writeRequest();
    EXPECT(fixture.run() == 2);
    EXPECT(!fixture.dbExists());
    const std::string report {fixture.report()};
    EXPECT(contains(report, "unknownTop"));
    EXPECT(contains(report, "extraKey"));
    EXPECT(contains(report, "playcount"));
}

TEST_CASE(profileDbRefusesMetadataIdMismatch)
{
    Fixture fixture {"id-mismatch"};
    fixture.copyFixture("metadata-only");
    writeFile(fixture.profile / "profile.json",
              "{\"schema\":\"nitropie.profile\",\"version\":1,\"id\":\"other\","
              "\"displayName\":\"D\",\"avatar\":\"dog\"}");
    fixture.writeRequest();
    EXPECT(fixture.run() == 2);
    EXPECT(!fixture.dbExists());
    EXPECT(contains(fixture.report(), "does not match the profile directory"));
}

TEST_CASE(profileDbRefusesAnExistingDatabasePath)
{
    Fixture fixture {"db-exists"};
    fixture.copyFixture("metadata-only");
    writeFile(fixture.profile / "profile.db", "x");
    fixture.writeRequest();
    EXPECT(fixture.run() == 2);
    EXPECT(contains(fixture.report(), "databasePath already exists"));
}

TEST_CASE(profileDbRefusesNonEmptyStagingAndWritesNothing)
{
    Fixture fixture {"staging"};
    fixture.copyFixture("metadata-only");
    fixture.writeRequest();
    writeFile(fixture.staging / "leftover", "x");
    std::vector<std::string> before;
    for (const fs::directory_entry& entry : fs::directory_iterator(fixture.staging))
        before.push_back(entry.path().filename().string());
    EXPECT(fixture.run() == 2);
    EXPECT(!fixture.reportExists());
    std::vector<std::string> after;
    for (const fs::directory_entry& entry : fs::directory_iterator(fixture.staging))
        after.push_back(entry.path().filename().string());
    EXPECT(before == after);
}

TEST_CASE(profileDbRefusesASymlinkedRequest)
{
    Fixture fixture {"request-symlink"};
    fixture.copyFixture("metadata-only");
    writeFile(fixture.root / "real-request.json", "{}");
    fs::create_symlink(fixture.root / "real-request.json", fixture.staging / "request.json");
    EXPECT(MigrationProfile::runProfileDb(fixture.stagingFd, "request.json") == 2);
    EXPECT(!fixture.reportExists());
}

TEST_CASE(profileDbRefusesAnIntermediateSymlink)
{
    Fixture fixture {"intermediate-symlink"};
    fixture.copyFixture("full");
    const fs::path home {fixture.profile / "home"};
    const fs::path moved {fixture.root / "moved-home"};
    fs::rename(home, moved);
    fs::create_symlink(moved, home);
    fixture.writeRequest();
    EXPECT(fixture.run() == 2);
    EXPECT(!fixture.dbExists());
}

TEST_CASE(profileDbRefusesAFifoMetadataWithoutBlocking)
{
    Fixture fixture {"fifo"};
    fixture.copyFixture("metadata-only");
    fs::remove(fixture.profile / "profile.json");
    EXPECT(::mkfifo((fixture.profile / "profile.json").c_str(), 0600) == 0);
    fixture.writeRequest();
    EXPECT(fixture.run() == 2);
    EXPECT(!fixture.dbExists());
}

TEST_CASE(profileDbRefusesAnOversizedRequest)
{
    Fixture fixture {"request-cap"};
    std::ofstream request {fixture.staging / "request.json"};
    request << std::string(65u << 10, 'x');
    request.close();
    EXPECT(MigrationProfile::runProfileDb(fixture.stagingFd, "request.json") == 2);
    EXPECT(fixture.reportExists());
}

TEST_CASE(profileDbStagingOnlyAndDeterministic)
{
    Fixture fixture {"determinism"};
    fixture.copyFixture("full");
    fixture.writeRequest();
    EXPECT(fixture.run() == 0);
    const std::string dbSha {sha256(fixture.staging / "profile.db")};
    const std::string reportSha {sha256(fixture.staging / "report.json")};

    const fs::path secondStaging {fixture.root / "staging-2"};
    fs::create_directories(secondStaging);
    fs::permissions(secondStaging, fs::perms::owner_all, fs::perm_options::replace);
    fs::copy_file(fixture.staging / "request.json", secondStaging / "request.json");
    const int secondFd {::open(secondStaging.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    EXPECT(secondFd >= 0);
    EXPECT(MigrationProfile::runProfileDb(secondFd, "request.json") == 0);
    ::close(secondFd);
    EXPECT(sha256(secondStaging / "profile.db") == dbSha);
    EXPECT(sha256(secondStaging / "report.json") == reportSha);

    // No output outside staging.
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(fixture.profile)) {
        EXPECT(entry.path().filename() != "profile.db");
        EXPECT(entry.path().filename() != "report.json");
    }
}

TEST_CASE(profileDbExitOneInjectsFailures)
{
    for (const char* kind : {"build", "checkpoint", "sidecar", "verify"}) {
        Fixture fixture {std::string {"exit1-"} + kind};
        fixture.copyFixture("metadata-only");
        fixture.writeRequest();
        MigrationProfile::Hooks hooks;
        const std::string which {kind};
        if (which == "build")
            hooks.failBuild = []() { return true; };
        else if (which == "checkpoint")
            hooks.failCheckpoint = []() { return true; };
        else if (which == "sidecar")
            hooks.leaveSidecar = []() { return true; };
        else
            hooks.failVerify = []() { return true; };
        EXPECT(fixture.run(hooks) == 1);
        EXPECT(fixture.failedExists());
        EXPECT(fixture.reportExists());
        EXPECT(contains(fixture.report(), "\"exitCode\":1"));
        EXPECT(!fixture.dbExists());
    }
}

TEST_CASE(profileDbNoOpProof)
{
    Fixture fixture {"noop"};
    fixture.copyFixture("full");
    fixture.writeRequest();
    EXPECT(fixture.run() == 0);

    // Copy the staged DB to a temp profile and run the runtime stores on it.
    const fs::path runtimeProfile {fixture.root / "runtime"};
    fs::create_directories(runtimeProfile);
    fs::copy_file(fixture.staging / "profile.db", runtimeProfile / "profile.db");

    ProfileDatabase database {(runtimeProfile / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    RevisionStore revisions {database};
    ProfileMetadata metadata {sProfileId, database, revisions};
    EXPECT(metadata.isResolved());
    ProfileState::Session session;
    session.profileId = sProfileId;
    session.profileRoot = runtimeProfile.string();
    session.stateDirectory = (runtimeProfile / "profile-state").string();
    session.system = "snes";
    ProfileState::SqliteStore store {session, database, revisions, RevisionSource::migration,
                                     "Migrated from Phase 1 files"};
    EXPECT(store.isResolved());
    ProfileSettings::Bundle bundle;
    std::string error;
    std::string bundleBytes;
    EXPECT(ProfileSettings::readFile((fixture.profile / "bundle.json").string(), bundleBytes,
                                     error));
    EXPECT(ProfileSettings::parse(bundleBytes, sProfileId, bundle, error));

    const long long before {integer(database.handle(), "SELECT count(*) FROM revisions")};
    ProfileSettings::Store settings {database, revisions};
    EXPECT(settings.initialize(bundle, error));
    settings.installSaveHandler();
    Settings::getInstance()->setString("Theme", "custom-theme");
    Settings::getInstance()->setBool("SystemStatusEthernet", false);
    EXPECT(Settings::getInstance()->saveFile());
    EXPECT(integer(database.handle(), "SELECT count(*) FROM revisions") == before);
    EXPECT(store.flush().status == ProfileState::FlushStatus::nothingToDo);
    Settings::getInstance()->clearProfileSaveHandler();
}

TEST_CASE(profileDbMetadataOnlyFirstStartInheritsTheLiveDefaults)
{
    Fixture fixture {"noop-seed"};
    fixture.copyFixture("metadata-only");
    fixture.writeRequest();
    EXPECT(fixture.run() == 0);
    const fs::path runtimeProfile {fixture.root / "runtime-seed"};
    fs::create_directories(runtimeProfile);
    fs::copy_file(fixture.staging / "profile.db", runtimeProfile / "profile.db");

    ProfileDatabase database {(runtimeProfile / "profile.db").string()};
    EXPECT(database.isResolved());
    RevisionStore revisions {database};
    ProfileSettings::Bundle bundle;
    std::string error;
    std::string bytes;
    EXPECT(ProfileSettings::readFile((fixture.profile / "bundle.json").string(), bytes, error));
    EXPECT(ProfileSettings::parse(bytes, sProfileId, bundle, error));
    const long long revisionsBefore {
        integer(database.handle(), "SELECT count(*) FROM revisions")};
    const long long metadataBefore {integer(
        database.handle(), "SELECT count(*) FROM revisions WHERE scope_type = 'profile_meta'")};

    const auto inherit = [&](const ProfileSettings::Bundle& current, const char* expected) {
        // Start from a clean settings object so the bundle seed is the only input; this is the
        // runtime's first-start shape and keeps unrelated test values out of the payload.
        Settings::getInstance()->resetPersistableToDefaults();
        ProfileSettings::Store settings {database, revisions};
        EXPECT(settings.initialize(current, error));
        // The approved first-start contract: a metadata-only start has no ui_settings rows and
        // no ui_settings head, so every seeded value is inherited rather than written as an
        // override.
        EXPECT(integer(database.handle(), "SELECT count(*) FROM ui_settings") == 0);
        EXPECT(integer(database.handle(),
                       "SELECT count(*) FROM scope_heads WHERE scope_type = 'ui_settings' "
                       "AND scope_key = ''") == 0);
        EXPECT(integer(database.handle(), "SELECT count(*) FROM revisions") == revisionsBefore);
        EXPECT(integer(database.handle(),
                       "SELECT count(*) FROM revisions WHERE scope_type = 'profile_meta'") ==
               metadataBefore);
        EXPECT(Settings::getInstance()->getString("SaveGamelistsMode") == expected);
        EXPECT(settings.buildPayload() == "{}");
        settings.installSaveHandler();
        EXPECT(Settings::getInstance()->saveFile());
        EXPECT(integer(database.handle(), "SELECT count(*) FROM ui_settings") == 0);
        EXPECT(integer(database.handle(), "SELECT count(*) FROM revisions") == revisionsBefore);
        Settings::getInstance()->clearProfileSaveHandler();
    };

    inherit(bundle, "on exit");
    // A restart on the same database still inherits and still writes nothing.
    inherit(bundle, "on exit");
    // A later Device Default change reaches the inherited effective value without a row.
    ProfileSettings::Bundle changed {bundle};
    for (ProfileSettings::BundleEntry& entry : changed.seed) {
        if (entry.name == "SaveGamelistsMode")
            entry.value = "always";
    }
    inherit(changed, "always");
}

TEST_CASE(validateBundleAcceptsAndRefuses)
{
    Fixture fixture {"validate"};
    const fs::path valid {fixture.root / "bundle.json"};
    writeFile(valid, readFileText(fs::path {dataDir()} / "full" / "bundle.json"));
    EXPECT(MigrationProfile::runValidateBundle(valid.string(), "") == 0);

    const fs::path malformed {fixture.root / "malformed.json"};
    writeFile(malformed, "{not json");
    EXPECT(MigrationProfile::runValidateBundle(malformed.string(), "") == 2);

    const fs::path catalogPath {fixture.root / "catalog.json"};
    writeFile(catalogPath,
              "{\"version\":1,\"default\":\"" + std::string {sProfileId} +
                  "\",\"libraryRoot\":\"/L\",\"avatarManifest\":\"/A\",\"profiles\":"
                  "[{\"id\":\"" + std::string {sProfileId} +
                  "\",\"metadata\":\"/P/profile.json\",\"home\":\"/P/home\","
                  "\"appdata\":\"/P/home/ES-DE\",\"saves\":\"/P/home/saves\","
                  "\"xdgConfigHome\":\"/P/home/.config\",\"xdgDataHome\":\"/P/home/.local/share\","
                  "\"xdgStateHome\":\"/P/home/.local/state\","
                  "\"xdgCacheHome\":\"/P/home/.cache\"}]}");
    EXPECT(MigrationProfile::runValidateBundle(valid.string(), catalogPath.string()) == 0);

    const fs::path otherCatalog {fixture.root / "catalog-other.json"};
    writeFile(otherCatalog,
              "{\"version\":1,\"default\":\"11111111-1111-4111-8111-111111111111\","
              "\"libraryRoot\":\"/L\",\"avatarManifest\":\"/A\",\"profiles\":"
              "[{\"id\":\"11111111-1111-4111-8111-111111111111\","
              "\"metadata\":\"/P/profile.json\",\"home\":\"/P/home\","
              "\"appdata\":\"/P/home/ES-DE\",\"saves\":\"/P/home/saves\","
              "\"xdgConfigHome\":\"/P/home/.config\",\"xdgDataHome\":\"/P/home/.local/share\","
              "\"xdgStateHome\":\"/P/home/.local/state\","
              "\"xdgCacheHome\":\"/P/home/.cache\"}]}");
    EXPECT(MigrationProfile::runValidateBundle(valid.string(), otherCatalog.string()) == 1);
    EXPECT(MigrationProfile::runValidateBundle(malformed.string(), catalogPath.string()) == 2);
}

TEST_CASE(profileDbRefusesFifoStateAndSettings)
{
    {
        Fixture fixture {"fifo-state"};
        fixture.copyFixture("metadata-only");
        fs::create_directories(fixture.appdata / "profile-state");
        EXPECT(::mkfifo((fixture.appdata / "profile-state" / "snes.json").c_str(), 0600) == 0);
        fixture.writeRequest();
        EXPECT(fixture.run() == 2);
    }
    {
        Fixture fixture {"fifo-settings"};
        fixture.copyFixture("metadata-only");
        fs::create_directories(fixture.appdata / "settings");
        EXPECT(::mkfifo((fixture.appdata / "settings" / "es_settings.xml").c_str(), 0600) == 0);
        fixture.writeRequest();
        EXPECT(fixture.run() == 2);
    }
}

TEST_CASE(profileDbRefusesOverCapInputsAndTooManyEntries)
{
    {
        Fixture fixture {"metadata-cap"};
        fixture.copyFixture("metadata-only");
        writeFile(fixture.profile / "profile.json", std::string((64u << 10) + 1, 'x'));
        fixture.writeRequest();
        EXPECT(fixture.run() == 2);
        EXPECT(contains(fixture.report(), "cap"));
    }
    {
        Fixture fixture {"state-cap"};
        fixture.copyFixture("metadata-only");
        writeFile(fixture.appdata / "profile-state" / "snes.json",
                  std::string((16u << 20) + 1, 'x'));
        fixture.writeRequest();
        EXPECT(fixture.run() == 2);
        EXPECT(contains(fixture.report(), "cap"));
    }
    {
        Fixture fixture {"xml-cap"};
        fixture.copyFixture("metadata-only");
        writeFile(fixture.appdata / "settings" / "es_settings.xml",
                  std::string((1u << 20) + 1, 'x'));
        fixture.writeRequest();
        EXPECT(fixture.run() == 2);
        EXPECT(contains(fixture.report(), "cap"));
    }
    {
        Fixture fixture {"entries-cap"};
        fixture.copyFixture("metadata-only");
        fs::create_directories(fixture.appdata / "profile-state");
        for (int index {0}; index < 1025; ++index)
            writeFile(fixture.appdata / "profile-state" /
                          ("file" + std::to_string(index) + ".txt"), "");
        fixture.writeRequest();
        EXPECT(fixture.run() == 2);
        EXPECT(contains(fixture.report(), "1024"));
    }
}

TEST_CASE(profileDbAcceptsASymlinkedBundle)
{
    Fixture fixture {"bundle-symlink"};
    fixture.copyFixture("metadata-only");
    const fs::path real {fixture.root / "real-bundle.json"};
    fs::rename(fixture.profile / "bundle.json", real);
    fs::create_symlink(real, fixture.profile / "bundle.json");
    fixture.writeRequest();
    EXPECT(fixture.run() == 0);
}

TEST_CASE(validateBundleAcceptsASymlinkedCatalog)
{
    Fixture fixture {"catalog-symlink"};
    const fs::path bundle {fixture.root / "bundle.json"};
    writeFile(bundle, readFileText(fs::path {dataDir()} / "full" / "bundle.json"));
    const fs::path real {fixture.root / "real-catalog.json"};
    writeFile(real,
              "{\"version\":1,\"default\":\"" + std::string {sProfileId} +
                  "\",\"libraryRoot\":\"/L\",\"avatarManifest\":\"/A\",\"profiles\":"
                  "[{\"id\":\"" + std::string {sProfileId} +
                  "\",\"metadata\":\"/P/profile.json\",\"home\":\"/P/home\","
                  "\"appdata\":\"/P/home/ES-DE\",\"saves\":\"/P/home/saves\","
                  "\"xdgConfigHome\":\"/P/home/.config\",\"xdgDataHome\":\"/P/home/.local/share\","
                  "\"xdgStateHome\":\"/P/home/.local/state\","
                  "\"xdgCacheHome\":\"/P/home/.cache\"}]}");
    const fs::path link {fixture.root / "catalog.json"};
    fs::create_symlink(real, link);
    EXPECT(MigrationProfile::runValidateBundle(bundle.string(), link.string()) == 0);
}

TEST_CASE(validateBundleRefusesOversizedInputs)
{
    Fixture fixture {"validate-caps"};
    const fs::path big {fixture.root / "big.json"};
    writeFile(big, std::string((1u << 20) + 1, 'x'));
    EXPECT(MigrationProfile::runValidateBundle(big.string(), "") == 2);
    EXPECT(MigrationProfile::runValidateBundle(
               (fs::path {dataDir()} / "full" / "bundle.json").string(), big.string()) == 2);
}

TEST_CASE(esDeBundleReaderRefusesAFifo)
{
    const fs::path path {fs::temp_directory_path() / "es-de-migration-fifo-bundle.json"};
    fs::remove(path);
    EXPECT(::mkfifo(path.c_str(), 0600) == 0);
    setenv("NITROPIE_PROFILE_SETTINGS", path.string().c_str(), 1);
    ProfileSettings::Bundle bundle;
    std::string error;
    EXPECT(!ProfileSettings::loadFromEnvironment(sProfileId, bundle, error));
    EXPECT(!error.empty());
    unsetenv("NITROPIE_PROFILE_SETTINGS");
    fs::remove(path);
}

TEST_CASE(profileDbRestoresTheWorkingDirectoryOnEveryExit)
{
    char before[4096];
    EXPECT(::getcwd(before, sizeof(before)) != nullptr);
    const auto unchanged = [&before]() {
        char after[4096];
        if (::getcwd(after, sizeof(after)) == nullptr)
            return false;
        return std::string {after} == std::string {before};
    };
    int switches {0};
    MigrationProfile::Hooks hooks;
    hooks.afterCwdSwitch = [&switches](const std::string&) { ++switches; };

    {
        Fixture fixture {"cwd-ok"};
        fixture.copyFixture("metadata-only");
        fixture.writeRequest();
        switches = 0;
        EXPECT(fixture.run(hooks) == 0);
        EXPECT(switches == 1);
        EXPECT(unchanged());
    }
    {
        Fixture fixture {"cwd-one"};
        fixture.copyFixture("metadata-only");
        fixture.writeRequest();
        MigrationProfile::Hooks fail {hooks};
        fail.failVerify = []() { return true; };
        switches = 0;
        EXPECT(fixture.run(fail) == 1);
        EXPECT(switches == 1);
        EXPECT(unchanged());
    }
    // Exit-2 paths: the cwd is never switched.
    {
        Fixture fixture {"cwd-two-db"};
        fixture.copyFixture("metadata-only");
        fixture.writeRequest();
        writeFile(fixture.profile / "profile.db", "x");
        switches = 0;
        EXPECT(fixture.run(hooks) == 2);
        EXPECT(switches == 0);
        EXPECT(unchanged());
    }
    {
        Fixture fixture {"cwd-two-bak"};
        fixture.copyFixture("metadata-only");
        writeFile(fixture.profile / "profile.json", "{not json");
        writeFile(fixture.profile / "profile.json.bak",
                  readFileText(fs::path {dataDir()} / "metadata-only" / "profile.json"));
        fixture.writeRequest();
        switches = 0;
        EXPECT(fixture.run(hooks) == 2);
        EXPECT(switches == 0);
        EXPECT(unchanged());
    }
    {
        Fixture fixture {"cwd-two-request"};
        fixture.copyFixture("metadata-only");
        writeFile(fixture.root / "real-request.json", "{}");
        fs::create_symlink(fixture.root / "real-request.json", fixture.staging / "request.json");
        switches = 0;
        EXPECT(MigrationProfile::runProfileDb(fixture.stagingFd, "request.json", hooks) == 2);
        EXPECT(switches == 0);
        EXPECT(unchanged());
    }
    {
        Fixture fixture {"cwd-two-bundle"};
        fixture.copyFixture("metadata-only");
        writeFile(fixture.profile / "bundle.json", "{not json");
        fixture.writeRequest();
        switches = 0;
        EXPECT(fixture.run(hooks) == 2);
        EXPECT(switches == 0);
        EXPECT(unchanged());
    }
    {
        Fixture fixture {"cwd-two-precreate"};
        fixture.copyFixture("metadata-only");
        fixture.writeRequest();
        MigrationProfile::Hooks preCreate {hooks};
        preCreate.beforePreCreate = [](int fd) {
            ::mkdirat(fd, "profile.db", 0700);
        };
        switches = 0;
        EXPECT(fixture.run(preCreate) == 2);
        EXPECT(switches == 0);
        EXPECT(unchanged());
    }
}

TEST_CASE(profileDbDetectsAReplacedDatabaseInode)
{
    Fixture fixture {"replaced-inode"};
    fixture.copyFixture("metadata-only");
    fixture.writeRequest();
    int hookCalls {0};
    int hookErrno {0};
    MigrationProfile::Hooks hooks;
    hooks.afterPreCreate = [&hookCalls, &hookErrno](int fd) {
        ++hookCalls;
        // A live second file guarantees a different inode even when the filesystem would
        // otherwise reuse the just-freed number.
        const int other {::openat(fd, "other.db", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW,
                                  0600)};
        if (other >= 0)
            ::close(other);
        if (::unlinkat(fd, "profile.db", 0) != 0)
            hookErrno = errno;
        if (::renameat(fd, "other.db", fd, "profile.db") != 0)
            hookErrno = errno;
    };
    const int replacedCode {fixture.run(hooks)};
    if (replacedCode != 1)
        std::fprintf(stderr, "REPLACED INODE REPORT (%d) hookCalls=%d errno=%d: %s\n",
                     replacedCode, hookCalls, hookErrno, fixture.report().c_str());
    EXPECT(replacedCode == 1);
    EXPECT(fixture.failedExists());
    EXPECT(contains(fixture.report(), "not the file that was pre-created"));
}

TEST_CASE(profileDbTruncatesAHugeReport)
{
    {
        Fixture fixture {"report-cap-ok"};
        fixture.copyFixture("metadata-only");
        fixture.writeRequest();
        std::string xml {"<settings>\n"};
        for (int index {0}; index < 25000; ++index)
            xml += "<string name=\"UIMode\" value=\"full\" />\n";
        xml += "</settings>\n";
        writeFile(fixture.appdata / "settings" / "es_settings.xml", xml);
        // The bundle's policy carries UIMode, so every entry is a dropped policy warning.
        EXPECT(fixture.run() == 0);
        const std::string report {fixture.report()};
        if (report.size() > (1u << 20) || !contains(report, "\"truncated\":true"))
            std::fprintf(stderr, "REPORT CAP OK size=%zu truncated=%d\n", report.size(),
                         contains(report, "\"truncated\":true") ? 1 : 0);
        EXPECT(report.size() <= (1u << 20));
        rapidjson::Document document;
        document.Parse(report.c_str(), report.size());
        EXPECT(!document.HasParseError());
        EXPECT(contains(report, "\"truncated\":true"));
    }
    {
        Fixture fixture {"report-cap-refused"};
        fixture.copyFixture("metadata-only");
        fixture.writeRequest();
        std::string xml {"<settings>\n"};
        for (int index {0}; index < 25000; ++index)
            xml += "<string name=\"UIMode\" value=\"full\" />\n";
        xml += "</settings>\n";
        writeFile(fixture.appdata / "settings" / "es_settings.xml", xml);
        // No profile.json: the refusal is detected after the XML classification, so the report
        // carries the big warning set and must still keep the reason.
        fs::remove(fixture.profile / "profile.json");
        EXPECT(fixture.run() == 2);
        const std::string report {fixture.report()};
        EXPECT(report.size() <= (1u << 20));
        EXPECT(contains(report, "profile.json is missing while other Phase 1 files exist"));
        EXPECT(contains(report, "\"truncated\":true"));
    }
}

TEST_CASE(profileDbKeepsUnusualMetadataAndTheRuntimeReadsIt)
{
    const std::string longName(40, 'A');
    const std::string controlName {"Bad\\u0001Name"};
    const std::string controlExpected {std::string {"Bad"} + char(1) + "Name"};
    const std::pair<std::string, std::string> names[] {
        {longName, longName}, {controlName, controlExpected}};
    for (const auto& pair : names) {
        const std::string& name {pair.first};
        const std::string& expectedName {pair.second};
        Fixture fixture {"unusual-metadata"};
        fixture.copyFixture("full");
        std::string json {"{\"schema\":\"nitropie.profile\",\"version\":1,\"id\":\""};
        json += sProfileId;
        json += "\",\"displayName\":\"" + name + "\",\"avatar\":\"Unknown Avatar!\"}";
        writeFile(fixture.profile / "profile.json", json);
        fixture.writeRequest();
        EXPECT(fixture.run() == 0);
        EXPECT(contains(fixture.report(), "display name"));
        EXPECT(contains(fixture.report(), "avatar"));

        const fs::path runtimeProfile {fixture.root / "runtime-unusual"};
        fs::create_directories(runtimeProfile);
        if (!fs::exists(fixture.staging / "profile.db"))
            continue;
        fs::copy_file(fixture.staging / "profile.db", runtimeProfile / "profile.db");
        ProfileDatabase database {(runtimeProfile / "profile.db").string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            continue;
        RevisionStore revisions {database};
        ProfileMetadata metadata {sProfileId, database, revisions};
        EXPECT(metadata.isResolved());
        EXPECT(metadata.displayName() == expectedName);
        EXPECT(metadata.avatarId() == "Unknown Avatar!");

        ProfileSettings::Bundle bundle;
        std::string bytes;
        std::string error;
        EXPECT(ProfileSettings::readFile((fixture.profile / "bundle.json").string(), bytes,
                                         error));
        EXPECT(ProfileSettings::parse(bytes, sProfileId, bundle, error));
        const long long before {integer(database.handle(), "SELECT count(*) FROM revisions")};
        ProfileSettings::Store settings {database, revisions};
        EXPECT(settings.initialize(bundle, error));
        settings.installSaveHandler();
        EXPECT(Settings::getInstance()->saveFile());
        EXPECT(integer(database.handle(), "SELECT count(*) FROM revisions") == before);
        Settings::getInstance()->clearProfileSaveHandler();
    }
}

TEST_CASE(profileDbTracesTheSwitchedWindow)
{
    for (bool failVerify : {false, true}) {
        Fixture fixture {failVerify ? "trace-one" : "trace-zero"};
        fixture.copyFixture("full");
        fixture.writeRequest();
        struct Call {
            std::string operation;
            int dirfd {0};
            std::string path;
        };
        std::vector<Call> calls;
        std::string switchedCwd;
        MigrationProfile::Hooks hooks;
        hooks.pathCall = [&calls](const char* operation, int dirfd, const char* path) {
            calls.push_back({operation, dirfd, path});
        };
        hooks.afterCwdSwitch = [&switchedCwd](const std::string& cwd) { switchedCwd = cwd; };
        if (failVerify)
            hooks.failVerify = []() { return true; };
        const int code {fixture.run(hooks)};
        EXPECT(code == (failVerify ? 1 : 0));
        EXPECT(!switchedCwd.empty());
        std::error_code error;
        const fs::path canonical {fs::canonical(fixture.staging, error)};
        EXPECT(!error);
        EXPECT(switchedCwd == canonical.string());
        EXPECT(!calls.empty());
        for (const Call& call : calls)
            EXPECT(call.dirfd != AT_FDCWD);
        bool sawProfileDb {false};
        for (const Call& call : calls)
            sawProfileDb = sawProfileDb || call.path == "profile.db";
        EXPECT(sawProfileDb);
    }
}

TEST_CASE(profileDbDurabilityOrder)
{
    Fixture fixture {"order"};
    fixture.copyFixture("metadata-only");
    fixture.writeRequest();
    std::vector<std::string> order;
    MigrationProfile::Hooks hooks;
    hooks.orderLog = [&order](const char* event) { order.push_back(event); };
    EXPECT(fixture.run(hooks) == 0);
    const auto position = [&order](const std::string& event) {
        const auto found {std::find(order.begin(), order.end(), event)};
        return found == order.end() ? -1 : static_cast<int>(found - order.begin());
    };
    EXPECT(position("checkpoint") >= 0);
    EXPECT(position("checkpoint") < position("report-fsync"));
    EXPECT(position("report-fsync") < position("dir-fsync"));
    EXPECT(!order.empty() && order.back() == "dir-fsync");
}

TEST_CASE(profileDbHelpAndPlatform)
{
    const std::string help {MigrationProfile::helpText()};
    EXPECT(contains(help, "profile-db exit codes"));
    EXPECT(contains(help, "validate-bundle exit codes"));
    EXPECT(contains(help, "REFUSED before profile.db"));
#if defined(__linux__)
    EXPECT(MigrationProfile::platformSupported());
#endif
}
