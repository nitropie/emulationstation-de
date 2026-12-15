//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetTests.cpp
//
//  Test cases for the device launch-preset reader, legacy alias resolution and Q3 preset
//  precedence with incompatible-default skipping using the fake configurator fixture.
//

#include "TestHarness.h"

#include "profiles/ConfiguratorClient.h"
#include "profiles/DeviceLaunchPresets.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"

#include <chrono>
#include <filesystem>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    std::string shellQuote(const std::string& value)
    {
        std::string quoted {"'"};
        for (const char character : value) {
            if (character == '\'')
                quoted += "'\\''";
            else
                quoted.push_back(character);
        }
        quoted.push_back('\'');
        return quoted;
    }

    std::string fixturePath(const std::string& name)
    {
        return (fs::path {ES_APP_TEST_DATA_DIR} / "launch-presets" / name).string();
    }

    std::string scriptPrefix()
    {
        return "python3 " + shellQuote(fixturePath("fake_configurator.py"));
    }

    std::string optionSet(const std::string& system,
                          const std::string& fakeId,
                          const std::string& status)
    {
        return R"({"schema":"nitropie.option-set","version":1,"system":")" + system +
               R"(","components":{"retroarch":{"version":1,"values":{"fake_id":")" + fakeId +
               R"(","fake_status":")" + status + R"("}}}})";
    }

    fs::path makeTempDirectory()
    {
        static int counter {0};
        const fs::path path {fs::temp_directory_path() /
                             ("es-de-launch-preset-" + std::to_string(++counter))};
        std::error_code ignored;
        fs::remove_all(path, ignored);
        fs::create_directories(path);
        return path;
    }

    bool loadDevices(LaunchPresets::DevicePresetReader& reader, std::string& error)
    {
        return reader.loadFile(fixturePath("device-presets.json"), error) &&
               reader.loadLaunchDefaultsFile(fixturePath("launch-defaults.json"), error);
    }

    bool createUserPreset(ProfilePresets::Store& store,
                          const std::string& uuid,
                          const std::string& name,
                          const std::string& fakeId,
                          const std::string& status,
                          std::string& error)
    {
        return store.createUserPreset(
            ProfilePresets::UserPreset {uuid, name, "nes", "RetroArch",
                                        optionSet("nes", fakeId, status)},
            error);
    }
} // namespace

TEST_CASE(devicePresetReaderResolvesLegacyAliasesAndLaunchDefaults)
{
    LaunchPresets::DevicePresetReader reader;
    std::string error;
    EXPECT(loadDevices(reader, error));
    EXPECT(error.empty());

    const LaunchPresets::DevicePreset* altGameGenie {
        reader.resolveAltEmulatorValue("nes", "lr-fceumm-gamegenie")};
    EXPECT(altGameGenie != nullptr);
    if (altGameGenie != nullptr) {
        EXPECT(altGameGenie->uuid == "dev-game");
        EXPECT(altGameGenie->name == "fceumm-gamegenie");
        EXPECT(altGameGenie->optionSetJson.find("device-game") != std::string::npos);
    }

    const LaunchPresets::DevicePreset* altDefault {
        reader.resolveAltEmulatorValue("nes", "lr-fceumm")};
    EXPECT(altDefault != nullptr);
    if (altDefault != nullptr)
        EXPECT(altDefault->uuid == "dev-default");

    const LaunchPresets::DevicePreset* launchDefaultGame {
        reader.resolveLaunchDefault("nes", "Device Game (USA).nes")};
    EXPECT(launchDefaultGame != nullptr);
    if (launchDefaultGame != nullptr)
        EXPECT(launchDefaultGame->uuid == "dev-game");

    const LaunchPresets::DevicePreset* launchAlias {
        reader.resolveLaunchDefaultLabel("nes", "lr-nestopia")};
    EXPECT(launchAlias != nullptr);
    if (launchAlias != nullptr)
        EXPECT(launchAlias->uuid == "dev-other");

    const LaunchPresets::DevicePreset* launchLabel {
        reader.resolveLaunchDefault("nes", "Label Game.nes")};
    EXPECT(launchLabel != nullptr);
    if (launchLabel != nullptr)
        EXPECT(launchLabel->uuid == "dev-default");

    const std::string* label {reader.launchDefaultLabel("nes", "Device Game (USA).nes")};
    EXPECT(label != nullptr);
    if (label != nullptr)
        EXPECT(*label == "lr-fceumm-gamegenie");

    EXPECT(reader.resolveAltEmulatorValue("nes", "unknown") == nullptr);
    EXPECT(reader.resolveLaunchDefaultLabel("nes", "unknown") == nullptr);
    EXPECT(reader.resolveLaunchDefault("nes", "Unknown Game.nes") == nullptr);
    EXPECT(reader.launchDefaultLabel("nes", "Unknown Game.nes") == nullptr);
}

TEST_CASE(presetResolutionFollowsQ3Precedence)
{
    const fs::path directory {makeTempDirectory()};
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

    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};

    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset,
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
    EXPECT(resolved.launcherLabel == "RetroArch");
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
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store userStore {database};
    std::string error;
    EXPECT(createUserPreset(userStore, "user-game-bad", "Bad Game", "user-game-bad",
                            "incompatible", error));
    EXPECT(createUserPreset(userStore, "user-system-ok", "Good System", "user-system-ok",
                            "compatible", error));
    EXPECT(createUserPreset(userStore, "user-system-bad", "Bad System", "user-system-bad",
                            "incompatible", error));
    EXPECT(createUserPreset(userStore, "user-upgradable", "Upgradable Game", "user-upgradable",
                            "upgradable", error));

    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    // Incompatible user game default falls through to the device game default.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset,
                                         "user-game-bad"},
        error));
    EXPECT(userStore.setUserSystemDefault("nes", "user-system-ok", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");

    // Incompatible device game default falls through to the user system default.
    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Broken Device Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserSystemDefault);
    EXPECT(resolved.presetUuid == "user-system-ok");

    // Incompatible user system default falls through to the device system default.
    EXPECT(userStore.setUserSystemDefault("nes", "user-system-bad", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");

    // An incompatible device system default is skipped for a compatible device preset.
    EXPECT(resolver.resolve(scriptPrefix(), "snes", "Any Game.sfc", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "snes-fallback");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);

    // Upgradable is usable and preserves its classification.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Precedence Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset,
                                         "user-upgradable"},
        error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.presetUuid == "user-upgradable");
    EXPECT(resolved.classification == Configurator::Classification::Upgradable);

    // An ad-hoc game default resolves with its copied-from preset UUID.
    EXPECT(userStore.clearUserGameDefault("nes", "Precedence Game.nes", error));
    EXPECT(userStore.setAdHocConfiguration(
        {"nes", "Ad Hoc Game.nes", optionSet("nes", "ad-hoc", "compatible"), "user-system-ok"},
        error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::AdHoc, ""}, error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Ad Hoc Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "user-system-ok");
    EXPECT(resolved.optionSetJson.find("ad-hoc") != std::string::npos);
}
