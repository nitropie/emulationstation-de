//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSeededFixtureTests.cpp
//
//  Guards the UI fixture seeder in es-app/tests/ui/run_ui_tests.py against the C++ database code:
//  the exact same Python seeding is run through its command-line mode, and the result is read back
//  through a read-only ProfileDatabase, ProfileMetadata, ProfileState::SqliteStore and the
//  RevisionStore. A missing python3 fails the test; it is never skipped.
//

#include "TestHarness.h"

#include "Settings.h"

#include "MetaData.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/ProfileStateStore.h"
#include "profiles/RevisionStore.h"

#include "LaunchPresetTestSupport.h"
#include "ProfileDatabaseTestSupport.h"

#if !defined(_WIN64)
#include <sys/wait.h>
#endif

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    using ProfileDatabaseTestSupport::closeCleanly;
    using ProfileDatabaseTestSupport::createHistoricalV1;
    using ProfileDatabaseTestSupport::createHistoricalV2;
    using ProfileDatabaseTestSupport::execute;
    using ProfileDatabaseTestSupport::integer;
    using ProfileDatabaseTestSupport::RawDatabase;
    using ProfileDatabaseTestSupport::readFileBytes;
    using ProfileDatabaseTestSupport::schemaSnapshot;
    using ProfileDatabaseTestSupport::text;
    using ProfileDatabaseTestSupport::writeFileBytes;

    constexpr const char* sProfileId {"bbb35f7a-a579-4721-8510-2f777c27225a"};
    constexpr const char* sNonAsciiEmulator {"Snes9x \"Národní\" \\ edition"};
    constexpr const char* sSortName {"Sort \"me\" \\ now"};

    // The spec exercises every canonical payload rule: all six game_prefs members (including
    // empty strings that must become null), the system_prefs pair, both boolean values, and
    // strings that contain a non-ASCII character, a quote and a backslash.
    constexpr const char* sSeedSpec {R"JSON({
  "profile_meta": {
    "profile_id": "bbb35f7a-a579-4721-8510-2f777c27225a",
    "display_name": "Dávid \"Q\"",
    "avatar_id": "dog"
  },
  "play_status": [
    {
      "system": "snes",
      "record_type": "game",
      "record_path": "First Game (USA).sfc",
      "favorite": true,
      "completed": false,
      "playcount": 2,
      "playtime_sec": 0,
      "lastplayed": "20240101T010101"
    },
    {
      "system": "snes",
      "record_type": "folder",
      "record_path": "Folder One",
      "favorite": false,
      "completed": false,
      "playcount": 0,
      "playtime_sec": 0,
      "lastplayed": "20240102T020202"
    }
  ],
  "system_prefs": [
    {
      "system": "snes",
      "alternative_emulator": "Snes9x \"Národní\" \\ edition",
      "launch_on_other_screen": false
    }
  ],
  "game_prefs": [
    {
      "system": "snes",
      "record_type": "game",
      "record_path": "First Game (USA).sfc",
      "hidden": true,
      "hidemetadata": false,
      "collectionsortname": "",
      "screen": "snes",
      "controller": "pad",
      "altemulator": ""
    },
    {
      "system": "snes",
      "record_type": "folder",
      "record_path": "Folder One",
      "hidden": false,
      "hidemetadata": true,
      "collectionsortname": "Sort \"me\" \\ now",
      "screen": "",
      "controller": "",
      "altemulator": "mgba"
    }
  ],
  "ui_settings": [
    {"key": "Theme", "type": "string", "value": "linear \"es-de\" \\ custom"},
    {"key": "ShowHiddenGames", "type": "bool", "value": "false"},
    {"key": "MaxPlayTimeTracking", "type": "int", "value": "3"}
  ],
  "ui_settings_payload": "{\"MaxPlayTimeTracking\":{\"type\":\"int\",\"value\":\"3\"},\"ShowHiddenGames\":{\"type\":\"bool\",\"value\":\"false\"},\"Theme\":{\"type\":\"string\",\"value\":\"linear \\\"es-de\\\" \\\\ custom\"}}"
})JSON"};

