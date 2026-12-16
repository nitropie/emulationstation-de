//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetPickerTests.cpp
//
//  Test cases for the launch preset picker model: device/user/naked listing, effective marker
//  and source levels, classification, action permissions in kid/kiosk mode, profile-store
//  mutations for defaults and deletion, and device preset protection.
//

#include "TestHarness.h"

#include "SystemCommand.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DeviceLaunchPresets.h"
#include "profiles/LaunchPresetPicker.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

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
                             ("es-de-preset-picker-" + std::to_string(++counter))};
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

    std::vector<LaunchCommand> integratedCommands()
    {
        return {LaunchCommand {scriptPrefix(), "RetroArch", true, "nes"}};
    }

    const LaunchPresets::PickerAction* findAction(const std::vector<LaunchPresets::PickerAction>& actions,
                                                  const LaunchPresets::PickerActionKind kind)
    {
        for (const LaunchPresets::PickerAction& action : actions) {
            if (action.kind == kind)
                return &action;
        }
        return nullptr;
    }
} // namespace

TEST_CASE(pickerListsPresetsMarksEffectiveAndClassifies)
{
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset(
        {"user-ok", "Player Choice", "nes", "RetroArch", optionSet("nes", "user-ok", "compatible")},
        error));
    EXPECT(store.createUserPreset(
        {"user-up", "Upgradable Choice", "nes", "RetroArch",
         optionSet("nes", "user-up", "upgradable")},
        error));
    EXPECT(store.createUserPreset(
        {"user-bad", "Broken Choice", "nes", "RetroArch",
         optionSet("nes", "user-bad", "incompatible")},
        error));

    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;

    // A device game default from launch_defaults.json is the effective preset and source level.
    EXPECT(picker.load("nes", "Device Game (USA).nes", integratedCommands(), devices, &store,
                       client, error));
    EXPECT(error.empty());
    EXPECT(picker.presets().size() == 7);
    const LaunchPresets::PickerPreset* deviceGame {picker.findPreset("dev-game")};
    EXPECT(deviceGame != nullptr);
    if (deviceGame != nullptr) {
        EXPECT(deviceGame->kind == LaunchPresets::PickerPresetKind::Device);
        EXPECT(deviceGame->effective);
        EXPECT(deviceGame->effectiveSourceSet);
        EXPECT(deviceGame->effectiveSource == LaunchPresets::PresetSource::DeviceGameDefault);
        EXPECT(deviceGame->classification == Configurator::Classification::Compatible);
        EXPECT(deviceGame->integrated);
    }
    const LaunchPresets::PickerPreset* brokenDevice {picker.findPreset("dev-bad")};
    EXPECT(brokenDevice != nullptr);
    if (brokenDevice != nullptr) {
        EXPECT(brokenDevice->classification == Configurator::Classification::Incompatible);
        EXPECT(brokenDevice->classificationReason == "fake incompatible");
        EXPECT(!brokenDevice->effective);
    }
    const LaunchPresets::PickerPreset* upgradable {picker.findPreset("user-up")};
    EXPECT(upgradable != nullptr);
    if (upgradable != nullptr) {
        EXPECT(upgradable->kind == LaunchPresets::PickerPresetKind::User);
        EXPECT(upgradable->classification == Configurator::Classification::Upgradable);
    }
    const LaunchPresets::PickerPreset* brokenUser {picker.findPreset("user-bad")};
    EXPECT(brokenUser != nullptr);
    if (brokenUser != nullptr) {
        EXPECT(brokenUser->classification == Configurator::Classification::Incompatible);
        EXPECT(brokenUser->classificationReason == "fake incompatible");
    }

    // User game default beats device game default.
    EXPECT(store.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset, "user-ok"},
        error));
    EXPECT(picker.load("nes", "Device Game (USA).nes", integratedCommands(), devices, &store,
                       client, error));
    const LaunchPresets::PickerPreset* userEffective {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* deviceNotEffective {picker.findPreset("dev-game")};
    EXPECT(userEffective != nullptr && userEffective->effective &&
           userEffective->userGameDefault);
    if (userEffective != nullptr)
        EXPECT(userEffective->effectiveSource == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(deviceNotEffective != nullptr && !deviceNotEffective->effective &&
           !deviceNotEffective->userGameDefault);

    // User system default is used for a game without a game default.
    EXPECT(store.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(store.setUserSystemDefault("nes", "user-ok", error));
    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store,
                       client, error));
    const LaunchPresets::PickerPreset* systemEffective {picker.findPreset("user-ok")};
    EXPECT(systemEffective != nullptr && systemEffective->effective &&
           systemEffective->userSystemDefault);
    if (systemEffective != nullptr)
        EXPECT(systemEffective->effectiveSource ==
               LaunchPresets::PresetSource::UserSystemDefault);

    // Without user defaults the device system default is effective.
    EXPECT(store.clearUserSystemDefault("nes", error));
    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store,
                       client, error));
    const LaunchPresets::PickerPreset* deviceSystem {picker.findPreset("dev-default")};
    EXPECT(deviceSystem != nullptr && deviceSystem->effective);
    if (deviceSystem != nullptr)
        EXPECT(deviceSystem->effectiveSource ==
               LaunchPresets::PresetSource::DeviceSystemDefault);

    // A device preset can be effective at the user-game or user-system source level.
    EXPECT(store.setUserGameDefault(
        "nes", "Precedence Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset, "dev-other"},
        error));
    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store,
                       client, error));
    const LaunchPresets::PickerPreset* deviceUserGame {picker.findPreset("dev-other")};
    EXPECT(deviceUserGame != nullptr && deviceUserGame->effective &&
           deviceUserGame->userGameDefault);
    if (deviceUserGame != nullptr)
        EXPECT(deviceUserGame->effectiveSource == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(store.clearUserGameDefault("nes", "Precedence Game.nes", error));
    EXPECT(store.setUserSystemDefault("nes", "dev-default", error));
    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store,
                       client, error));
    const LaunchPresets::PickerPreset* deviceUserSystem {picker.findPreset("dev-default")};
    EXPECT(deviceUserSystem != nullptr && deviceUserSystem->effective &&
           deviceUserSystem->userSystemDefault);
    if (deviceUserSystem != nullptr)
        EXPECT(deviceUserSystem->effectiveSource ==
               LaunchPresets::PresetSource::UserSystemDefault);
}

