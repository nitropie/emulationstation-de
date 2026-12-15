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

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    int sDirectoryCounter {0};

    fs::path makeTempDirectory()
    {
        const fs::path path {fs::temp_directory_path() /
                             ("es-de-preset-store-" + std::to_string(++sDirectoryCounter))};
        fs::remove_all(path);
        fs::create_directories(path);
        return path;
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

    bool samePreset(const ProfilePresets::UserPreset& left,
                    const ProfilePresets::UserPreset& right)
    {
        return left.uuid == right.uuid && left.name == right.name && left.system == right.system &&
               left.launcherLabel == right.launcherLabel &&
               left.optionSetJson == right.optionSetJson;
    }
} // namespace

TEST_CASE(userPresetCrudRoundTripsAndKeepsOpaqueOptionSets)
{
    const fs::path directory {makeTempDirectory()};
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

    const ProfilePresets::UserPreset alpha {makePreset("22222222-2222-4222-8222-222222222222",
                                                       "Alpha", "nes")};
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
    const fs::path directory {makeTempDirectory()};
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
    const fs::path directory {makeTempDirectory()};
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset, "p1"},
        error));
    ProfilePresets::UserGameDefault gameDefault;
    bool found {false};
    EXPECT(store.getUserGameDefault("nes", "Game (USA).nes", gameDefault, found, error));
    EXPECT(found);
    EXPECT(gameDefault.kind == ProfilePresets::UserGameDefaultKind::Preset);
    EXPECT(gameDefault.presetUuid == "p1");

    EXPECT(store.setUserGameDefault(
        "nes", "Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset, "p2"},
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::AdHoc, ""},
        error));
    EXPECT(!error.empty());
}

TEST_CASE(adHocConfigurationCrudRoundTripsAndClearsItsDefault)
{
    const fs::path directory {makeTempDirectory()};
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::AdHoc, ""},
        error));
    ProfilePresets::UserGameDefault gameDefault;
    EXPECT(store.getUserGameDefault("pc", "Game.zip", gameDefault, found, error));
    EXPECT(found);
    EXPECT(gameDefault.kind == ProfilePresets::UserGameDefaultKind::AdHoc);
    EXPECT(gameDefault.presetUuid.empty());

    EXPECT(store.clearAdHocConfiguration("pc", "Game.zip", error));
    EXPECT(store.getAdHocConfiguration("pc", "Game.zip", read, found, error));
    EXPECT(!found);
    EXPECT(store.getUserGameDefault("pc", "Game.zip", gameDefault, found, error));
    EXPECT(!found);
}

TEST_CASE(deletingAPresetKeepsOtherPresetsAndClearsItsReferences)
{
    const fs::path directory {makeTempDirectory()};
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset, base.uuid},
        error));
    EXPECT(store.setAdHocConfiguration({"nes", "AdHocGame.nes", "{\"ad\":true}", base.uuid},
                                       error));
    EXPECT(store.setUserGameDefault(
        "nes", "AdHocGame.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::AdHoc, ""}, error));
    EXPECT(store.setAdHocConfiguration({"nes", "KeepAdHoc.nes", "{\"keep\":true}", keep.uuid},
                                       error));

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
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;

    const std::string deviceUuid {"aaaaaaaa-1111-4111-8111-111111111111"};
    EXPECT(store.setUserGameDefault(
        "nes", "DeviceDefaultGame.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset, deviceUuid},
        error));
    EXPECT(error.empty());
    ProfilePresets::UserGameDefault gameDefault;
    bool found {false};
    EXPECT(store.getUserGameDefault("nes", "DeviceDefaultGame.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::Preset &&
           gameDefault.presetUuid == deviceUuid);

    EXPECT(store.setUserSystemDefault("nes", deviceUuid, error));
    EXPECT(error.empty());
    std::string systemDefault;
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found && systemDefault == deviceUuid);

    // An ad-hoc configuration copied from a device preset persists with its device source UUID.
    const ProfilePresets::AdHocConfiguration adHoc {
        "nes", "DeviceAdHoc.nes", R"({"adHoc":"from-device"})", deviceUuid};
    EXPECT(store.setAdHocConfiguration(adHoc, error));
    EXPECT(error.empty());
    ProfilePresets::AdHocConfiguration read;
    EXPECT(store.getAdHocConfiguration("nes", "DeviceAdHoc.nes", read, found, error));
    EXPECT(found && read.optionSetJson == adHoc.optionSetJson &&
           read.sourcePresetUuid == deviceUuid);
    EXPECT(store.setUserGameDefault(
        "nes", "DeviceAdHoc.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::AdHoc, ""}, error));
    EXPECT(error.empty());
    EXPECT(store.getUserGameDefault("nes", "DeviceAdHoc.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::AdHoc);
}

TEST_CASE(reopeningADatabaseLeavesStoredOptionSetsUntouched)
{
    const fs::path directory {makeTempDirectory()};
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
        const ProfilePresets::UserPreset preset {
            "preset-uuid", "Opaque", "nes", "RetroArch", optionSet};
        EXPECT(store.createUserPreset(preset, error));
        EXPECT(store.setAdHocConfiguration(
            {"nes", "Opaque.nes", adHocOptionSet, preset.uuid}, error));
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
