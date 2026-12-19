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
#include <functional>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    using ProfileDatabaseTestSupport::closeCleanly;
    using ProfileDatabaseTestSupport::contentSnapshot;
    using ProfileDatabaseTestSupport::createHistoricalV1;
    using ProfileDatabaseTestSupport::createHistoricalV2;
    using ProfileDatabaseTestSupport::execute;
    using ProfileDatabaseTestSupport::integer;
    using ProfileDatabaseTestSupport::openRaw;
    using ProfileDatabaseTestSupport::RawDatabase;
    using ProfileDatabaseTestSupport::readFileBytes;
    using ProfileDatabaseTestSupport::schemaSnapshot;
    using ProfileDatabaseTestSupport::seedHistoricalV1Rows;
    using ProfileDatabaseTestSupport::seedHistoricalV2Rows;
    using ProfileDatabaseTestSupport::text;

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

TEST_CASE(userPresetUpdateCompareAndSwapRejectsConcurrentChange)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const ProfilePresets::UserPreset original {"cas-uuid", "Original", "nes", "RetroArch",
                                               "{\"original\":true}"};
    EXPECT(store.createUserPreset(original, error));

    ProfilePresets::UserPreset expected;
    bool found {false};
    EXPECT(store.getUserPreset("cas-uuid", expected, found, error));
    EXPECT(found && samePreset(expected, original));

    ProfilePresets::UserPreset concurrent {original};
    concurrent.name = "Concurrent";
    concurrent.optionSetJson = "{\"concurrent\":true}";
    EXPECT(store.updateUserPreset(concurrent, error));

    ProfilePresets::UserPreset stale {original};
    stale.name = "Stale";
    stale.optionSetJson = "{\"stale\":true}";
    EXPECT(!store.updateUserPreset(stale, original, error));
    EXPECT(error.find("changed") != std::string::npos);
    ProfilePresets::UserPreset read;
    EXPECT(store.getUserPreset("cas-uuid", read, found, error));
    EXPECT(found && samePreset(read, concurrent));

    ProfilePresets::UserPreset updated {concurrent};
    updated.name = "Updated";
    updated.optionSetJson = "{\"updated\":true}";
    EXPECT(store.updateUserPreset(updated, concurrent, error));
    EXPECT(store.getUserPreset("cas-uuid", read, found, error));
    EXPECT(found && samePreset(read, updated));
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