TEST_CASE(pickerStructureLoadsBeforeClassification)
{
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset(
        {"user-ok", "Player Choice", "nes", "RetroArch", optionSet("nes", "user-ok", "compatible")},
        error));

    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;

    // The structural pass lists every preset immediately without running the configurator;
    // classification and the effective marker are filled in by the later classification pass.
    EXPECT(picker.loadStructure("nes", "Precedence Game.nes", integratedCommands(), devices,
                                &store, error));
    EXPECT(error.empty());
    const LaunchPresets::PickerPreset* deviceDefaultBefore {picker.findPreset("dev-default")};
    const LaunchPresets::PickerPreset* brokenDeviceBefore {picker.findPreset("dev-bad")};
    const LaunchPresets::PickerPreset* userBefore {picker.findPreset("user-ok")};
    EXPECT(deviceDefaultBefore != nullptr && brokenDeviceBefore != nullptr &&
           userBefore != nullptr);
    if (deviceDefaultBefore != nullptr) {
        EXPECT(!deviceDefaultBefore->effective);
        EXPECT(deviceDefaultBefore->classification == Configurator::Classification::Compatible);
    }
    if (brokenDeviceBefore != nullptr) {
        EXPECT(brokenDeviceBefore->classification ==
               Configurator::Classification::Compatible);
        EXPECT(brokenDeviceBefore->classificationReason.empty());
    }

    EXPECT(picker.classify(integratedCommands(), devices, &store, client, error));
    EXPECT(error.empty());
    const LaunchPresets::PickerPreset* deviceDefaultAfter {picker.findPreset("dev-default")};
    const LaunchPresets::PickerPreset* brokenDeviceAfter {picker.findPreset("dev-bad")};
    EXPECT(deviceDefaultAfter != nullptr && deviceDefaultAfter->effective &&
           deviceDefaultAfter->effectiveSource ==
               LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(brokenDeviceAfter != nullptr &&
           brokenDeviceAfter->classification ==
               Configurator::Classification::Incompatible &&
           brokenDeviceAfter->classificationReason == "fake incompatible");
}

