//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetTests.cpp
//
//  Test cases for device presets loaded through `presets --system`, legacy alias resolution and
//  Q3 preset precedence with incompatible-default skipping using the fake configurator fixture.
//

#include "TestHarness.h"

#include "TestEnvironment.h"

#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"

#include "LaunchPresetTestSupport.h"
#include "ProfileDatabaseTestSupport.h"

#include <chrono>
#include <filesystem>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    using LaunchPresetTestSupport::fixturePath;
    using LaunchPresetTestSupport::loadDevices;
    using LaunchPresetTestSupport::loadDevicesFromFixture;
    using LaunchPresetTestSupport::presetJson;
    using LaunchPresetTestSupport::resolveWithCachedValidation;
    using LaunchPresetTestSupport::scriptPrefix;
    using LaunchPresetTestSupport::shellQuote;

    bool createUserPreset(ProfilePresets::Store& store,
                          const std::string& uuid,
                          const std::string& name,
                          const std::string& fakeId,
                          const std::string& status,
                          std::string& error)
    {
        return store.createUserPreset(
            ProfilePresets::UserPreset {uuid, name, "nes", "RetroArch",
                                        presetJson("nes", fakeId, status, uuid, name)},
            error);
    }
} // namespace

TEST_CASE(devicePresetsResolveAliasesAndLaunchDefaults)
{
    LaunchPresets::DevicePresets devices;
    std::string error;
    EXPECT(loadDevices(devices, error));
    EXPECT(error.empty());

    const Configurator::PresetsDocument* nes {devices.findSystem("nes")};
    EXPECT(nes != nullptr);
    if (nes != nullptr) {
        EXPECT(nes->system == "nes");
        EXPECT(nes->presets.size() == 4);
        EXPECT(nes->systemDefault == "dev-default");
    }
    const Configurator::Preset* defaultPreset {devices.findSystemDefault("nes")};
    EXPECT(defaultPreset != nullptr);
    if (defaultPreset != nullptr) {
        EXPECT(defaultPreset->uuid == "dev-default");
        EXPECT(defaultPreset->name == "fceumm");
        EXPECT(defaultPreset->templateId == "nes-retroarch");
        EXPECT(Configurator::serializePreset(*defaultPreset).find("device-default") !=
               std::string::npos);
    }

    const Configurator::Preset* altGameGenie {
        devices.resolveAltEmulatorValue("nes", "lr-fceumm-gamegenie")};
    EXPECT(altGameGenie != nullptr);
    if (altGameGenie != nullptr) {
        EXPECT(altGameGenie->uuid == "dev-game");
        EXPECT(altGameGenie->name == "fceumm-gamegenie");
        EXPECT(Configurator::serializePreset(*altGameGenie).find("device-game") !=
               std::string::npos);
    }
    const Configurator::Preset* altDefault {devices.resolveAltEmulatorValue("nes", "lr-fceumm")};
    EXPECT(altDefault != nullptr);
    if (altDefault != nullptr)
        EXPECT(altDefault->uuid == "dev-default");

    const Configurator::Preset* launchDefaultGame {
        devices.resolveLaunchDefault("nes", "Device Game (USA).nes")};
    EXPECT(launchDefaultGame != nullptr);
    if (launchDefaultGame != nullptr)
        EXPECT(launchDefaultGame->uuid == "dev-game");

    const Configurator::Preset* launchAlias {
        devices.resolveLaunchDefaultLabel("nes", "lr-nestopia")};
    EXPECT(launchAlias != nullptr);
    if (launchAlias != nullptr)
        EXPECT(launchAlias->uuid == "dev-other");

    const Configurator::Preset* launchAliasByDefault {
        devices.resolveLaunchDefault("nes", "Label Game.nes")};
    EXPECT(launchAliasByDefault != nullptr);
    if (launchAliasByDefault != nullptr)
        EXPECT(launchAliasByDefault->uuid == "dev-default");

    const Configurator::Preset* launchByName {devices.resolveLaunchDefaultLabel("nes", "nestopia")};
    EXPECT(launchByName != nullptr);
    if (launchByName != nullptr)
        EXPECT(launchByName->uuid == "dev-other");

    const std::string* label {devices.launchDefaultLabel("nes", "Device Game (USA).nes")};
    EXPECT(label != nullptr);
    if (label != nullptr)
        EXPECT(*label == "lr-fceumm-gamegenie");

    EXPECT(devices.resolveAltEmulatorValue("nes", "unknown") == nullptr);
    EXPECT(devices.resolveLaunchDefaultLabel("nes", "unknown") == nullptr);
    EXPECT(devices.resolveLaunchDefault("nes", "Unknown Game.nes") == nullptr);
    EXPECT(devices.launchDefaultLabel("nes", "Unknown Game.nes") == nullptr);
}