#if !defined(_WIN64)
    struct SeederResult {
        bool succeeded {false};
        std::string output;
    };

    // Runs the UI harness's seeding CLI, optionally from another working directory and with
    // extra CLI arguments such as --schema-root. Missing python3 exits non-zero through the
    // shell, so the caller's EXPECT reports a failure instead of a silent skip.
    SeederResult runSeederCommand(const fs::path& database,
                                  const fs::path& spec,
                                  const std::string& extraArguments = {},
                                  const fs::path& workingDirectory = {})
    {
        std::string command;
        if (!workingDirectory.empty()) {
            command +=
                "cd " + LaunchPresetTestSupport::shellQuote(workingDirectory.string()) + " && ";
        }
        command += LaunchPresetTestSupport::shellQuote(PYTHON3_EXECUTABLE) + " " +
                   LaunchPresetTestSupport::shellQuote(std::string {ES_APP_UI_TEST_DIR} +
                                                       "/run_ui_tests.py") +
                   " --seed-profile-db " + LaunchPresetTestSupport::shellQuote(database.string()) +
                   " --seed-spec " + LaunchPresetTestSupport::shellQuote(spec.string());
        if (!extraArguments.empty())
            command += " " + extraArguments;
        command += " 2>&1";
        SeederResult result;
        std::FILE* pipe {popen(command.c_str(), "r")};
        if (pipe == nullptr) {
            result.output = "popen failed";
            return result;
        }
        char buffer[512];
        while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
            result.output += buffer;
        const int status {pclose(pipe)};
        result.succeeded = status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        return result;
    }

    bool runSeeder(const fs::path& database,
                   const fs::path& spec,
                   std::string& output,
                   const fs::path& workingDirectory = {},
                   const std::string& extraArguments = {})
    {
        const SeederResult result {
            runSeederCommand(database, spec, extraArguments, workingDirectory)};
        output = result.output;
        if (!result.succeeded) {
            std::fprintf(stderr, "run_ui_tests.py --seed-profile-db failed:\n%s\n", output.c_str());
            return false;
        }
        return true;
    }

    std::string seededSchemaSpec(int schemaVersion)
    {
        std::string schemaField;
        if (schemaVersion != 0)
            schemaField = ",\"schema_version\":" + std::to_string(schemaVersion);
        return std::string {
                   R"({"profile_meta":{"profile_id":"bbb35f7a-a579-4721-8510-2f777c27225a","display_name":"David","avatar_id":"dog"})"} +
               schemaField + "}";
    }

    // Prints the canonical payload the Python seeder would derive from these seed entries.
    bool runSettingsEmitter(const std::string& seedJson, std::string& output)
    {
        const std::string command {LaunchPresetTestSupport::shellQuote(PYTHON3_EXECUTABLE) + " " +
                                   LaunchPresetTestSupport::shellQuote(
                                       std::string {ES_APP_UI_TEST_DIR} + "/run_ui_tests.py") +
                                   " --emit-ui-settings " +
                                   LaunchPresetTestSupport::shellQuote(seedJson) + " 2>&1"};
        std::FILE* pipe {popen(command.c_str(), "r")};
        if (pipe == nullptr) {
            output = "popen failed";
            return false;
        }
        char buffer[512];
        while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr)
            output += buffer;
        const int status {pclose(pipe)};
        if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            std::fprintf(stderr, "run_ui_tests.py --emit-ui-settings failed:\n%s\n",
                         output.c_str());
            return false;
        }
        return true;
    }
#endif

    std::optional<RevisionRecord> onlyRevision(RevisionStore& revisions,
                                               RevisionScopeType scope,
                                               const std::string& key)
    {
        const std::vector<RevisionRecord> records {revisions.listRevisions(scope, key)};
        if (records.size() != 1)
            return std::nullopt;
        return records.front();
    }

    std::string expectedMetadataPayload()
    {
        ProfileState::PayloadBuilder payload;
        payload.setString("avatar_id", "dog");
        payload.setString("display_name", "Dávid \"Q\"");
        payload.setString("profile_id", sProfileId);
        return payload.json();
    }

    std::string expectedSystemPayload()
    {
        ProfileState::PayloadBuilder payload;
        payload.setString("alternative_emulator", sNonAsciiEmulator);
        payload.setBool("launch_on_other_screen", false);
        return payload.json();
    }

    std::string expectedGamePayload()
    {
        ProfileState::PayloadBuilder payload;
        payload.setString("altemulator", "");
        payload.setString("collectionsortname", "");
        payload.setString("controller", "pad");
        payload.setBool("hidden", true);
        payload.setBool("hidemetadata", false);
        payload.setString("screen", "snes");
        return payload.json();
    }

    std::string expectedFolderPayload()
    {
        ProfileState::PayloadBuilder payload;
        payload.setString("altemulator", "mgba");
        payload.setString("collectionsortname", sSortName);
        payload.setString("controller", "");
        payload.setBool("hidden", false);
        payload.setBool("hidemetadata", true);
        payload.setString("screen", "");
        return payload.json();
    }
} // namespace