TEST_CASE(pickerActionPermissionsFollowModeAndClassification)
{
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset(
        {"user-ok", "Player Choice", "nes", "RetroArch", optionSet("nes", "user-ok", "compatible")},
        error));
    EXPECT(store.createUserPreset(
        {"user-bad", "Broken Choice", "nes", "RetroArch",
         optionSet("nes", "user-bad", "incompatible")},
        error));

    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store,
                       client, error));

    const LaunchPresets::PickerPreset* userOk {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* userBad {picker.findPreset("user-bad")};
    const LaunchPresets::PickerPreset* deviceOk {picker.findPreset("dev-default")};
    const LaunchPresets::PickerPreset* deviceBad {picker.findPreset("dev-bad")};
    EXPECT(userOk != nullptr && userBad != nullptr && deviceOk != nullptr && deviceBad != nullptr);
    if (userOk == nullptr || userBad == nullptr || deviceOk == nullptr || deviceBad == nullptr)
        return;

    const std::vector<LaunchPresets::PickerAction> userActions {picker.actions(*userOk, false)};
    EXPECT(userActions.size() == 6);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::Configure)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::SetGameDefault) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::SetGameDefault)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::SetSystemDefault) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::SetSystemDefault)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::Delete) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::Delete)->enabled);

    // Kid/kiosk launch-only mode removes every editing/default/delete action.
    const std::vector<LaunchPresets::PickerAction> launchOnly {picker.actions(*userOk, true)};
    EXPECT(launchOnly.size() == 2);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           findAction(launchOnly, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::Configure) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::SetGameDefault) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::UnsetGameDefault) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::SetSystemDefault) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::UnsetSystemDefault) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::Delete) == nullptr);

    // Incompatible user presets cannot launch, configure or be set as defaults, but stay deletable.
    const std::vector<LaunchPresets::PickerAction> badActions {picker.actions(*userBad, false)};
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           !findAction(badActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           !findAction(badActions, LaunchPresets::PickerActionKind::Configure)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::SetGameDefault) != nullptr &&
           !findAction(badActions, LaunchPresets::PickerActionKind::SetGameDefault)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::SetSystemDefault) != nullptr &&
           !findAction(badActions, LaunchPresets::PickerActionKind::SetSystemDefault)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::Delete) != nullptr &&
           findAction(badActions, LaunchPresets::PickerActionKind::Delete)->enabled);

    // Device presets can be set as user game/system defaults; they still cannot be deleted, and
    // incompatible device presets cannot launch, configure or be set as defaults.
    const std::vector<LaunchPresets::PickerAction> deviceActions {picker.actions(*deviceOk, false)};
    EXPECT(findAction(deviceActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           findAction(deviceActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(deviceActions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           findAction(deviceActions, LaunchPresets::PickerActionKind::Configure)->enabled);
    EXPECT(findAction(deviceActions, LaunchPresets::PickerActionKind::SetGameDefault) != nullptr &&
           findAction(deviceActions, LaunchPresets::PickerActionKind::SetGameDefault)->enabled);
    EXPECT(findAction(deviceActions, LaunchPresets::PickerActionKind::SetSystemDefault) !=
               nullptr &&
           findAction(deviceActions, LaunchPresets::PickerActionKind::SetSystemDefault)->enabled);
    EXPECT(findAction(deviceActions, LaunchPresets::PickerActionKind::Delete) != nullptr);
    if (const LaunchPresets::PickerAction* remove {
            findAction(deviceActions, LaunchPresets::PickerActionKind::Delete)}) {
        EXPECT(!remove->enabled);
        EXPECT(remove->reason == "DEVICE PRESET");
    }
    const std::vector<LaunchPresets::PickerAction> badDeviceActions {
        picker.actions(*deviceBad, false)};
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           !findAction(badDeviceActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           !findAction(badDeviceActions, LaunchPresets::PickerActionKind::Configure)->enabled);
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetGameDefault) !=
               nullptr &&
           !findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetGameDefault)
                ->enabled);
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetSystemDefault) !=
               nullptr &&
           !findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetSystemDefault)
                ->enabled);

    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::User, false}) == false);
    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::Admin, false}) == false);
    EXPECT(LaunchPresets::pickerLaunchOnly(true, {ProfileRbac::Role::User, false}) == true);
    EXPECT(LaunchPresets::pickerLaunchOnly(true, {ProfileRbac::Role::Admin, false}) == true);
    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::User, true}) == true);
    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::Guest, false}) == true);
}

