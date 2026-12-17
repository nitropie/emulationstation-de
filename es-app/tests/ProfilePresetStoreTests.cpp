//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfilePresetStoreTests.cpp
//
//  Test cases for the profile-local launch preset store: schema v2 migration, preset/default/
//  ad-hoc CRUD round-trips, opaque option-set bytes and duplicate equivalent presets.
//

#include "TestHarness.h"

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    struct RawDatabase {
        ~RawDatabase()
        {
            if (db != nullptr)
                sqlite3_close(db);
        }
        sqlite3* db {nullptr};
    };

    sqlite3_int64 rawInteger(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
            return -1;
        sqlite3_int64 value {-1};
        if (sqlite3_step(statement) == SQLITE_ROW)
            value = sqlite3_column_int64(statement, 0);
        sqlite3_finalize(statement);
        return value;
    }

    std::string rawText(sqlite3* db, const std::string& sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
            return {};
        std::string value;
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* column {sqlite3_column_text(statement, 0)};
            if (column != nullptr)
                value = std::string {reinterpret_cast<const char*>(column),
                                     static_cast<std::size_t>(sqlite3_column_bytes(statement, 0))};
        }
        sqlite3_finalize(statement);
        return value;
    }

    std::string readBytes(const fs::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    ProfilePresets::UserPreset makePreset(const std::string& uuid,
                                          const std::string& name,
                                          const std::string& system = "nes")
    {
        return ProfilePresets::UserPreset {
            uuid,
            name,
            system,
            "RetroArch",
            "{\n  \"schema\" : \"nitropie.option-set\",\n  \"version\" : 1,\n  \"system\" : \"" +
                system + "\",\n  \"components\" : { \"z\" : true, \"a\" : [ 1, null ] }\n}\n",
        };
    }

    bool samePreset(const ProfilePresets::UserPreset& left, const ProfilePresets::UserPreset& right)
    {
        return left.uuid == right.uuid && left.name == right.name && left.system == right.system &&
               left.launcherLabel == right.launcherLabel &&
               left.optionSetJson == right.optionSetJson;
    }
} // namespace

TEST_CASE(userPresetCrudRoundTripsAndKeepsOpaqueOptionSets)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    ProfileDatabase database {path.string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    const ProfilePresets::UserPreset first {
        "11111111-1111-4111-8111-111111111111",
        "Default",
        "nes",
        "RetroArch",
        "{ \"z\" : true,\n\t\"a\" : [1, null],\r\n  \"note\" : \"kept verbatim\"  }\n",
    };
    EXPECT(store.createUserPreset(first, error));
    EXPECT(error.empty());

    ProfilePresets::UserPreset read;
    bool found {false};
    EXPECT(store.getUserPreset(first.uuid, read, found, error));
    EXPECT(found);
    EXPECT(samePreset(read, first));

    ProfilePresets::UserPreset updated {first};
    updated.name = "Renamed";
    updated.launcherLabel = "RetroArch Alternative";
    updated.optionSetJson =
        "{\"components\":{},\"schema\":\"nitropie.option-set\",\"system\":\"nes\",\"version\":1}";
    EXPECT(store.updateUserPreset(updated, error));
    EXPECT(store.getUserPreset(first.uuid, read, found, error));
    EXPECT(found);
    EXPECT(samePreset(read, updated));

    const ProfilePresets::UserPreset alpha {
        makePreset("22222222-2222-4222-8222-222222222222", "Alpha", "nes")};
    const ProfilePresets::UserPreset snes {
        makePreset("33333333-3333-4333-8333-333333333333", "Default", "snes")};
    EXPECT(store.createUserPreset(alpha, error));
    EXPECT(store.createUserPreset(snes, error));

    std::vector<ProfilePresets::UserPreset> listed;
    EXPECT(store.listUserPresets("nes", listed, error));
    EXPECT(listed.size() == 2);
    if (listed.size() == 2) {
        EXPECT(listed[0].uuid == alpha.uuid);
        EXPECT(listed[1].uuid == first.uuid);
    }

    EXPECT(store.getUserPreset("missing", read, found, error));
    EXPECT(!found);

    EXPECT(store.deleteUserPreset(first.uuid, error));
    EXPECT(store.getUserPreset(first.uuid, read, found, error));
    EXPECT(!found);
    EXPECT(!store.deleteUserPreset(first.uuid, error));
    EXPECT(!error.empty());
    EXPECT(store.listUserPresets("nes", listed, error));
    EXPECT(listed.size() == 1);
    if (!listed.empty())
        EXPECT(listed[0].uuid == alpha.uuid);
}