#if !defined(_WIN64)
TEST_CASE(seededUiFixtureMatchesTheCppProfileDatabase)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-seed"};
    const fs::path directory {tempDirectory.path()};
    const fs::path databasePath {directory / "profile.db"};
    const fs::path metadataPath {directory / "profile.json"};
    const fs::path specPath {directory / "seed-spec.json"};
    {
        std::ofstream spec {specPath, std::ios::binary | std::ios::trunc};
        spec << sSeedSpec;
    }

    std::string output;
    EXPECT(runSeeder(databasePath, specPath, output));
    if (!fs::exists(databasePath))
        return;

    // The seeder leaves one complete, already-WAL file with no side file, so a later read-write
    // open does not rewrite the header.
    EXPECT(!fs::exists(databasePath.string() + "-wal"));
    EXPECT(!fs::exists(databasePath.string() + "-shm"));

    ProfileDatabase database {databasePath.string(), ProfileDatabase::OpenMode::readOnly};
    EXPECT(database.isResolved());
    EXPECT(database.schemaVersion() == ProfileDatabase::kSchemaVersion);

    // The chooser's path constructor maps profile.json to profile.db and reads it read-only.
    ProfileMetadata metadata {metadataPath.string(), sProfileId,
                              ProfileState::systemFileOperations()};
    EXPECT(metadata.isResolved());
    EXPECT(metadata.displayName() == "Dávid \"Q\"");
    EXPECT(metadata.avatarId() == "dog");
    EXPECT(metadata.path() == databasePath.string());

    RevisionStore revisions {database};
    const std::optional<RevisionRecord> metadataRevision {
        onlyRevision(revisions, RevisionScopeType::profileMeta, "")};
    EXPECT(metadataRevision.has_value());
    if (metadataRevision) {
        EXPECT(metadataRevision->payloadJson == expectedMetadataPayload());
        EXPECT(metadataRevision->payloadSha256 ==
               ProfileRevision::sha256Hex(expectedMetadataPayload()));
        EXPECT(metadataRevision->createdAt == "2026-01-01T00:00:00Z");
        EXPECT(metadataRevision->source == RevisionSource::seed);
        EXPECT(!metadataRevision->parentRevId.has_value());
        EXPECT(!metadataRevision->restoredFrom.has_value());
        const std::optional<RevisionRecord> head {
            revisions.getActiveHead(RevisionScopeType::profileMeta, "")};
        EXPECT(head.has_value());
        if (head)
            EXPECT(head->revId == metadataRevision->revId);
    }

    const std::optional<RevisionRecord> systemRevision {
        onlyRevision(revisions, RevisionScopeType::systemPrefs, "snes")};
    EXPECT(systemRevision.has_value());
    if (systemRevision) {
        EXPECT(systemRevision->payloadJson == expectedSystemPayload());
        EXPECT(systemRevision->payloadSha256 ==
               ProfileRevision::sha256Hex(expectedSystemPayload()));
        EXPECT(systemRevision->createdAt == "2026-01-01T00:00:00Z");
        EXPECT(systemRevision->scopeKey == "snes");
        const std::optional<RevisionRecord> head {
            revisions.getActiveHead(RevisionScopeType::systemPrefs, "snes")};
        EXPECT(head.has_value());
        if (head)
            EXPECT(head->revId == systemRevision->revId);
    }

    const std::optional<RevisionRecord> gameRevision {
        onlyRevision(revisions, RevisionScopeType::gamePrefs, "snes:game:First Game (USA).sfc")};
    EXPECT(gameRevision.has_value());
    if (gameRevision) {
        EXPECT(gameRevision->payloadJson == expectedGamePayload());
        EXPECT(gameRevision->payloadSha256 == ProfileRevision::sha256Hex(expectedGamePayload()));
        EXPECT(gameRevision->createdAt == "2026-01-01T00:00:00Z");
        const std::optional<RevisionRecord> head {revisions.getActiveHead(
            RevisionScopeType::gamePrefs, "snes:game:First Game (USA).sfc")};
        EXPECT(head.has_value());
        if (head)
            EXPECT(head->revId == gameRevision->revId);
    }

    const std::optional<RevisionRecord> folderRevision {
        onlyRevision(revisions, RevisionScopeType::gamePrefs, "snes:folder:Folder One")};
    EXPECT(folderRevision.has_value());
    if (folderRevision) {
        EXPECT(folderRevision->payloadJson == expectedFolderPayload());
        EXPECT(folderRevision->payloadSha256 ==
               ProfileRevision::sha256Hex(expectedFolderPayload()));
    }

    const std::string expectedUiPayload {
        R"JSON({"MaxPlayTimeTracking":{"type":"int","value":"3"},"ShowHiddenGames":{"type":"bool","value":"false"},"Theme":{"type":"string","value":"linear \"es-de\" \\ custom"}})JSON"};
    const std::optional<RevisionRecord> uiRevision {
        onlyRevision(revisions, RevisionScopeType::uiSettings, "")};
    EXPECT(uiRevision.has_value());
    if (uiRevision) {
        EXPECT(uiRevision->payloadJson == expectedUiPayload);
        EXPECT(uiRevision->payloadSha256 == ProfileRevision::sha256Hex(expectedUiPayload));
        EXPECT(uiRevision->source == RevisionSource::seed);
        const std::optional<RevisionRecord> head {
            revisions.getActiveHead(RevisionScopeType::uiSettings, "")};
        EXPECT(head.has_value());
        if (head)
            EXPECT(head->revId == uiRevision->revId);
    }

    // The C++ canonical payload of the same rows is byte-identical to the seeded one.
    Settings::getInstance()->clearProfileSaveHandler();
    Settings::getInstance()->setPolicyKeys({});
    Settings::getInstance()->setEphemeralKeys({});
    Settings::getInstance()->resetPersistableToDefaults();
    {
        Settings::Value value;
        std::string error;
        EXPECT(ProfileSettings::parseValueText(Settings::Type::String, "linear \"es-de\" \\ custom",
                                               value, error));
        EXPECT(Settings::getInstance()->setValue("Theme", value));
        EXPECT(ProfileSettings::parseValueText(Settings::Type::Bool, "false", value, error));
        EXPECT(Settings::getInstance()->setValue("ShowHiddenGames", value));
        EXPECT(ProfileSettings::parseValueText(Settings::Type::Int, "3", value, error));
        EXPECT(Settings::getInstance()->setValue("MaxPlayTimeTracking", value));
        ProfileSettings::Store payloadStore {database, revisions};
        EXPECT(payloadStore.buildPayload() == expectedUiPayload);
    }

    // Five seeded versions (profile_meta, system_prefs, two game_prefs and ui_settings); play
    // status is unversioned and adds none.
    EXPECT(revisions.listRevisions(RevisionScopeType::gamePrefs, "snes:game:missing").empty());

    ProfileState::SqliteStore store {ProfileState::Session {sProfileId, directory.string(),
                                                            (directory / "profile-state").string(),
                                                            "snes"},
                                     database, revisions};
    EXPECT(store.isResolved());

    EXPECT(store.hasAlternativeEmulator());
    EXPECT(store.alternativeEmulator() == sNonAsciiEmulator);
    EXPECT(store.hasLaunchOnOtherScreen());
    EXPECT(!store.launchOnOtherScreen());

    const std::optional<ProfileRecordKey> gameKey {
        ProfileRecordKey::fromPath("snes", ProfileRecordType::game, "First Game (USA).sfc")};
    EXPECT(gameKey.has_value());
    if (gameKey) {
        MetaDataList game {GAME_METADATA};
        store.apply(*gameKey, game);
        EXPECT(game.get("favorite") == "true");
        EXPECT(game.get("completed") == "false");
        EXPECT(game.get("playcount") == "2");
        EXPECT(game.get("playtime") == "0");
        EXPECT(game.get("lastplayed") == "20240101T010101");
        EXPECT(game.get("hidden") == "true");
        EXPECT(game.get("hidemetadata") == "false");
        EXPECT(game.get("collectionsortname") == "");
        EXPECT(game.get("screen") == "snes");
        EXPECT(game.get("controller") == "pad");
        EXPECT(game.get("altemulator") == "");
    }

    const std::optional<ProfileRecordKey> folderKey {
        ProfileRecordKey::fromPath("snes", ProfileRecordType::folder, "Folder One")};
    EXPECT(folderKey.has_value());
    if (folderKey) {
        MetaDataList folder {FOLDER_METADATA};
        store.apply(*folderKey, folder);
        EXPECT(folder.get("lastplayed") == "20240102T020202");
        EXPECT(folder.get("hidden") == "false");
        EXPECT(folder.get("hidemetadata") == "true");
    }

    // Every read above went through an immutable snapshot; a read-only open creates neither a
    // write-ahead log nor its shared-memory index.
    EXPECT(!fs::exists(databasePath.string() + "-wal"));
    EXPECT(!fs::exists(databasePath.string() + "-shm"));
}