TEST_CASE(devicePresetsKeepStateOnLaunchDefaultErrors)
{
    LaunchPresets::DevicePresets devices;
    std::string error;
    EXPECT(loadDevicesFromFixture(devices, error));
    EXPECT(error.empty());
    const Configurator::Preset* preset {devices.findPreset("nes", "dev-default")};
    EXPECT(preset != nullptr);
    if (preset == nullptr)
        return;
    const std::string preservedUuid {preset->uuid};
    const std::string preservedName {preset->name};

    error.clear();
    EXPECT(!devices.loadLaunchDefaultsFile(fixturePath("does-not-exist.json"), error));
    EXPECT(!error.empty());
    preset = devices.findPreset("nes", "dev-default");
    EXPECT(preset != nullptr && preset->uuid == preservedUuid && preset->name == preservedName);

    error.clear();
    EXPECT(!devices.setDocument(Configurator::PresetsDocument {}, error));
    EXPECT(!error.empty());

    EXPECT(devices.loadLaunchDefaultsFromJson(R"({"nes":{"Game.nes":"Label"}})", error));
    const std::string* label {devices.launchDefaultLabel("nes", "Game.nes")};
    EXPECT(label != nullptr && *label == "Label");

    const auto rejectsDefaults = [&devices, &error](const std::string& json,
                                                    const std::string& expectedFragment) {
        error.clear();
        EXPECT(!devices.loadLaunchDefaultsFromJson(json, error));
        EXPECT(!error.empty());
        EXPECT(error.find(expectedFragment) != std::string::npos);
        const std::string* preserved {devices.launchDefaultLabel("nes", "Game.nes")};
        EXPECT(preserved != nullptr && *preserved == "Label");
    };
    rejectsDefaults(R"({"nes":{"Game.nes":"Other","Game.nes":"Duplicate"}})", "duplicate JSON key");
    rejectsDefaults(R"({"nes":{"":"Label"}})", "empty game key");
    rejectsDefaults(R"({"":{"Game.nes":"Label"}})", "empty system name");
    rejectsDefaults(R"({"nes":{"Game.nes":""}})", "invalid");
    rejectsDefaults(R"({"nes":{"Game.nes":5}})", "invalid");
    rejectsDefaults(R"({"nes":[]})", "is not an object");
    rejectsDefaults(R"([])", "not an object");
    error.clear();
    EXPECT(!devices.loadLaunchDefaultsFile(fixturePath("does-not-exist.json"), error));
    EXPECT(!error.empty());
    label = devices.launchDefaultLabel("nes", "Game.nes");
    EXPECT(label != nullptr && *label == "Label");
}