TEST_CASE(duplicateEquivalentPresetsKeepDistinctUuids)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    const ProfilePresets::UserPreset first {
        "aaaaaaaa-1111-4111-8111-111111111111",
        "Same name",
        "n64",
        "RetroArch",
        "{\"same\":\"bytes\"}",
    };
    const ProfilePresets::UserPreset second {
        "bbbbbbbb-2222-4222-8222-222222222222",
        first.name,
        first.system,
        first.launcherLabel,
        first.optionSetJson,
    };
    EXPECT(store.createUserPreset(first, error));
    EXPECT(store.createUserPreset(second, error));

    ProfilePresets::UserPreset readFirst;
    ProfilePresets::UserPreset readSecond;
    bool foundFirst {false};
    bool foundSecond {false};
    EXPECT(store.getUserPreset(first.uuid, readFirst, foundFirst, error));
    EXPECT(store.getUserPreset(second.uuid, readSecond, foundSecond, error));
    EXPECT(foundFirst && foundSecond);
    EXPECT(readFirst.uuid != readSecond.uuid);
    EXPECT(readFirst.name == readSecond.name);
    EXPECT(readFirst.optionSetJson == readSecond.optionSetJson);

    std::vector<ProfilePresets::UserPreset> listed;
    EXPECT(store.listUserPresets("n64", listed, error));
    EXPECT(listed.size() == 2);
    if (listed.size() == 2) {
        EXPECT(listed[0].uuid == first.uuid);
        EXPECT(listed[1].uuid == second.uuid);
    }

    EXPECT(store.deleteUserPreset(first.uuid, error));
    EXPECT(store.getUserPreset(second.uuid, readSecond, foundSecond, error));
    EXPECT(foundSecond);
    EXPECT(samePreset(readSecond, second));
}