// The Python seeder's defaults table and payload canonicalization must agree with the C++ store.
// A wrong default changes which rows Python emits, so this comparison goes red.
TEST_CASE(seededUiPayloadMatchesTheCppCanonicalPayload)
{
    const std::string seed {
        R"JSON([{"name":"SaveGamelistsMode","type":"string","value":"on exit"},{"name":"ShowHiddenGames","type":"bool","value":"false"},{"name":"MaxPlayTimeTracking","type":"int","value":"8"}])JSON"};

    std::string emitted;
    EXPECT(runSettingsEmitter(seed, emitted));
    while (!emitted.empty() && (emitted.back() == '\n' || emitted.back() == '\r'))
        emitted.pop_back();

    Settings::getInstance()->clearProfileSaveHandler();
    Settings::getInstance()->setPolicyKeys({});
    Settings::getInstance()->setEphemeralKeys({});
    Settings::getInstance()->resetPersistableToDefaults();

    Settings::Value value;
    std::string error;
    EXPECT(ProfileSettings::parseValueText(Settings::Type::String, "on exit", value, error));
    EXPECT(Settings::getInstance()->setValue("SaveGamelistsMode", value));
    EXPECT(ProfileSettings::parseValueText(Settings::Type::Bool, "false", value, error));
    EXPECT(Settings::getInstance()->setValue("ShowHiddenGames", value));
    EXPECT(ProfileSettings::parseValueText(Settings::Type::Int, "8", value, error));
    EXPECT(Settings::getInstance()->setValue("MaxPlayTimeTracking", value));

    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-profile-emit"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    RevisionStore revisions {database};
    ProfileSettings::Store store {database, revisions};
    EXPECT(store.buildPayload() == emitted);
}