TEST_CASE(storeRejectsReadOnlyHistoricalV1AndPreservesBytes)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    EXPECT(createHistoricalV1(path));
    std::string beforeContent;
    {
        RawDatabase seed;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, seed));
        if (seed.db == nullptr)
            return;
        EXPECT(seedHistoricalV1Rows(seed.db));
        beforeContent = contentSnapshot(seed.db);
        EXPECT(!beforeContent.empty());
        EXPECT(closeCleanly(seed, path));
    }
    const std::string beforeBytes {readFileBytes(path)};
    {
        ProfileDatabase readOnly {path.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.schemaVersion() == 1);
        if (!readOnly.isResolved())
            return;
        ProfilePresets::Store store {readOnly};
        std::string error;

        // Read operations refuse because the v1 schema has no launch-preset tables, without
        // blaming the read-only mode.
        ProfilePresets::UserPreset preset;
        bool found {true};
        EXPECT(!store.getUserPreset("preset-1", preset, found, error));
        EXPECT(!found);
        EXPECT(error.find("schema version 1") != std::string::npos);
        EXPECT(error.find("no launch-preset tables") != std::string::npos);
        EXPECT(error.find("requires schema version 2") != std::string::npos);
        EXPECT(error.find("read-only") == std::string::npos);

        std::vector<ProfilePresets::UserPreset> presets;
        EXPECT(!store.listUserPresets("snes", presets, error));
        EXPECT(error.find("requires schema version 2") != std::string::npos);
        EXPECT(error.find("read-only") == std::string::npos);

        ProfilePresets::UserGameDefault gameDefault;
        found = true;
        EXPECT(!store.getUserGameDefault("snes", "Game.sfc", gameDefault, found, error));
        EXPECT(!found);
        EXPECT(error.find("requires schema version 2") != std::string::npos);
        EXPECT(error.find("read-only") == std::string::npos);

        std::string systemDefault;
        found = true;
        EXPECT(!store.getUserSystemDefault("snes", systemDefault, found, error));
        EXPECT(!found);
        EXPECT(error.find("requires schema version 2") != std::string::npos);
        EXPECT(error.find("read-only") == std::string::npos);

        ProfilePresets::AdHocConfiguration adHoc;
        found = true;
        EXPECT(!store.getAdHocConfiguration("snes", "Game.sfc", adHoc, found, error));
        EXPECT(!found);
        EXPECT(error.find("requires schema version 2") != std::string::npos);
        EXPECT(error.find("read-only") == std::string::npos);

        std::vector<ProfilePresets::AdHocGameDefault> adHocDefaults;
        EXPECT(!store.listAdHocGameDefaults(adHocDefaults, error));
        EXPECT(error.find("requires schema version 2") != std::string::npos);
        EXPECT(error.find("read-only") == std::string::npos);

        // Every mutating operation refuses with both the read-only and missing-feature facts.
        const auto expectMutationRefused = [&](bool result) {
            EXPECT(!result);
            EXPECT(error.find("read-only") != std::string::npos);
            EXPECT(error.find("schema version 1") != std::string::npos);
            EXPECT(error.find("no launch-preset tables") != std::string::npos);
            EXPECT(error.find("requires schema version 2") != std::string::npos);
        };
        expectMutationRefused(
            store.createUserPreset({"id", "Name", "nes", "RetroArch", "{}"}, error));
        expectMutationRefused(
            store.updateUserPreset({"id", "Name", "nes", "RetroArch", "{}"}, error));
        expectMutationRefused(store.deleteUserPreset("id", error));
        expectMutationRefused(store.setUserGameDefault(
            "nes", "Game.nes",
            ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "id"},
            error));
        expectMutationRefused(store.clearUserGameDefault("nes", "Game.nes", error));
        expectMutationRefused(store.setUserSystemDefault("nes", "id", error));
        expectMutationRefused(store.clearUserSystemDefault("nes", error));
        expectMutationRefused(store.setAdHocConfiguration({"nes", "Game.nes", "{}", "id"}, error));
        expectMutationRefused(
            store.setAdHocConfigurationWithGameDefault({"nes", "Game.nes", "{}", "id"}, error));
        expectMutationRefused(store.clearAdHocConfiguration("nes", "Game.nes", error));
    }
    EXPECT(readFileBytes(path) == beforeBytes);
    EXPECT(!fs::exists(path.string() + "-wal"));
    EXPECT(!fs::exists(path.string() + "-shm"));
    EXPECT(!fs::exists(path.string() + "-journal"));

    RawDatabase verify;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, verify));
    if (verify.db != nullptr) {
        EXPECT(integer(verify.db, "PRAGMA user_version") == 1);
        EXPECT(contentSnapshot(verify.db) == beforeContent);
        EXPECT(integer(verify.db,
                       "SELECT count(*) FROM sqlite_master WHERE name = 'user_presets'") == 0);
        EXPECT(closeCleanly(verify, path));
    }
}