TEST_CASE(defaultsRoundTripForPresetsAndAdHocConfigurations)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    const ProfilePresets::UserPreset one {makePreset("p1", "One", "nes")};
    const ProfilePresets::UserPreset two {makePreset("p2", "Two", "nes")};
    EXPECT(store.createUserPreset(one, error));
    EXPECT(store.createUserPreset(two, error));

    EXPECT(store.setUserGameDefault(
        "nes", "Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "p1"},
        error));
    ProfilePresets::UserGameDefault gameDefault;
    bool found {false};
    EXPECT(store.getUserGameDefault("nes", "Game (USA).nes", gameDefault, found, error));
    EXPECT(found);
    EXPECT(gameDefault.kind == ProfilePresets::UserGameDefaultKind::preset);
    EXPECT(gameDefault.presetUuid == "p1");

    EXPECT(store.setUserGameDefault(
        "nes", "Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "p2"},
        error));
    EXPECT(store.getUserGameDefault("nes", "Game (USA).nes", gameDefault, found, error));
    EXPECT(found);
    EXPECT(gameDefault.presetUuid == "p2");

    EXPECT(store.clearUserGameDefault("nes", "Game (USA).nes", error));
    EXPECT(store.getUserGameDefault("nes", "Game (USA).nes", gameDefault, found, error));
    EXPECT(!found);

    EXPECT(store.setUserSystemDefault("nes", "p1", error));
    std::string systemDefault;
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found);
    EXPECT(systemDefault == "p1");
    EXPECT(store.setUserSystemDefault("nes", "p2", error));
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found);
    EXPECT(systemDefault == "p2");
    EXPECT(store.clearUserSystemDefault("nes", error));
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(!found);

    // A preset UUID may name a device preset (absent from user_presets), so the store keeps
    // it and the resolver is responsible for looking it up in the device presets.
    EXPECT(store.setUserSystemDefault("nes", "device-preset-uuid", error));
    EXPECT(error.empty());
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found && systemDefault == "device-preset-uuid");
    EXPECT(store.setUserSystemDefault("nes", "p2", error));
    EXPECT(!store.setUserGameDefault(
        "nes", "Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(!error.empty());
}

TEST_CASE(adHocConfigurationCrudRoundTripsAndClearsItsDefault)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    const ProfilePresets::UserPreset source {makePreset("source-1", "Source", "pc")};
    const ProfilePresets::UserPreset other {makePreset("source-2", "Other", "pc")};
    EXPECT(store.createUserPreset(source, error));
    EXPECT(store.createUserPreset(other, error));

    const ProfilePresets::AdHocConfiguration first {
        "pc",
        "Game.zip",
        "{\"schema\":\"nitropie.option-set\",\n  \"components\":{\"dosbox-pure\":{\"version\":1,"
        "\"values\":{\"dosbox-pure.mount_drive\":\"A:\"}}}} ",
        source.uuid,
    };
    EXPECT(store.setAdHocConfiguration(first, error));
    EXPECT(error.empty());

    ProfilePresets::AdHocConfiguration read;
    bool found {false};
    EXPECT(store.getAdHocConfiguration("pc", "Game.zip", read, found, error));
    EXPECT(found);
    EXPECT(read.system == first.system);
    EXPECT(read.gameKey == first.gameKey);
    EXPECT(read.optionSetJson == first.optionSetJson);
    EXPECT(read.sourcePresetUuid == first.sourcePresetUuid);

    ProfilePresets::AdHocConfiguration updated {first};
    updated.optionSetJson = "{\"untouched\":   \"spacing and order stay\"}\n";
    updated.sourcePresetUuid = other.uuid;
    EXPECT(store.setAdHocConfiguration(updated, error));
    EXPECT(store.getAdHocConfiguration("pc", "Game.zip", read, found, error));
    EXPECT(found);
    EXPECT(read.optionSetJson == updated.optionSetJson);
    EXPECT(read.sourcePresetUuid == other.uuid);

    EXPECT(store.setUserGameDefault(
        "pc", "Game.zip",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    ProfilePresets::UserGameDefault gameDefault;
    EXPECT(store.getUserGameDefault("pc", "Game.zip", gameDefault, found, error));
    EXPECT(found);
    EXPECT(gameDefault.kind == ProfilePresets::UserGameDefaultKind::adHoc);
    EXPECT(gameDefault.presetUuid.empty());

    EXPECT(store.clearAdHocConfiguration("pc", "Game.zip", error));
    EXPECT(store.getAdHocConfiguration("pc", "Game.zip", read, found, error));
    EXPECT(!found);
    EXPECT(store.getUserGameDefault("pc", "Game.zip", gameDefault, found, error));
    EXPECT(!found);
}

TEST_CASE(deletingAPresetKeepsOtherPresetsAndClearsItsReferences)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    const ProfilePresets::UserPreset base {makePreset("base", "Base", "nes")};
    const ProfilePresets::UserPreset keep {makePreset("keep", "Keep", "nes")};
    const ProfilePresets::UserPreset other {makePreset("other", "Other", "snes")};
    EXPECT(store.createUserPreset(base, error));
    EXPECT(store.createUserPreset(keep, error));
    EXPECT(store.createUserPreset(other, error));

    EXPECT(store.setUserSystemDefault("nes", base.uuid, error));
    EXPECT(store.setUserSystemDefault("snes", other.uuid, error));
    EXPECT(store.setUserGameDefault(
        "nes", "PresetGame.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, base.uuid},
        error));
    EXPECT(
        store.setAdHocConfiguration({"nes", "AdHocGame.nes", "{\"ad\":true}", base.uuid}, error));
    EXPECT(store.setUserGameDefault(
        "nes", "AdHocGame.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(
        store.setAdHocConfiguration({"nes", "KeepAdHoc.nes", "{\"keep\":true}", keep.uuid}, error));

    EXPECT(store.deleteUserPreset(base.uuid, error));

    bool found {false};
    std::string systemDefault;
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(!found);
    EXPECT(store.getUserSystemDefault("snes", systemDefault, found, error));
    EXPECT(found && systemDefault == other.uuid);

    ProfilePresets::UserGameDefault gameDefault;
    EXPECT(store.getUserGameDefault("nes", "PresetGame.nes", gameDefault, found, error));
    EXPECT(!found);
    ProfilePresets::AdHocConfiguration adHoc;
    EXPECT(store.getAdHocConfiguration("nes", "AdHocGame.nes", adHoc, found, error));
    EXPECT(!found);
    EXPECT(store.getUserGameDefault("nes", "AdHocGame.nes", gameDefault, found, error));
    EXPECT(!found);

    ProfilePresets::AdHocConfiguration kept;
    EXPECT(store.getAdHocConfiguration("nes", "KeepAdHoc.nes", kept, found, error));
    EXPECT(found && kept.sourcePresetUuid == keep.uuid);
    ProfilePresets::UserPreset read;
    EXPECT(store.getUserPreset(keep.uuid, read, found, error));
    EXPECT(found);
    EXPECT(store.getUserPreset(other.uuid, read, found, error));
    EXPECT(found);
}

TEST_CASE(devicePresetUuidsPersistInDefaultsAndAdHocConfigs)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    const std::string deviceUuid {"aaaaaaaa-1111-4111-8111-111111111111"};
    EXPECT(store.setUserGameDefault(
        "nes", "DeviceDefaultGame.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, deviceUuid},
        error));
    EXPECT(error.empty());
    ProfilePresets::UserGameDefault gameDefault;
    bool found {false};
    EXPECT(store.getUserGameDefault("nes", "DeviceDefaultGame.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::preset &&
           gameDefault.presetUuid == deviceUuid);

    EXPECT(store.setUserSystemDefault("nes", deviceUuid, error));
    EXPECT(error.empty());
    std::string systemDefault;
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found && systemDefault == deviceUuid);

    // An ad-hoc configuration copied from a device preset persists with its device source UUID.
    const ProfilePresets::AdHocConfiguration adHoc {"nes", "DeviceAdHoc.nes",
                                                    R"({"adHoc":"from-device"})", deviceUuid};
    EXPECT(store.setAdHocConfiguration(adHoc, error));
    EXPECT(error.empty());
    ProfilePresets::AdHocConfiguration read;
    EXPECT(store.getAdHocConfiguration("nes", "DeviceAdHoc.nes", read, found, error));
    EXPECT(found && read.optionSetJson == adHoc.optionSetJson &&
           read.sourcePresetUuid == deviceUuid);
    EXPECT(store.setUserGameDefault(
        "nes", "DeviceAdHoc.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(error.empty());
    EXPECT(store.getUserGameDefault("nes", "DeviceAdHoc.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::adHoc);
}

TEST_CASE(reopeningADatabaseLeavesStoredOptionSetsUntouched)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    const std::string optionSet {"{ \"b\": 2, \"a\": 1, \"text\": \"  keep  \\n\" }\r\n"};
    const std::string adHocOptionSet {"{\"ad\":\"hoc\",  \"arbitrary\" : [3,2,1]}"};
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        ProfilePresets::Store store {database};
        std::string error;
        const ProfilePresets::UserPreset preset {"preset-uuid", "Opaque", "nes", "RetroArch",
                                                 optionSet};
        EXPECT(store.createUserPreset(preset, error));
        EXPECT(
            store.setAdHocConfiguration({"nes", "Opaque.nes", adHocOptionSet, preset.uuid}, error));
        std::string checkpointError;
        EXPECT(database.checkpointTruncate(checkpointError));
    }
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        ProfilePresets::Store store {database};
        std::string error;
        ProfilePresets::UserPreset preset;
        bool found {false};
        EXPECT(store.getUserPreset("preset-uuid", preset, found, error));
        EXPECT(found && preset.optionSetJson == optionSet);
        ProfilePresets::AdHocConfiguration adHoc;
        EXPECT(store.getAdHocConfiguration("nes", "Opaque.nes", adHoc, found, error));
        EXPECT(found && adHoc.optionSetJson == adHocOptionSet);
    }
}

TEST_CASE(storeValidatesInputsAndSurfacesErrors)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    // Preset validation.
    EXPECT(!store.createUserPreset({"", "Name", "nes", "RetroArch", "{}"}, error));
    EXPECT(error.find("uuid") != std::string::npos);
    EXPECT(!store.createUserPreset({"id", "", "nes", "RetroArch", "{}"}, error));
    EXPECT(error.find("uuid") != std::string::npos || error.find("name") != std::string::npos);
    EXPECT(!store.createUserPreset({"id", "Name", "", "RetroArch", "{}"}, error));
    EXPECT(!store.createUserPreset({"id", "Name", "nes", "", "{}"}, error));
    EXPECT(!store.updateUserPreset({"missing", "Name", "nes", "RetroArch", "{}"}, error));
    EXPECT(error.find("does not exist") != std::string::npos);
    EXPECT(!store.deleteUserPreset("", error));
    EXPECT(error.find("uuid") != std::string::npos);
    EXPECT(!store.deleteUserPreset("missing", error));
    EXPECT(error.find("does not exist") != std::string::npos);

    // A preset's system cannot be changed by update.
    EXPECT(store.createUserPreset({"id", "Name", "nes", "RetroArch", "{}"}, error));
    EXPECT(!store.updateUserPreset({"id", "Name", "snes", "RetroArch", "{}"}, error));
    EXPECT(error.find("cannot change the system") != std::string::npos);
    std::vector<ProfilePresets::UserPreset> listed;
    EXPECT(!store.listUserPresets("", listed, error));
    EXPECT(error.find("system") != std::string::npos);

    // Default and ad-hoc validation.
    EXPECT(!store.setUserGameDefault(
        "", "Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "id"},
        error));
    EXPECT(!store.setUserGameDefault(
        "nes", "",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "id"},
        error));
    EXPECT(!store.setUserGameDefault(
        "nes", "Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, ""}, error));
    EXPECT(error.find("preset uuid") != std::string::npos);
    EXPECT(!store.setUserGameDefault(
        "nes", "Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(error.find("no ad-hoc configuration") != std::string::npos);
    EXPECT(!store.setUserSystemDefault("", "id", error));
    EXPECT(!store.setUserSystemDefault("nes", "", error));
    std::string systemDefault;
    bool foundSystemDefault {false};
    EXPECT(!store.getUserSystemDefault("", systemDefault, foundSystemDefault, error));
    EXPECT(!store.clearUserSystemDefault("", error));
    EXPECT(!store.setAdHocConfiguration({"", "Game.nes", "{}", "id"}, error));
    EXPECT(!store.setAdHocConfiguration({"nes", "", "{}", "id"}, error));
    EXPECT(!store.setAdHocConfiguration({"nes", "Game.nes", "{}", ""}, error));
    EXPECT(error.find("source preset uuid") != std::string::npos);
    ProfilePresets::AdHocConfiguration adHoc;
    bool found {false};
    EXPECT(!store.getAdHocConfiguration("", "Game.nes", adHoc, found, error));
    EXPECT(error.find("system and a game key") != std::string::npos);
}

TEST_CASE(storeRejectsReadOnlyV1DatabaseWithoutLaunchPresetTables)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        std::string error;
        EXPECT(database.checkpointTruncate(error));
    }
    {
        RawDatabase raw;
        EXPECT(sqlite3_open_v2(path.string().c_str(), &raw.db, SQLITE_OPEN_READWRITE, nullptr) ==
               SQLITE_OK);
        if (raw.db == nullptr)
            return;
        EXPECT(sqlite3_exec(raw.db, "DROP INDEX idx_user_presets_system;", nullptr, nullptr,
                            nullptr) == SQLITE_OK);
        EXPECT(sqlite3_exec(raw.db, "DROP TABLE user_game_defaults;", nullptr, nullptr, nullptr) ==
               SQLITE_OK);
        EXPECT(sqlite3_exec(raw.db, "DROP TABLE user_system_defaults;", nullptr, nullptr,
                            nullptr) == SQLITE_OK);
        EXPECT(sqlite3_exec(raw.db, "DROP TABLE ad_hoc_configs;", nullptr, nullptr, nullptr) ==
               SQLITE_OK);
        EXPECT(sqlite3_exec(raw.db, "DROP TABLE user_presets;", nullptr, nullptr, nullptr) ==
               SQLITE_OK);
        EXPECT(sqlite3_exec(raw.db, "PRAGMA user_version = 1; PRAGMA wal_checkpoint(TRUNCATE);",
                            nullptr, nullptr, nullptr) == SQLITE_OK);
    }
    const std::string beforeBytes {readBytes(path)};
    {
        ProfileDatabase readOnly {path.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.schemaVersion() == 1);
        if (!readOnly.isResolved())
            return;
        ProfilePresets::Store store {readOnly};
        std::string error;
        EXPECT(!store.createUserPreset({"id", "Name", "nes", "RetroArch", "{}"}, error));
        EXPECT(error.find("read-only") != std::string::npos);
        EXPECT(error.find("schema version 1") != std::string::npos);
        ProfilePresets::UserPreset preset;
        bool found {false};
        EXPECT(!store.getUserPreset("id", preset, found, error));
        std::vector<ProfilePresets::UserPreset> presets;
        EXPECT(!store.listUserPresets("nes", presets, error));
        EXPECT(!store.setUserSystemDefault("nes", "id", error));
        EXPECT(!store.setAdHocConfiguration({"nes", "Game.nes", "{}", "id"}, error));
    }
    EXPECT(readBytes(path) == beforeBytes);

    RawDatabase verify;
    EXPECT(sqlite3_open_v2(path.string().c_str(), &verify.db, SQLITE_OPEN_READONLY, nullptr) ==
           SQLITE_OK);
    if (verify.db != nullptr) {
        EXPECT(rawInteger(verify.db, "PRAGMA user_version") == 1);
        EXPECT(rawInteger(verify.db,
                          "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") == 0);
        EXPECT(rawInteger(verify.db,
                          "SELECT count(*) FROM sqlite_master WHERE name = 'user_game_defaults'") ==
               0);
    }
}

TEST_CASE(storeOperationsAreVisibleThroughIndependentSqliteHandle)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    {
        ProfileDatabase database {path.string()};
        EXPECT(database.isResolved());
        if (!database.isResolved())
            return;
        ProfilePresets::Store store {database};
        std::string error;
        EXPECT(store.createUserPreset(
            {"user-1", "Player One", "nes", "RetroArch", "{\"verbatim\":true}"}, error));
        EXPECT(store.setUserGameDefault(
            "nes", "Game.nes",
            ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "user-1"},
            error));
        EXPECT(store.setUserSystemDefault("nes", "user-1", error));
        EXPECT(store.setAdHocConfiguration({"nes", "AdHoc.nes", "{\"ad\":true}", "user-1"}, error));

        RawDatabase raw;
        EXPECT(sqlite3_open_v2(path.string().c_str(), &raw.db, SQLITE_OPEN_READWRITE, nullptr) ==
               SQLITE_OK);
        if (raw.db == nullptr)
            return;
        EXPECT(rawInteger(raw.db, "SELECT count(*) FROM user_presets") == 1);
        EXPECT(rawText(raw.db, "SELECT name FROM user_presets WHERE uuid = 'user-1'") ==
               "Player One");
        EXPECT(rawText(raw.db, "SELECT option_set_json FROM user_presets WHERE uuid = 'user-1'") ==
               "{\"verbatim\":true}");
        EXPECT(rawText(raw.db, "SELECT preset_uuid FROM user_game_defaults "
                               "WHERE system = 'nes' AND game_key = 'Game.nes'") == "user-1");
        EXPECT(rawText(raw.db, "SELECT preset_uuid FROM user_system_defaults "
                               "WHERE system = 'nes'") == "user-1");
        EXPECT(rawText(raw.db, "SELECT source_preset_uuid FROM ad_hoc_configs "
                               "WHERE system = 'nes' AND game_key = 'AdHoc.nes'") == "user-1");

        EXPECT(store.deleteUserPreset("user-1", error));
        EXPECT(rawInteger(raw.db, "SELECT count(*) FROM user_presets") == 0);
        EXPECT(rawInteger(raw.db,
                          "SELECT count(*) FROM user_game_defaults WHERE preset_uuid = 'user-1'") ==
               0);
        EXPECT(rawInteger(raw.db, "SELECT count(*) FROM user_system_defaults WHERE preset_uuid = "
                                  "'user-1'") == 0);
        EXPECT(rawInteger(raw.db, "SELECT count(*) FROM ad_hoc_configs WHERE source_preset_uuid "
                                  "= 'user-1'") == 0);
    }
}