TEST_CASE(seededUiSchemaDdlMatchesCppCurrentSchema)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-profile-ddl"};
    const fs::path root {directory.path()};
    const fs::path historicalV1Path {root / "historical-v1.db"};
    const fs::path historicalV2Path {root / "historical-v2.db"};
    EXPECT(createHistoricalV1(historicalV1Path));
    EXPECT(createHistoricalV2(historicalV2Path));

    // Copy the real schema source to a temp root and add an unlisted directory named like a
    // batch: the plan loader must ignore directories, matching GenerateProfileSchema.cmake.
    const fs::path explicitSchemaRoot {root / "schema-copy"};
    fs::create_directories(explicitSchemaRoot);
    for (const fs::directory_entry& entry :
         fs::directory_iterator(std::string {ES_APP_PROFILE_SCHEMA_DIR})) {
        if (entry.is_regular_file()) {
            EXPECT(fs::copy_file(entry.path(), explicitSchemaRoot / entry.path().filename(),
                                 fs::copy_options::overwrite_existing));
        }
    }
    EXPECT(fs::exists(explicitSchemaRoot / "plan.txt"));
    fs::create_directories(explicitSchemaRoot / "999_unlisted.sql");

    std::string cppV1Schema;
    {
        RawDatabase raw;
        EXPECT(raw.open(historicalV1Path, SQLITE_OPEN_READWRITE));
        if (raw.db != nullptr) {
            EXPECT(integer(raw.db, "PRAGMA user_version") == 1);
            cppV1Schema = schemaSnapshot(raw.db);
        }
    }
    std::string cppV2Schema;
    {
        RawDatabase raw;
        EXPECT(raw.open(historicalV2Path, SQLITE_OPEN_READWRITE));
        if (raw.db != nullptr) {
            EXPECT(integer(raw.db, "PRAGMA user_version") == 2);
            cppV2Schema = schemaSnapshot(raw.db);
        }
    }
    EXPECT(!cppV1Schema.empty());
    EXPECT(cppV1Schema.find("table:play_status:") != std::string::npos);
    EXPECT(cppV1Schema.find("table:user_presets:") == std::string::npos);
    EXPECT(!cppV2Schema.empty());
    EXPECT(cppV2Schema.find("table:user_presets:") != std::string::npos);
    EXPECT(cppV2Schema.find("index:idx_user_presets_system:") != std::string::npos);

    const auto verifySeeded = [&](const std::string& label, const std::string& specText,
                                  int expectedVersion, const std::string& expectedSchema,
                                  const std::string& extraArguments) {
        const fs::path specPath {root / (label + ".json")};
        const fs::path databasePath {root / (label + ".db")};
        const fs::path workingDirectory {root / (label + "-cwd")};
        fs::create_directories(workingDirectory);
        EXPECT(writeFileBytes(specPath, specText));
        std::string output;
        EXPECT(runSeeder(databasePath, specPath, output, workingDirectory, extraArguments));
        if (!fs::exists(databasePath))
            return;
        EXPECT(!fs::exists(databasePath.string() + "-wal"));
        EXPECT(!fs::exists(databasePath.string() + "-shm"));
        EXPECT(!fs::exists(databasePath.string() + "-journal"));
        const std::string beforeBytes {readFileBytes(databasePath)};
        {
            ProfileDatabase seeded {databasePath.string(), ProfileDatabase::OpenMode::readOnly};
            EXPECT(seeded.isResolved());
            if (!seeded.isResolved())
                return;
            EXPECT(seeded.schemaVersion() == expectedVersion);
            EXPECT(integer(seeded.handle(), "PRAGMA user_version") == expectedVersion);
            const std::string actualSchema {schemaSnapshot(seeded.handle())};
            EXPECT(!actualSchema.empty());
            EXPECT(actualSchema == expectedSchema);
            if (actualSchema != expectedSchema) {
                std::printf("    %s schema:\n%s\n    C++ baseline:\n%s\n", label.c_str(),
                            actualSchema.c_str(), expectedSchema.c_str());
            }
            EXPECT(integer(seeded.handle(),
                           "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND "
                           "name = 'user_presets'") == (expectedVersion == 1 ? 0 : 1));
        }
        EXPECT(readFileBytes(databasePath) == beforeBytes);
        EXPECT(!fs::exists(databasePath.string() + "-wal"));
        EXPECT(!fs::exists(databasePath.string() + "-shm"));
        EXPECT(!fs::exists(databasePath.string() + "-journal"));
    };

    // The default v2 fixture uses both plan batches; explicit v1 uses the 001 prefix only. One
    // case passes an explicit source root, the other relies on the runner-relative default.
    verifySeeded("seeded-v1", seededSchemaSpec(1), 1, cppV1Schema,
                 "--schema-root " +
                     LaunchPresetTestSupport::shellQuote(explicitSchemaRoot.string()));
    verifySeeded("seeded-v2-default", seededSchemaSpec(0), 2, cppV2Schema, std::string {});
}

