//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetTests.cpp
//
//  Test cases for the device launch-preset reader, legacy alias resolution and Q3 preset
//  precedence with incompatible-default skipping using the fake configurator fixture.
//

#include "TestHarness.h"

#include "TestEnvironment.h"

#include "profiles/ConfiguratorClient.h"
#include "profiles/DeviceLaunchPresets.h"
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
    using LaunchPresetTestSupport::optionSet;
    using LaunchPresetTestSupport::scriptPrefix;
    using LaunchPresetTestSupport::shellQuote;

    bool createUserPreset(ProfilePresets::Store& store,
                          const std::string& uuid,
                          const std::string& name,
                          const std::string& fakeId,
                          const std::string& status,
                          std::string& error)
    {
        return store.createUserPreset(ProfilePresets::UserPreset {uuid, name, "nes", "RetroArch",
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

namespace
{
    std::string testPreset(const std::string& uuid,
                           const std::string& name,
                           const std::string& label,
                           const std::string& aliases,
                           const bool systemDefault,
                           const std::string& optionSetJson = {})
    {
        return R"({"uuid":")" + uuid + R"(","name":")" + name + R"(","label":")" + label +
               R"(","aliases":[)" + aliases + R"(],"systemDefault":)" +
               (systemDefault ? "true" : "false") + R"(,"optionSet":)" +
               (optionSetJson.empty() ?
                    R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{}}}})" :
                    optionSetJson) +
               "}";
    }

    std::string testPresetDocument(const std::string& presets)
    {
        return R"({"schema":"nitropie.launch-presets","version":1,"systems":{"nes":{"presets":[)" +
               presets + R"(]}}})";
    }
} // namespace