TEST_CASE(storeReadsReadOnlyHistoricalV2PresetsAndRefusesMutations)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-store"};
    const fs::path directory {tempDirectory.path()};
    const fs::path path {directory / "profile.db"};
    EXPECT(createHistoricalV2(path));
    std::string beforeContent;
    {
        RawDatabase seed;
        EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, seed));
        if (seed.db == nullptr)
            return;
        EXPECT(seedHistoricalV2Rows(seed.db));
        EXPECT(execute(seed.db,
                       "INSERT INTO user_game_defaults (system, game_key, preset_uuid, ad_hoc) "
                       "VALUES ('snes', 'Other.sfc', NULL, 1)"));
        beforeContent = contentSnapshot(seed.db);
        EXPECT(!beforeContent.empty());
        EXPECT(closeCleanly(seed, path));
    }
    const std::string beforeBytes {readFileBytes(path)};
    {
        ProfileDatabase readOnly {path.string(), ProfileDatabase::OpenMode::readOnly};
        EXPECT(readOnly.isResolved());
        EXPECT(readOnly.schemaVersion() == 2);
        if (!readOnly.isResolved())
            return;
        ProfilePresets::Store store {readOnly};
        std::string error;

        ProfilePresets::UserPreset preset;
        bool found {false};
        EXPECT(store.getUserPreset("preset-1", preset, found, error));
        EXPECT(found);
        EXPECT(error.empty());
        EXPECT(preset.uuid == "preset-1");
        EXPECT(preset.name == "Default");
        EXPECT(preset.system == "snes");
        EXPECT(preset.launcherLabel == "RetroArch");
        EXPECT(preset.optionSetJson == "{\"a\":1}");

        std::vector<ProfilePresets::UserPreset> presets;
        EXPECT(store.listUserPresets("snes", presets, error));
        EXPECT(presets.size() == 1);
        if (presets.size() == 1)
            EXPECT(samePreset(presets[0], preset));

        ProfilePresets::UserGameDefault gameDefault;
        EXPECT(store.getUserGameDefault("snes", "Game.sfc", gameDefault, found, error));
        EXPECT(found);
        EXPECT(gameDefault.kind == ProfilePresets::UserGameDefaultKind::preset);
        EXPECT(gameDefault.presetUuid == "preset-1");

        std::string systemDefault;
        EXPECT(store.getUserSystemDefault("snes", systemDefault, found, error));
        EXPECT(found);
        EXPECT(systemDefault == "preset-1");

        ProfilePresets::AdHocConfiguration adHoc;
        EXPECT(store.getAdHocConfiguration("snes", "Other.sfc", adHoc, found, error));
        EXPECT(found);
        EXPECT(adHoc.system == "snes");
        EXPECT(adHoc.gameKey == "Other.sfc");
        EXPECT(adHoc.optionSetJson == "{\"b\":2}");
        EXPECT(adHoc.sourcePresetUuid == "preset-1");

        std::vector<ProfilePresets::AdHocGameDefault> defaults;
        EXPECT(store.listAdHocGameDefaults(defaults, error));
        EXPECT(defaults.size() == 1);
        if (defaults.size() == 1) {
            EXPECT(defaults[0].system == "snes");
            EXPECT(defaults[0].gameKey == "Other.sfc");
        }

        // Mutations on the read-only v2 database refuse with the read-only diagnostic, not the
        // missing-feature diagnostic.
        const auto expectReadOnlyRefusal = [&](bool result) {
            EXPECT(!result);
            EXPECT(error.find("read-only") != std::string::npos);
            EXPECT(error.find("no launch-preset tables") == std::string::npos);
        };
        expectReadOnlyRefusal(
            store.createUserPreset({"new", "New", "nes", "RetroArch", "{}"}, error));
        expectReadOnlyRefusal(
            store.updateUserPreset({"preset-1", "Changed", "snes", "RetroArch", "{}"}, error));
        expectReadOnlyRefusal(store.deleteUserPreset("preset-1", error));
        expectReadOnlyRefusal(
            store.setUserGameDefault("snes", "Game.sfc",
                                     ProfilePresets::UserGameDefault {
                                         ProfilePresets::UserGameDefaultKind::preset, "preset-1"},
                                     error));
        expectReadOnlyRefusal(store.clearUserGameDefault("snes", "Game.sfc", error));
        expectReadOnlyRefusal(store.setUserSystemDefault("snes", "preset-1", error));
        expectReadOnlyRefusal(store.clearUserSystemDefault("snes", error));
        expectReadOnlyRefusal(
            store.setAdHocConfiguration({"snes", "Other.sfc", "{}", "preset-1"}, error));
        expectReadOnlyRefusal(store.setAdHocConfigurationWithGameDefault(
            {"snes", "Other.sfc", "{}", "preset-1"}, error));
        expectReadOnlyRefusal(store.clearAdHocConfiguration("snes", "Other.sfc", error));
    }
    EXPECT(readFileBytes(path) == beforeBytes);
    EXPECT(!fs::exists(path.string() + "-wal"));
    EXPECT(!fs::exists(path.string() + "-shm"));
    EXPECT(!fs::exists(path.string() + "-journal"));

    RawDatabase verify;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, verify));
    if (verify.db != nullptr) {
        EXPECT(integer(verify.db, "PRAGMA user_version") == 2);
        EXPECT(contentSnapshot(verify.db) == beforeContent);
        EXPECT(text(verify.db, "SELECT option_set_json FROM user_presets "
                               "WHERE uuid = 'preset-1'") == "{\"a\":1}");
        EXPECT(closeCleanly(verify, path));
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
        EXPECT(integer(raw.db, "SELECT count(*) FROM user_presets") == 1);
        EXPECT(text(raw.db, "SELECT name FROM user_presets WHERE uuid = 'user-1'") == "Player One");
        EXPECT(text(raw.db, "SELECT option_set_json FROM user_presets WHERE uuid = 'user-1'") ==
               "{\"verbatim\":true}");
        EXPECT(text(raw.db, "SELECT preset_uuid FROM user_game_defaults "
                            "WHERE system = 'nes' AND game_key = 'Game.nes'") == "user-1");
        EXPECT(text(raw.db, "SELECT preset_uuid FROM user_system_defaults "
                            "WHERE system = 'nes'") == "user-1");
        EXPECT(text(raw.db, "SELECT source_preset_uuid FROM ad_hoc_configs "
                            "WHERE system = 'nes' AND game_key = 'AdHoc.nes'") == "user-1");

        EXPECT(store.deleteUserPreset("user-1", error));
        EXPECT(integer(raw.db, "SELECT count(*) FROM user_presets") == 0);
        EXPECT(integer(raw.db,
                       "SELECT count(*) FROM user_game_defaults WHERE preset_uuid = 'user-1'") ==
               0);
        EXPECT(integer(raw.db, "SELECT count(*) FROM user_system_defaults WHERE preset_uuid = "
                               "'user-1'") == 0);
        EXPECT(integer(raw.db, "SELECT count(*) FROM ad_hoc_configs WHERE source_preset_uuid "
                               "= 'user-1'") == 0);
    }
}