TEST_CASE(seededUiV1PrefixSeedsRowsValuesAndSidecars)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-profile-v1"};
    const fs::path root {directory.path()};
    const fs::path databasePath {root / "profile.db"};
    const fs::path specPath {root / "spec.json"};
    const std::string spec {R"JSON({
  "profile_meta": {
    "profile_id": "bbb35f7a-a579-4721-8510-2f777c27225a",
    "display_name": "V1 Profile",
    "avatar_id": "cat"
  },
  "schema_version": 1,
  "play_status": [
    {
      "system": "snes",
      "record_type": "game",
      "record_path": "V1 Game.sfc",
      "favorite": true,
      "completed": false,
      "playcount": 4,
      "playtime_sec": 90,
      "lastplayed": "20240103T040506"
    }
  ],
  "system_prefs": [
    {
      "system": "snes",
      "alternative_emulator": "V1 Emulator",
      "launch_on_other_screen": true
    }
  ],
  "game_prefs": [
    {
      "system": "snes",
      "record_type": "game",
      "record_path": "V1 Game.sfc",
      "hidden": true,
      "hidemetadata": false,
      "collectionsortname": "v1-sort",
      "screen": "snes",
      "controller": "pad",
      "altemulator": "v1-alt"
    }
  ],
  "ui_settings": [
    {"key": "Theme", "type": "string", "value": "v1-theme"}
  ],
  "ui_settings_payload": "{\"Theme\":{\"type\":\"string\",\"value\":\"v1-theme\"}}"
})JSON"};
    EXPECT(writeFileBytes(specPath, spec));
    std::string output;
    EXPECT(runSeeder(databasePath, specPath, output));
    if (!fs::exists(databasePath))
        return;
    EXPECT(!fs::exists(databasePath.string() + "-wal"));
    EXPECT(!fs::exists(databasePath.string() + "-shm"));
    EXPECT(!fs::exists(databasePath.string() + "-journal"));
    const std::string beforeBytes {readFileBytes(databasePath)};
    {
        ProfileDatabase seeded {databasePath.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(seeded.isResolved());
        EXPECT(seeded.schemaVersion() == 1);
        if (!seeded.isResolved())
            return;
        sqlite3* handle {seeded.handle()};
        EXPECT(integer(handle, "PRAGMA user_version") == 1);
        EXPECT(text(handle, "SELECT display_name FROM profile_meta") == "V1 Profile");
        EXPECT(text(handle, "SELECT avatar_id FROM profile_meta") == "cat");
        EXPECT(integer(handle, "SELECT favorite FROM play_status WHERE system = 'snes' AND "
                               "record_path = 'V1 Game.sfc'") == 1);
        EXPECT(integer(handle, "SELECT completed FROM play_status WHERE system = 'snes' AND "
                               "record_path = 'V1 Game.sfc'") == 0);
        EXPECT(integer(handle, "SELECT playcount FROM play_status WHERE system = 'snes' AND "
                               "record_path = 'V1 Game.sfc'") == 4);
        EXPECT(integer(handle, "SELECT playtime_sec FROM play_status WHERE system = 'snes' AND "
                               "record_path = 'V1 Game.sfc'") == 90);
        EXPECT(text(handle, "SELECT lastplayed FROM play_status WHERE system = 'snes' AND "
                            "record_path = 'V1 Game.sfc'") == "20240103T040506");
        EXPECT(text(handle, "SELECT alternative_emulator FROM system_prefs "
                            "WHERE system = 'snes'") == "V1 Emulator");
        EXPECT(integer(handle, "SELECT launch_on_other_screen FROM system_prefs "
                               "WHERE system = 'snes'") == 1);
        EXPECT(integer(handle, "SELECT hidden FROM game_prefs WHERE system = 'snes' AND "
                               "record_path = 'V1 Game.sfc'") == 1);
        EXPECT(integer(handle, "SELECT hidemetadata FROM game_prefs WHERE system = 'snes' AND "
                               "record_path = 'V1 Game.sfc'") == 0);
        EXPECT(text(handle, "SELECT collectionsortname FROM game_prefs WHERE system = 'snes' AND "
                            "record_path = 'V1 Game.sfc'") == "v1-sort");
        EXPECT(text(handle, "SELECT screen FROM game_prefs WHERE system = 'snes' AND "
                            "record_path = 'V1 Game.sfc'") == "snes");
        EXPECT(text(handle, "SELECT controller FROM game_prefs WHERE system = 'snes' AND "
                            "record_path = 'V1 Game.sfc'") == "pad");
        EXPECT(text(handle, "SELECT altemulator FROM game_prefs WHERE system = 'snes' AND "
                            "record_path = 'V1 Game.sfc'") == "v1-alt");
        EXPECT(text(handle, "SELECT value_text FROM ui_settings WHERE key = 'Theme'") ==
               "v1-theme");
        EXPECT(integer(handle, "SELECT count(*) FROM revisions") == 4);
        EXPECT(integer(handle, "SELECT count(*) FROM scope_heads") == 4);
        EXPECT(text(handle, "SELECT source FROM revisions WHERE scope_type = 'ui_settings'") ==
               "seed");
        EXPECT(text(handle, "SELECT created_at FROM revisions "
                            "WHERE scope_type = 'ui_settings'") == "2026-01-01T00:00:00Z");
        EXPECT(text(handle, "SELECT payload_json FROM revisions "
                            "WHERE scope_type = 'ui_settings'") ==
               "{\"Theme\":{\"type\":\"string\",\"value\":\"v1-theme\"}}");
        EXPECT(integer(handle, "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND "
                               "name = 'user_presets'") == 0);
        EXPECT(integer(handle, "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND "
                               "name = 'ad_hoc_configs'") == 0);
    }
    EXPECT(readFileBytes(databasePath) == beforeBytes);
    EXPECT(!fs::exists(databasePath.string() + "-wal"));
    EXPECT(!fs::exists(databasePath.string() + "-shm"));
    EXPECT(!fs::exists(databasePath.string() + "-journal"));
}