TEST_CASE(devicePresetReaderRejectsMalformedDocumentsAndKeepsState)
{
    LaunchPresets::DevicePresetReader reader;
    std::string error;
    const std::string valid {
        testPresetDocument(testPreset("dev-a", "Preserved", "RetroArch", "", false))};
    EXPECT(reader.loadFromJson(valid, error));
    EXPECT(error.empty());
    EXPECT(reader.findPreset("nes", "dev-a") != nullptr);

    const auto rejects = [&reader, &error](const std::string& json,
                                           const std::string& expectedFragment) {
        error.clear();
        const bool loaded {reader.loadFromJson(json, error)};
        EXPECT(!loaded);
        EXPECT(!error.empty());
        EXPECT(error.find(expectedFragment) != std::string::npos);
        const LaunchPresets::DevicePreset* preserved {reader.findPreset("nes", "dev-a")};
        EXPECT(preserved != nullptr && preserved->name == "Preserved" &&
               preserved->label == "RetroArch");
    };

    rejects(R"({"schema":"nitropie.launch-presets","version":1,"systems":{},"systems":{}})",
            "duplicate JSON key");
    rejects(
        R"({"schema":"nitropie.launch-presets","version":1,"systems":{"nes":{"presets":[{"uuid":"a","uuid":"b","name":"n","label":"l","systemDefault":false,"optionSet":{"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{}}}}}]}}})",
        "duplicate JSON key");
    rejects(R"({"schema":"nitropie.launch-presets","version":1,"systems":{},"extra":true})",
            "unexpected member");
    rejects(
        R"({"schema":"nitropie.launch-presets","version":1,"systems":{"nes":{"presets":[],"extra":true}}})",
        "unexpected member");
    rejects(
        testPresetDocument(
            R"({"uuid":"dev-x","name":"X","label":"RetroArch","aliases":[],"systemDefault":false,"optionSet":{"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{}}}},"extra":true})"),
        "unexpected member");
    rejects(R"({"schema":"wrong","version":1,"systems":{}})", "invalid schema");
    rejects(R"({"schema":"nitropie.launch-presets","version":2,"systems":{}})", "invalid version");
    rejects(R"({"schema":"nitropie.launch-presets","version":true,"systems":{}})",
            "invalid version");
    rejects(R"({"schema":"nitropie.launch-presets","version":1})", "missing \"systems\"");
    rejects(R"({"schema":"nitropie.launch-presets","version":1,"systems":[]})",
            "no systems object");
    rejects(R"({"schema":"nitropie.launch-presets","version":1,"systems":{"":{"presets":[]}}})",
            "empty system name");
    rejects(R"({"schema":"nitropie.launch-presets","version":1,"systems":{"nes":[]}})",
            "is not an object");
    rejects(R"({"schema":"nitropie.launch-presets","version":1,"systems":{"nes":{"presets":[]}}})",
            "has no presets");

    rejects(testPresetDocument(testPreset("same", "One", "RetroArch", "", false) + "," +
                               testPreset("same", "Two", "RetroArch", "", false)),
            "duplicate preset uuid");
    rejects(testPresetDocument(testPreset("one", "Same", "RetroArch", "", false) + "," +
                               testPreset("two", "Same", "RetroArch", "", false)),
            "duplicate preset name");
    rejects(testPresetDocument(testPreset("one", "One", "RetroArch", "\"dual\",\"dual\"", false)),
            "duplicate preset alias");
    rejects(testPresetDocument(testPreset("one", "One", "RetroArch", "\"a\"", false) + "," +
                               testPreset("two", "Two", "RetroArch", "\"a\"", false)),
            "duplicate preset alias");
    rejects(testPresetDocument(testPreset("one", "One", "RetroArch", "", true) + "," +
                               testPreset("two", "Two", "RetroArch", "", true)),
            "multiple systemDefault");
    rejects(
        testPresetDocument(testPreset(
            "one", "One", "RetroArch", "", false,
            R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{"key":[]}}}})")),
        "non-scalar value");
    rejects(
        testPresetDocument(testPreset(
            "one", "One", "RetroArch", "", false,
            R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{"":true}}}})")),
        "empty value key");
    rejects(testPresetDocument(testPreset("", "One", "RetroArch", "", false)), "empty \"uuid\"");
    rejects(testPresetDocument(testPreset("one", "", "RetroArch", "", false)), "empty \"name\"");
    rejects(testPresetDocument(testPreset("one", "One", "", "", false)), "empty \"label\"");
    rejects(testPresetDocument(testPreset("one", "One", "RetroArch", "\"\"", false)),
            "invalid alias");
    rejects(testPresetDocument(
                R"({"uuid":"one","name":"One","label":"RetroArch","systemDefault":false})"),
            "missing \"optionSet\"");
    rejects(
        testPresetDocument(
            R"({"uuid":"one","name":"One","label":"RetroArch","aliases":"not-array","systemDefault":false,"optionSet":{"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{}}}}})"),
        "non-array aliases");
    rejects(
        testPresetDocument(
            R"({"uuid":"one","name":"One","label":"RetroArch","aliases":[],"systemDefault":"yes","optionSet":{"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{}}}}})"),
        "non-boolean");
    rejects(
        testPresetDocument(
            R"({"uuid":"one","name":"One","label":"RetroArch","aliases":[],"systemDefault":false,"optionSet":{"schema":"nitropie.option-set","version":1,"system":"snes","components":{"retroarch":{"version":1,"values":{}}}}})"),
        "names system");
}

