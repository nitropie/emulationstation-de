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

#include <sqlite3.h>

#if !defined(_WIN64)
#include <sys/wait.h>
#endif

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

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
    // Runs the UI harness's seeding CLI. Missing python3 exits non-zero through the shell, so the
    // caller's EXPECT reports a failure instead of a silent skip.
    bool runSeeder(const fs::path& database, const fs::path& spec, std::string& output)
    {
        const std::string command {
            LaunchPresetTestSupport::shellQuote(PYTHON3_EXECUTABLE) + " " +
            LaunchPresetTestSupport::shellQuote(std::string {ES_APP_UI_TEST_DIR} +
                                                "/run_ui_tests.py") +
            " --seed-profile-db " + LaunchPresetTestSupport::shellQuote(database.string()) +
            " --seed-spec " + LaunchPresetTestSupport::shellQuote(spec.string()) + " 2>&1"};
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
            std::fprintf(stderr, "run_ui_tests.py --seed-profile-db failed:\n%s\n", output.c_str());
            return false;
        }
        return true;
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

namespace
{
    std::string normalizedDdl(const std::string& sql)
    {
        std::string normalized;
        bool pendingSpace {false};
        for (const unsigned char character : sql) {
            if (std::isspace(character)) {
                pendingSpace = !normalized.empty();
                continue;
            }
            if (pendingSpace) {
                normalized.push_back(' ');
                pendingSpace = false;
            }
            normalized.push_back(static_cast<char>(character));
        }
        return normalized;
    }

    std::vector<std::string> schemaDdl(sqlite3* db)
    {
        std::vector<std::string> rows;
        sqlite3_stmt* statement {nullptr};
        const char* sql {
            "SELECT type || ':' || name || ':' || COALESCE(sql, '') FROM sqlite_master "
            "WHERE name NOT LIKE 'sqlite_%' ORDER BY type, name"};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return rows;
        while (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            rows.emplace_back(
                column == nullptr ?
                    std::string {} :
                    normalizedDdl(std::string {
                        reinterpret_cast<const char*>(column),
                        static_cast<std::size_t>(sqlite3_column_bytes(statement, 0))}));
        }
        sqlite3_finalize(statement);
        return rows;
    }
} // namespace

TEST_CASE(seededUiSchemaDdlMatchesCppCurrentSchema)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-profile-ddl"};
    const fs::path databasePath {directory.path() / "seeded.db"};
    const fs::path cppDatabasePath {directory.path() / "cpp.db"};
    const fs::path specPath {directory.path() / "spec.json"};
    {
        std::ofstream spec {specPath, std::ios::binary | std::ios::trunc};
        spec
            << R"({"profile_meta":{"profile_id":"bbb35f7a-a579-4721-8510-2f777c27225a","display_name":"David","avatar_id":"dog"}})";
    }
    std::string output;
    EXPECT(runSeeder(databasePath, specPath, output));
    if (!fs::exists(databasePath))
        return;

    ProfileDatabase seeded {databasePath.string(), ProfileDatabase::OpenMode::readOnly};
    ProfileDatabase cpp {cppDatabasePath.string()};
    EXPECT(seeded.isResolved());
    EXPECT(cpp.isResolved());
    if (!seeded.isResolved() || !cpp.isResolved())
        return;
    const std::vector<std::string> seededSchema {schemaDdl(seeded.handle())};
    const std::vector<std::string> cppSchema {schemaDdl(cpp.handle())};
    EXPECT(!seededSchema.empty());
    EXPECT(seededSchema == cppSchema);
    if (seededSchema != cppSchema) {
        std::printf("    Python schema objects: %zu, C++ schema objects: %zu\n",
                    seededSchema.size(), cppSchema.size());
        for (const std::string& row : seededSchema)
            std::printf("    python %s\n", row.c_str());
        for (const std::string& row : cppSchema)
            std::printf("    cpp    %s\n", row.c_str());
    }
}
#endif