TEST_CASE(seededUiFutureVersionStampsCompleteCurrentSchema)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-profile-future"};
    const fs::path root {directory.path()};
    const fs::path baselinePath {root / "baseline-v2.db"};
    const fs::path databasePath {root / "profile.db"};
    const fs::path specPath {root / "spec.json"};
    EXPECT(createHistoricalV2(baselinePath));
    std::string baselineSchema;
    {
        RawDatabase raw;
        EXPECT(raw.open(baselinePath, SQLITE_OPEN_READWRITE));
        if (raw.db != nullptr)
            baselineSchema = schemaSnapshot(raw.db);
    }
    EXPECT(!baselineSchema.empty());
    EXPECT(writeFileBytes(specPath, seededSchemaSpec(3)));
    std::string output;
    EXPECT(runSeeder(databasePath, specPath, output));
    if (!fs::exists(databasePath))
        return;
    EXPECT(!fs::exists(databasePath.string() + "-wal"));
    EXPECT(!fs::exists(databasePath.string() + "-shm"));
    EXPECT(!fs::exists(databasePath.string() + "-journal"));
    {
        RawDatabase raw;
        EXPECT(raw.open(databasePath, SQLITE_OPEN_READWRITE));
        if (raw.db == nullptr)
            return;
        EXPECT(integer(raw.db, "PRAGMA user_version") == 3);
        EXPECT(schemaSnapshot(raw.db) == baselineSchema);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE type = 'table' AND "
                               "name = 'user_presets'") == 1);
        EXPECT(closeCleanly(raw, databasePath));
    }
    const std::string beforeBytes {readFileBytes(databasePath)};
    {
        ProfileDatabase database {databasePath.string()};
        EXPECT(!database.isResolved());
        EXPECT(database.error().find("newer frontend") != std::string::npos);
        EXPECT(database.error().find("3") != std::string::npos);
        EXPECT(database.handle() == nullptr);
    }
    EXPECT(readFileBytes(databasePath) == beforeBytes);
}

TEST_CASE(seededUiSetupSqlTriggersAndPostSetupSqlArePreserved)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-profile-triggers"};
    const fs::path root {directory.path()};
    const fs::path databasePath {root / "profile.db"};
    const fs::path specPath {root / "spec.json"};
    const std::string spec {R"JSON({
  "profile_meta": {
    "profile_id": "bbb35f7a-a579-4721-8510-2f777c27225a",
    "display_name": "Trigger Profile",
    "avatar_id": "dog"
  },
  "play_status": [
    {
      "system": "snes",
      "record_type": "game",
      "record_path": "Blocked.sfc",
      "favorite": false,
      "completed": false,
      "playcount": 1,
      "playtime_sec": 2,
      "lastplayed": ""
    }
  ],
  "setup_sql": [
    "CREATE TRIGGER fixture_blocks_play_status BEFORE INSERT ON play_status BEGIN SELECT RAISE(ABORT, 'injected'); END"
  ],
  "post_setup_sql": [
    "CREATE TRIGGER fixture_post_marker AFTER UPDATE ON profile_meta BEGIN SELECT 1; END"
  ]
})JSON"};
    EXPECT(writeFileBytes(specPath, spec));
    std::string output;
    EXPECT(runSeeder(databasePath, specPath, output));
    if (!fs::exists(databasePath))
        return;
    EXPECT(!fs::exists(databasePath.string() + "-wal"));
    EXPECT(!fs::exists(databasePath.string() + "-shm"));
    EXPECT(!fs::exists(databasePath.string() + "-journal"));
    {
        RawDatabase raw;
        EXPECT(raw.open(databasePath, SQLITE_OPEN_READWRITE));
        if (raw.db == nullptr)
            return;
        EXPECT(integer(raw.db, "PRAGMA user_version") == 2);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE type = 'trigger' AND "
                               "name = 'fixture_blocks_play_status'") == 1);
        EXPECT(integer(raw.db, "SELECT count(*) FROM sqlite_master WHERE type = 'trigger' AND "
                               "name = 'fixture_post_marker'") == 1);
        EXPECT(integer(raw.db, "SELECT playcount FROM play_status WHERE system = 'snes' AND "
                               "record_path = 'Blocked.sfc'") == 1);
        EXPECT(!execute(raw.db, "INSERT INTO play_status (system, record_type, record_path) "
                                "VALUES ('snes', 'game', 'Blocked2.sfc')"));
        EXPECT(integer(raw.db, "SELECT count(*) FROM play_status") == 1);
        EXPECT(closeCleanly(raw, databasePath));
    }
    EXPECT(!fs::exists(databasePath.string() + "-wal"));
    EXPECT(!fs::exists(databasePath.string() + "-shm"));
}