TEST_CASE(pickerMutationsPersistAndNakedSystemsStayCompatible)
{
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset(
        {"user-ok", "Player Choice", "nes", "RetroArch", optionSet("nes", "user-ok", "compatible")},
        error));
    EXPECT(store.createUserPreset(
        {"user-bad", "Broken Choice", "nes", "RetroArch",
         optionSet("nes", "user-bad", "incompatible")},
        error));

    LaunchPresets::DevicePresetReader devices;
    EXPECT(loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store,
                       client, error));
    const LaunchPresets::PickerPreset* userOk {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* userBad {picker.findPreset("user-bad")};
    const LaunchPresets::PickerPreset* device {picker.findPreset("dev-default")};
    EXPECT(userOk != nullptr && userBad != nullptr && device != nullptr);
    if (userOk == nullptr || userBad == nullptr || device == nullptr)
        return;

    EXPECT(picker.setGameDefault(store, "Precedence Game.nes", *userOk, error));
    ProfilePresets::UserGameDefault gameDefault;
    bool found {false};
    EXPECT(store.getUserGameDefault("nes", "Precedence Game.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::Preset &&
           gameDefault.presetUuid == "user-ok");
    EXPECT(picker.setSystemDefault(store, *userOk, error));
    std::string systemDefault;
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found && systemDefault == "user-ok");
    EXPECT(!picker.setGameDefault(store, "Precedence Game.nes", *userBad, error));
    EXPECT(!error.empty());
    EXPECT(!picker.setSystemDefault(store, *userBad, error));
    EXPECT(!picker.deleteUserPreset(store, *device, error));
    EXPECT(error.find("device") != std::string::npos);
    EXPECT(picker.unsetGameDefault(store, "Precedence Game.nes", error));
    EXPECT(store.getUserGameDefault("nes", "Precedence Game.nes", gameDefault, found, error));
    EXPECT(!found);
    EXPECT(picker.unsetSystemDefault(store, error));
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(!found);

    // A device preset can be set as a user game/system default and unset again.
    EXPECT(picker.setGameDefault(store, "Precedence Game.nes", *device, error));
    EXPECT(error.empty());
    EXPECT(store.getUserGameDefault("nes", "Precedence Game.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.presetUuid == "dev-default");
    EXPECT(picker.setSystemDefault(store, *device, error));
    EXPECT(error.empty());
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found && systemDefault == "dev-default");
    EXPECT(picker.unsetGameDefault(store, "Precedence Game.nes", error));
    EXPECT(picker.unsetSystemDefault(store, error));
    EXPECT(picker.deleteUserPreset(store, *userBad, error));
    ProfilePresets::UserPreset gone;
    EXPECT(store.getUserPreset("user-bad", gone, found, error));
    EXPECT(!found);

    // A naked system's commands are synthetic compatible presets with no option sets; the old
    // label-based default selects the effective command.
    LaunchPresets::DevicePresetReader nakedDevices;
    EXPECT(nakedDevices.loadFromJson(
        R"({"schema":"nitropie.launch-presets","version":1,"systems":{}})", error));
    EXPECT(nakedDevices.loadLaunchDefaultsFromJson(
        R"({"snes":{"Naked Game.sfc":"Beta"}})", error));
    const std::vector<LaunchCommand> nakedCommands {
        LaunchCommand {"true %ROM%", "Alpha", false, ""},
        LaunchCommand {"true %ROM%", "Beta", false, ""}};
    LaunchPresets::Picker nakedPicker;
    EXPECT(nakedPicker.load("snes", "Naked Game.sfc", nakedCommands, nakedDevices, nullptr,
                            client, error));
    EXPECT(!nakedPicker.hasIntegratedLauncher());
    EXPECT(nakedPicker.presets().size() == 2);
    for (const LaunchPresets::PickerPreset& preset : nakedPicker.presets()) {
        EXPECT(preset.kind == LaunchPresets::PickerPresetKind::Naked);
        EXPECT(preset.classification == Configurator::Classification::Compatible);
        EXPECT(!preset.integrated);
        EXPECT(preset.optionSetJson.empty());
    }
    const LaunchPresets::PickerPreset* beta {nakedPicker.findPreset("command:Beta")};
    EXPECT(beta != nullptr && beta->effective);
    if (beta != nullptr)
        EXPECT(beta->effectiveSource == LaunchPresets::PresetSource::DeviceGameDefault);
    const std::vector<LaunchPresets::PickerAction> nakedActions {
        nakedPicker.actions(nakedPicker.presets().front(), false)};
    EXPECT(findAction(nakedActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           findAction(nakedActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(nakedActions, LaunchPresets::PickerActionKind::Configure) == nullptr);
    EXPECT(findAction(nakedActions, LaunchPresets::PickerActionKind::Delete) == nullptr);

    LaunchPresets::Picker nakedDefaultPicker;
    EXPECT(nakedDefaultPicker.load("snes", "Other Game.sfc", nakedCommands, nakedDevices, nullptr,
                                   client, error));
    const LaunchPresets::PickerPreset* alpha {nakedDefaultPicker.findPreset("command:Alpha")};
    EXPECT(alpha != nullptr && alpha->effective);
    if (alpha != nullptr)
        EXPECT(alpha->effectiveSource == LaunchPresets::PresetSource::DeviceSystemDefault);
}