#if !defined(_WIN64)
TEST_CASE(presetResolutionFollowsQ3Precedence)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-launch-preset"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store userStore {database};
    std::string error;
    EXPECT(createUserPreset(userStore, "user-game-uuid", "User Game", "user-game", "compatible",
                            error));
    EXPECT(createUserPreset(userStore, "user-system-uuid", "User System", "user-system",
                            "compatible", error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};

    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                         "user-game-uuid"},
        error));
    EXPECT(userStore.setUserSystemDefault("nes", "user-system-uuid", error));

    LaunchPresets::ResolvedPreset resolved;
    // Level 1: user game default.
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(!resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "user-game-uuid");
    EXPECT(resolved.name == "User Game");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("user-game") != std::string::npos);

    // Level 2: device game default (launch_defaults.json through a legacy alias).
    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");
    EXPECT(resolved.name == "fceumm-gamegenie");
    EXPECT(resolved.launcherLabel.empty());
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("device-game") != std::string::npos);

    // Level 3: user system default for a game without a device game default.
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserSystemDefault);
    EXPECT(resolved.presetUuid == "user-system-uuid");
    EXPECT(resolved.name == "User System");
    EXPECT(resolved.optionSetJson.find("user-system") != std::string::npos);

    // Level 4: device system default.
    EXPECT(userStore.clearUserSystemDefault("nes", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
    EXPECT(resolved.name == "fceumm");
    EXPECT(resolved.optionSetJson.find("device-default") != std::string::npos);
}

TEST_CASE(presetResolutionSkipsIncompatibleDefaultsAtEveryLevel)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-launch-preset"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store userStore {database};
    std::string error;
    EXPECT(createUserPreset(userStore, "user-game-bad", "Bad Game", "user-game-bad", "incompatible",
                            error));
    EXPECT(createUserPreset(userStore, "user-system-ok", "Good System", "user-system-ok",
                            "compatible", error));
    EXPECT(createUserPreset(userStore, "user-system-bad", "Bad System", "user-system-bad",
                            "incompatible", error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    // Incompatible user game default falls through to the device game default.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                         "user-game-bad"},
        error));
    EXPECT(userStore.setUserSystemDefault("nes", "user-system-ok", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");

    // Incompatible device game default falls through to the user system default.
    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Broken Device Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserSystemDefault);
    EXPECT(resolved.presetUuid == "user-system-ok");

    // Incompatible user system default falls through to the device system default.
    EXPECT(userStore.setUserSystemDefault("nes", "user-system-bad", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");

    // An incompatible device system default is skipped for a compatible device preset.
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "snes", "Any Game.sfc",
                                       resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "snes-fallback");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);

    // An ad-hoc game default resolves with its copied-from preset UUID.
    EXPECT(userStore.clearUserSystemDefault("nes", error));
    EXPECT(userStore.setAdHocConfiguration(
        {"nes", "Ad Hoc Game.nes", presetJson("nes", "ad-hoc", "compatible"), "user-system-ok"},
        error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes", "Ad Hoc Game.nes",
                                       resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "user-system-ok");
    EXPECT(resolved.optionSetJson.find("ad-hoc") != std::string::npos);
}

TEST_CASE(storedV1OptionSetRowsResolveIncompatibleAndAreSkipped)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-launch-preset"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store userStore {database};
    std::string error;
    const std::string v1Row {
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{"fake_id":"legacy","fake_status":"compatible"}}}})"};
    EXPECT(userStore.createUserPreset(
        {"legacy-user-game", "Legacy Game", "nes", "RetroArch", v1Row}, error));
    EXPECT(userStore.createUserPreset(
        {"legacy-user-system", "Legacy System", "nes", "RetroArch", v1Row}, error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    // A stored 6ho v1 option-set row is incompatible and skipped at both levels (R2).
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                         "legacy-user-game"},
        error));
    EXPECT(userStore.setUserSystemDefault("nes", "legacy-user-system", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");
    EXPECT(resolved.optionSetJson.find("nitropod.preset") != std::string::npos);
    EXPECT(resolved.optionSetJson.find("nitropie.option-set") == std::string::npos);

    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
}

TEST_CASE(resolverResolvesDevicePresetUuidsAndSkipsDanglingDefaults)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-launch-preset"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store userStore {database};
    std::string error;
    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    // A device preset UUID stored as the user game default resolves at the user-game level.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Precedence Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "dev-other"},
        error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(!resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "dev-other");
    EXPECT(resolved.name == "nestopia");
    EXPECT(resolved.launcherLabel.empty());
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("device-other") != std::string::npos);

    // A device preset UUID stored as the user system default resolves at the user-system level.
    EXPECT(userStore.clearUserGameDefault("nes", "Precedence Game.nes", error));
    EXPECT(userStore.setUserSystemDefault("nes", "dev-default", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserSystemDefault);
    EXPECT(!resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "dev-default");
    EXPECT(resolved.name == "fceumm");
    EXPECT(resolved.optionSetJson.find("device-default") != std::string::npos);

    // A dangling user game default UUID is skipped so the device game default resolves.
    EXPECT(userStore.clearUserSystemDefault("nes", error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                         "removed-device-uuid"},
        error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");
    EXPECT(resolved.optionSetJson.find("device-game") != std::string::npos);

    // A dangling user system default UUID falls through to the device system default.
    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(userStore.setUserSystemDefault("nes", "removed-device-uuid", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
    EXPECT(userStore.clearUserSystemDefault("nes", error));

    // An ad-hoc configuration copied from a device preset persists and resolves with the device
    // preset's name.
    EXPECT(userStore.setAdHocConfiguration(
        {"nes", "Ad Hoc Device.nes", presetJson("nes", "ad-hoc-device", "compatible"), "dev-other"},
        error));
    EXPECT(error.empty());
    ProfilePresets::AdHocConfiguration storedAdHoc;
    bool foundAdHoc {false};
    EXPECT(userStore.getAdHocConfiguration("nes", "Ad Hoc Device.nes", storedAdHoc, foundAdHoc,
                                           error));
    EXPECT(foundAdHoc && storedAdHoc.sourcePresetUuid == "dev-other" &&
           storedAdHoc.optionSetJson.find("ad-hoc-device") != std::string::npos);
    EXPECT(userStore.setUserGameDefault(
        "nes", "Ad Hoc Device.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes", "Ad Hoc Device.nes",
                                       resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "dev-other");
    EXPECT(resolved.name == "nestopia");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("ad-hoc-device") != std::string::npos);

    // An ad-hoc configuration whose source preset is gone stays usable if it validates.
    EXPECT(userStore.setAdHocConfiguration({"nes", "Ad Hoc Gone.nes",
                                            presetJson("nes", "ad-hoc-gone", "compatible"),
                                            "removed-device-uuid"},
                                           error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Ad Hoc Gone.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes", "Ad Hoc Gone.nes",
                                       resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "removed-device-uuid");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("ad-hoc-gone") != std::string::npos);

    // The same gone-source ad-hoc configuration is skipped if it no longer validates.
    EXPECT(userStore.setAdHocConfiguration({"nes", "Ad Hoc Gone Bad.nes",
                                            presetJson("nes", "ad-hoc-gone-bad", "incompatible"),
                                            "removed-device-uuid"},
                                           error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Ad Hoc Gone Bad.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Ad Hoc Gone Bad.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
    EXPECT(!resolved.isAdHoc);
}

TEST_CASE(resolverClassifyAndResolveReportErrorsAndSkipExit78)
{
    TestEnvironment::appDataDirectory();
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-launch-preset"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store userStore {database};
    LaunchPresets::DevicePresets devices;
    std::string error;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    Configurator::Classification classification {Configurator::Classification::Compatible};
    EXPECT(!resolver.classify("", "nes", presetJson("nes", "bad", "compatible"), classification,
                              error));
    EXPECT(!error.empty());
    EXPECT(error.find("configurator validate failed") != std::string::npos);

    error.clear();
    EXPECT(!resolver.resolve("", "nes", "Precedence Game.nes", resolved, error));
    EXPECT(error.find("configurator validate failed") != std::string::npos);

    error.clear();
    EXPECT(!resolver.resolve(scriptPrefix(), "", "Precedence Game.nes", resolved, error));
    EXPECT(error.find("system and a game key") != std::string::npos);
    error.clear();
    EXPECT(!resolver.resolve(scriptPrefix(), "nes", "", resolved, error));
    EXPECT(error.find("system and a game key") != std::string::npos);

    // Every candidate rejected with exit 78 is classified incompatible and skipped until no
    // compatible preset remains.
    error.clear();
    EXPECT(!resolver.resolve(LaunchPresetTestSupport::configErrorPrefix("rejected"), "nes",
                             "Precedence Game.nes", resolved, error));
    EXPECT(error.find("no compatible preset exists") != std::string::npos);

    // A candidate whose configurator exits 78 is skipped in favour of the next precedence level,
    // using the launcher prefix resolved from its label among the system's integrated commands.
    EXPECT(userStore.createUserPreset(
        {"user-broken", "Broken", "nes", "Broken",
         presetJson("nes", "user-broken", "compatible", "user-broken", "Broken")},
        error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                         "user-broken"},
        error));
    const std::vector<LaunchCommand> commands {
        LaunchCommand {LaunchPresetTestSupport::configErrorPrefix("rejected"), "Broken", true,
                       "nes"},
        LaunchCommand {scriptPrefix(), "RetroArch", true, "nes"}};
    error.clear();
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Device Game (USA).nes", resolved, error,
                            &commands));
    EXPECT(error.empty());
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
}

TEST_CASE(resolverIsolatesCrossSystemPresetUuids)
{
    TestEnvironment::appDataDirectory();
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-launch-preset"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store userStore {database};
    std::string error;
    EXPECT(userStore.createUserPreset(
        {"snes-user", "Snes User", "snes", "RetroArch",
         presetJson("snes", "snes-user", "compatible", "snes-user", "Snes User")},
        error));
    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    // A user preset belonging to another system does not satisfy a nes default.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "snes-user"},
        error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");

    // A device preset UUID from another system is likewise ignored.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                         "snes-fallback"},
        error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");

    // The same isolation applies to a system default.
    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(userStore.setUserSystemDefault("nes", "snes-user", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
    EXPECT(userStore.setUserSystemDefault("nes", "snes-fallback", error));
    EXPECT(resolveWithCachedValidation(resolver, client, scriptPrefix(), "nes",
                                       "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
}
#endif