TEST_CASE(seededUiSeederRejectsMalformedPlansAndSpecs)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-profile-badseed"};
    const fs::path root {directory.path()};
    const fs::path validSpecPath {root / "valid-spec.json"};
    EXPECT(writeFileBytes(validSpecPath, seededSchemaSpec(0)));

    {
        const fs::path caseDir {root / "missing-plan"};
        const fs::path schemaDir {caseDir / "schema"};
        fs::create_directories(schemaDir);
        const fs::path databasePath {caseDir / "out.db"};
        const SeederResult result {runSeederCommand(
            databasePath, validSpecPath,
            "--schema-root " + LaunchPresetTestSupport::shellQuote(schemaDir.string()))};
        EXPECT(!result.succeeded);
        EXPECT(result.output.find("plan is missing") != std::string::npos);
        EXPECT(!fs::exists(databasePath));
    }

    const auto expectPlanFailure =
        [&](const std::string& label, const std::vector<std::pair<std::string, std::string>>& files,
            const std::string& manifest, const std::vector<std::string>& fragments) {
            const fs::path caseDir {root / label};
            const fs::path schemaDir {caseDir / "schema"};
            fs::create_directories(schemaDir);
            EXPECT(writeFileBytes(schemaDir / "plan.txt", manifest));
            for (const auto& file : files)
                EXPECT(writeFileBytes(schemaDir / file.first, file.second));
            const fs::path databasePath {caseDir / "out.db"};
            const SeederResult result {runSeederCommand(
                databasePath, validSpecPath,
                "--schema-root " + LaunchPresetTestSupport::shellQuote(schemaDir.string()))};
            EXPECT(!result.succeeded);
            bool matched {true};
            for (const std::string& fragment : fragments) {
                if (result.output.find(fragment) == std::string::npos) {
                    matched = false;
                    std::printf("    seed plan case '%s' expected '%s' in: %s\n", label.c_str(),
                                fragment.c_str(), result.output.c_str());
                }
            }
            EXPECT(matched);
            EXPECT(!fs::exists(databasePath));
        };

    expectPlanFailure("empty-plan", {}, "# comments only\n\n", {"has no batches"});
    expectPlanFailure("missing-batch", {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"}},
                      "001_first.sql\n002_missing.sql\n", {"missing"});
    expectPlanFailure("empty-batch", {{"001_first.sql", "  \n\n"}}, "001_first.sql\n", {"empty"});
    expectPlanFailure("duplicate-batch", {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"}},
                      "001_first.sql\n001_first.sql\n", {"duplicate"});
    expectPlanFailure("misordered-batch",
                      {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"},
                       {"002_second.sql", "CREATE TABLE second (id INTEGER);\n"}},
                      "002_second.sql\n001_first.sql\n", {"misordered"});
    expectPlanFailure("gap-batch",
                      {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"},
                       {"003_third.sql", "CREATE TABLE third (id INTEGER);\n"}},
                      "001_first.sql\n003_third.sql\n", {"misordered", "missing"});
    expectPlanFailure("unlisted-batch",
                      {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"},
                       {"002_extra.sql", "CREATE TABLE extra (id INTEGER);\n"}},
                      "001_first.sql\n", {"unlisted"});
    expectPlanFailure("invalid-name", {{"001_first.sql", "CREATE TABLE first (id INTEGER);\n"}},
                      "profile.sql\n", {"not a numbered"});

    const auto expectSpecFailure = [&](const std::string& label, const std::string& specText,
                                       const std::vector<std::string>& fragments) {
        const fs::path caseDir {root / label};
        fs::create_directories(caseDir);
        const fs::path specPath {caseDir / "spec.json"};
        const fs::path databasePath {caseDir / "out.db"};
        EXPECT(writeFileBytes(specPath, specText));
        const SeederResult result {runSeederCommand(databasePath, specPath)};
        EXPECT(!result.succeeded);
        bool matched {true};
        for (const std::string& fragment : fragments) {
            if (result.output.find(fragment) == std::string::npos) {
                matched = false;
                std::printf("    seed spec case '%s' expected '%s' in: %s\n", label.c_str(),
                            fragment.c_str(), result.output.c_str());
            }
        }
        EXPECT(matched);
        EXPECT(!fs::exists(databasePath));
    };

    expectSpecFailure("invalid-json", "{not json", {"cannot load seed spec"});
    expectSpecFailure("missing-profile-meta", R"JSON({"schema_version":2})JSON", {"profile_meta"});
    expectSpecFailure(
        "zero-schema-version",
        R"JSON({"profile_meta":{"profile_id":"id","display_name":"D","avatar_id":"dog"},"schema_version":0})JSON",
        {"schema_version must be a positive integer"});
    expectSpecFailure(
        "bool-schema-version",
        R"JSON({"profile_meta":{"profile_id":"id","display_name":"D","avatar_id":"dog"},"schema_version":true})JSON",
        {"schema_version must be a positive integer"});
    expectSpecFailure(
        "overflow-schema-version",
        R"JSON({"profile_meta":{"profile_id":"id","display_name":"D","avatar_id":"dog"},"schema_version":2147483648})JSON",
        {"schema_version must be a positive integer", "user_version", "2147483647"});
    expectSpecFailure(
        "invalid-setup-sql",
        R"JSON({"profile_meta":{"profile_id":"id","display_name":"D","avatar_id":"dog"},"setup_sql":"CREATE TABLE x(id INTEGER)"})JSON",
        {"setup_sql must be a list"});
    expectSpecFailure(
        "invalid-post-setup-sql",
        R"JSON({"profile_meta":{"profile_id":"id","display_name":"D","avatar_id":"dog"},"post_setup_sql":[1]})JSON",
        {"post_setup_sql must be a list"});

    {
        const fs::path databasePath {root / "missing-spec.db"};
        const SeederResult result {runSeederCommand(databasePath, root / "does-not-exist.json")};
        EXPECT(!result.succeeded);
        EXPECT(result.output.find("does not exist") != std::string::npos);
        EXPECT(!fs::exists(databasePath));
    }
}
#endif