TEST_CASE(devicePresetReaderPreservesStateOnFileAndLaunchDefaultErrors)
{
    LaunchPresets::DevicePresetReader reader;
    std::string error;
    EXPECT(loadDevices(reader, error));
    EXPECT(error.empty());
    const LaunchPresets::DevicePreset* preset {reader.findPreset("nes", "dev-default")};
    EXPECT(preset != nullptr);
    if (preset == nullptr)
        return;
    const std::string preservedUuid {preset->uuid};
    const std::string preservedName {preset->name};

    error.clear();
    EXPECT(!reader.loadFile(fixturePath("does-not-exist.json"), error));
    EXPECT(!error.empty());
    preset = reader.findPreset("nes", "dev-default");
    EXPECT(preset != nullptr && preset->uuid == preservedUuid && preset->name == preservedName);

    error.clear();
    EXPECT(!reader.loadFromJson("", error));
    EXPECT(!error.empty());
    preset = reader.findPreset("nes", "dev-default");
    EXPECT(preset != nullptr && preset->uuid == preservedUuid && preset->name == preservedName);

    // Launch defaults parse into a temporary map and leave earlier state untouched on failure.
    EXPECT(reader.loadLaunchDefaultsFromJson(R"({"nes":{"Game.nes":"Label"}})", error));
    const std::string* label {reader.launchDefaultLabel("nes", "Game.nes")};
    EXPECT(label != nullptr && *label == "Label");

    const auto rejectsDefaults = [&reader, &error](const std::string& json,
                                                   const std::string& expectedFragment) {
        error.clear();
        EXPECT(!reader.loadLaunchDefaultsFromJson(json, error));
        EXPECT(!error.empty());
        EXPECT(error.find(expectedFragment) != std::string::npos);
        const std::string* preserved {reader.launchDefaultLabel("nes", "Game.nes")};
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
    EXPECT(!reader.loadLaunchDefaultsFile(fixturePath("does-not-exist.json"), error));
    EXPECT(!error.empty());
    label = reader.launchDefaultLabel("nes", "Game.nes");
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

    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Ad Hoc Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "user-system-ok");
    EXPECT(resolved.optionSetJson.find("ad-hoc") != std::string::npos);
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
    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    // A device preset UUID stored as the user game default resolves at the user-game level.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Precedence Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "dev-other"},
        error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(!resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "dev-other");
    EXPECT(resolved.name == "nestopia");
    EXPECT(resolved.launcherLabel == "RetroArch");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("device-other") != std::string::npos);

    // A device preset UUID stored as the user system default resolves at the user-system level.
    EXPECT(userStore.clearUserGameDefault("nes", "Precedence Game.nes", error));
    EXPECT(userStore.setUserSystemDefault("nes", "dev-default", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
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
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");
    EXPECT(resolved.optionSetJson.find("device-game") != std::string::npos);

    // A dangling user system default UUID falls through to the device system default.
    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(userStore.setUserSystemDefault("nes", "removed-device-uuid", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
    EXPECT(userStore.clearUserSystemDefault("nes", error));

    // An ad-hoc configuration copied from a device preset persists and resolves with the device
    // preset's name and launcher label.
    EXPECT(userStore.setAdHocConfiguration(
        {"nes", "Ad Hoc Device.nes", optionSet("nes", "ad-hoc-device", "compatible"), "dev-other"},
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
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Ad Hoc Device.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "dev-other");
    EXPECT(resolved.name == "nestopia");
    EXPECT(resolved.launcherLabel == "RetroArch");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("ad-hoc-device") != std::string::npos);

    // An ad-hoc configuration whose source preset is gone stays usable if it validates.
    EXPECT(userStore.setAdHocConfiguration({"nes", "Ad Hoc Gone.nes",
                                            optionSet("nes", "ad-hoc-gone", "compatible"),
                                            "removed-device-uuid"},
                                           error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Ad Hoc Gone.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Ad Hoc Gone.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(resolved.isAdHoc);
    EXPECT(resolved.presetUuid == "removed-device-uuid");
    EXPECT(resolved.classification == Configurator::Classification::Compatible);
    EXPECT(resolved.optionSetJson.find("ad-hoc-gone") != std::string::npos);

    // The same gone-source ad-hoc configuration is skipped if it no longer validates.
    EXPECT(userStore.setAdHocConfiguration({"nes", "Ad Hoc Gone Bad.nes",
                                            optionSet("nes", "ad-hoc-gone-bad", "incompatible"),
                                            "removed-device-uuid"},
                                           error));
    EXPECT(userStore.setUserGameDefault(
        "nes", "Ad Hoc Gone Bad.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Ad Hoc Gone Bad.nes", resolved, error));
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
    LaunchPresets::DevicePresetReader devices;
    std::string error;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    Configurator::Classification classification {Configurator::Classification::Compatible};
    EXPECT(!resolver.classify("", "nes", optionSet("nes", "bad", "compatible"), classification,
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
        {"user-broken", "Broken", "nes", "Broken", optionSet("nes", "user-broken", "compatible")},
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
    EXPECT(userStore.createUserPreset({"snes-user", "Snes User", "snes", "RetroArch",
                                       optionSet("snes", "snes-user", "compatible")},
                                      error));
    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Resolver resolver {client, devices, &userStore};
    LaunchPresets::ResolvedPreset resolved;

    // A user preset belonging to another system does not satisfy a nes default.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "snes-user"},
        error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");

    // A device preset UUID from another system is likewise ignored.
    EXPECT(userStore.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                         "snes-fallback"},
        error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Device Game (USA).nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceGameDefault);
    EXPECT(resolved.presetUuid == "dev-game");

    // The same isolation applies to a system default.
    EXPECT(userStore.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(userStore.setUserSystemDefault("nes", "snes-user", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
    EXPECT(userStore.setUserSystemDefault("nes", "snes-fallback", error));
    EXPECT(resolver.resolve(scriptPrefix(), "nes", "Precedence Game.nes", resolved, error));
    EXPECT(resolved.source == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(resolved.presetUuid == "dev-default");
}
#endif
