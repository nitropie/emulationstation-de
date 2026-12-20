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
#include "profiles/DevicePresets.h"
#include "profiles/LaunchPresetPicker.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"

#include "LaunchPresetTestSupport.h"
#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using LaunchPresetTestSupport::fixturePath;
    using LaunchPresetTestSupport::loadDevicesFromFixture;
    using LaunchPresetTestSupport::loadPickerWithCachedValidation;
    using LaunchPresetTestSupport::presetJson;
    using LaunchPresetTestSupport::scriptPrefix;
    using ProfileDatabaseTestSupport::closeCleanly;
    using ProfileDatabaseTestSupport::execute;
    using ProfileDatabaseTestSupport::openRaw;
    using ProfileDatabaseTestSupport::RawDatabase;

    std::vector<LaunchCommand> integratedCommands()
    {
        return {LaunchCommand {scriptPrefix(), "RetroArch", true, "nes"}};
    }

    const LaunchPresets::PickerAction* findAction(
        const std::vector<LaunchPresets::PickerAction>& actions,
        const LaunchPresets::PickerActionKind kind)
    {
        for (const LaunchPresets::PickerAction& action : actions) {
            if (action.kind == kind)
                return &action;
        }
        return nullptr;
    }
} // namespace

#if !defined(_WIN64)
TEST_CASE(pickerListsPresetsMarksEffectiveAndClassifies)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset({"user-ok", "Player Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-ok", "compatible")},
                                  error));
    EXPECT(store.createUserPreset({"user-up", "Upgradable Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-up", "compatible")},
                                  error));
    EXPECT(store.createUserPreset({"user-bad", "Broken Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-bad", "incompatible")},
                                  error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;

    // A device game default from launch_defaults.json is the effective preset and source level.
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Device Game (USA).nes",
                                          integratedCommands(), devices, &store, client, error));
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
        EXPECT(upgradable->classification == Configurator::Classification::Compatible);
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
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "user-ok"},
        error));
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Device Game (USA).nes",
                                          integratedCommands(), devices, &store, client, error));
    const LaunchPresets::PickerPreset* userEffective {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* deviceNotEffective {picker.findPreset("dev-game")};
    EXPECT(userEffective != nullptr && userEffective->effective && userEffective->userGameDefault);
    if (userEffective != nullptr)
        EXPECT(userEffective->effectiveSource == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(deviceNotEffective != nullptr && !deviceNotEffective->effective &&
           !deviceNotEffective->userGameDefault);

    // User system default is used for a game without a game default.
    EXPECT(store.clearUserGameDefault("nes", "Device Game (USA).nes", error));
    EXPECT(store.setUserSystemDefault("nes", "user-ok", error));
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes",
                                          integratedCommands(), devices, &store, client, error));
    const LaunchPresets::PickerPreset* systemEffective {picker.findPreset("user-ok")};
    EXPECT(systemEffective != nullptr && systemEffective->effective &&
           systemEffective->userSystemDefault);
    if (systemEffective != nullptr)
        EXPECT(systemEffective->effectiveSource == LaunchPresets::PresetSource::UserSystemDefault);

    // Without user defaults the device system default is effective.
    EXPECT(store.clearUserSystemDefault("nes", error));
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes",
                                          integratedCommands(), devices, &store, client, error));
    const LaunchPresets::PickerPreset* deviceSystem {picker.findPreset("dev-default")};
    EXPECT(deviceSystem != nullptr && deviceSystem->effective);
    if (deviceSystem != nullptr)
        EXPECT(deviceSystem->effectiveSource == LaunchPresets::PresetSource::DeviceSystemDefault);

    // A device preset can be effective at the user-game or user-system source level.
    EXPECT(store.setUserGameDefault(
        "nes", "Precedence Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "dev-other"},
        error));
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes",
                                          integratedCommands(), devices, &store, client, error));
    const LaunchPresets::PickerPreset* deviceUserGame {picker.findPreset("dev-other")};
    EXPECT(deviceUserGame != nullptr && deviceUserGame->effective &&
           deviceUserGame->userGameDefault);
    if (deviceUserGame != nullptr)
        EXPECT(deviceUserGame->effectiveSource == LaunchPresets::PresetSource::UserGameDefault);
    EXPECT(store.clearUserGameDefault("nes", "Precedence Game.nes", error));
    EXPECT(store.setUserSystemDefault("nes", "dev-default", error));
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes",
                                          integratedCommands(), devices, &store, client, error));
    const LaunchPresets::PickerPreset* deviceUserSystem {picker.findPreset("dev-default")};
    EXPECT(deviceUserSystem != nullptr && deviceUserSystem->effective &&
           deviceUserSystem->userSystemDefault);
    if (deviceUserSystem != nullptr)
        EXPECT(deviceUserSystem->effectiveSource == LaunchPresets::PresetSource::UserSystemDefault);
}

TEST_CASE(pickerOrdersEffectiveThenDefaultsByPrecedence)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset({"user-ok", "Player Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-ok", "compatible")},
                                  error));
    EXPECT(store.createUserPreset({"user-up", "Upgradable Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-up", "compatible")},
                                  error));
    EXPECT(store.createUserPreset({"user-bad", "Broken Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-bad", "compatible")},
                                  error));
    EXPECT(store.setUserGameDefault(
        "nes", "Device Game (USA).nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, "user-ok"},
        error));
    EXPECT(store.setUserSystemDefault("nes", "dev-other", error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Device Game (USA).nes",
                                          integratedCommands(), devices, &store, client, error));
    EXPECT(error.empty());

    const std::vector<std::string> expectedOrder {"user-ok", "dev-game", "dev-other", "dev-default",
                                                  "dev-bad", "user-bad", "user-up"};
    EXPECT(picker.presets().size() == expectedOrder.size());
    for (std::size_t index {0}; index < expectedOrder.size() && index < picker.presets().size();
         ++index)
        EXPECT(picker.presets()[index].uuid == expectedOrder[index]);

    const LaunchPresets::PickerPreset* userGame {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* deviceGame {picker.findPreset("dev-game")};
    const LaunchPresets::PickerPreset* userSystem {picker.findPreset("dev-other")};
    const LaunchPresets::PickerPreset* deviceSystem {picker.findPreset("dev-default")};
    EXPECT(userGame != nullptr && deviceGame != nullptr && userSystem != nullptr &&
           deviceSystem != nullptr);
    if (userGame == nullptr || deviceGame == nullptr || userSystem == nullptr ||
        deviceSystem == nullptr)
        return;
    EXPECT(userGame->effective && userGame->userGameDefault && !userGame->deviceGameDefault &&
           !userGame->userSystemDefault && !userGame->deviceSystemDefault);
    EXPECT(!deviceGame->effective && !deviceGame->userGameDefault &&
           deviceGame->deviceGameDefault && !deviceGame->userSystemDefault &&
           !deviceGame->deviceSystemDefault);
    EXPECT(!userSystem->effective && !userSystem->userGameDefault &&
           !userSystem->deviceGameDefault && userSystem->userSystemDefault &&
           !userSystem->deviceSystemDefault);
    EXPECT(!deviceSystem->effective && !deviceSystem->userGameDefault &&
           !deviceSystem->deviceGameDefault && !deviceSystem->userSystemDefault &&
           deviceSystem->deviceSystemDefault);
}

TEST_CASE(pickerStructureLoadsBeforeClassification)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset({"user-ok", "Player Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-ok", "compatible")},
                                  error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;

    // The structural pass lists every preset immediately without running the configurator;
    // classification and the effective marker are filled in by the later classification pass.
    EXPECT(picker.loadStructure("nes", "Precedence Game.nes", integratedCommands(), devices, &store,
                                error));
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
        EXPECT(brokenDeviceBefore->classification == Configurator::Classification::Compatible);
        EXPECT(brokenDeviceBefore->classificationReason.empty());
    }

    EXPECT(picker.classify(integratedCommands(), devices, &store, client, error));
    EXPECT(error.empty());
    const LaunchPresets::PickerPreset* deviceDefaultAfter {picker.findPreset("dev-default")};
    const LaunchPresets::PickerPreset* brokenDeviceAfter {picker.findPreset("dev-bad")};
    EXPECT(deviceDefaultAfter != nullptr && deviceDefaultAfter->effective &&
           deviceDefaultAfter->effectiveSource == LaunchPresets::PresetSource::DeviceSystemDefault);
    EXPECT(brokenDeviceAfter != nullptr &&
           brokenDeviceAfter->classification == Configurator::Classification::Incompatible &&
           brokenDeviceAfter->classificationReason == "fake incompatible");
}

TEST_CASE(pickerActionPermissionsFollowModeAndClassification)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset({"user-ok", "Player Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-ok", "compatible")},
                                  error));
    EXPECT(store.createUserPreset({"user-bad", "Broken Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-bad", "incompatible")},
                                  error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes",
                                          integratedCommands(), devices, &store, client, error));

    const LaunchPresets::PickerPreset* userOk {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* userBad {picker.findPreset("user-bad")};
    const LaunchPresets::PickerPreset* deviceOk {picker.findPreset("dev-default")};
    const LaunchPresets::PickerPreset* deviceBad {picker.findPreset("dev-bad")};
    EXPECT(userOk != nullptr && userBad != nullptr && deviceOk != nullptr && deviceBad != nullptr);
    if (userOk == nullptr || userBad == nullptr || deviceOk == nullptr || deviceBad == nullptr)
        return;

    const std::vector<LaunchPresets::PickerAction> userActions {picker.actions(*userOk, false)};
    EXPECT(userActions.size() == 7);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::Configure)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::SetGameDefault) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::SetGameDefault)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::SetSystemDefault) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::SetSystemDefault)->enabled);
    EXPECT(findAction(userActions, LaunchPresets::PickerActionKind::rename) != nullptr &&
           findAction(userActions, LaunchPresets::PickerActionKind::rename)->enabled);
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
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::rename) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::Delete) == nullptr);

    // A fixable incompatible user preset cannot launch or be set as a default, but CONFIGURE
    // opens repair mode and delete stays available. Kid/kiosk launch-only mode drops repair too.
    EXPECT(userBad->repairAvailable);
    const std::vector<LaunchPresets::PickerAction> badActions {picker.actions(*userBad, false)};
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           !findAction(badActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           findAction(badActions, LaunchPresets::PickerActionKind::Configure)->enabled &&
           findAction(badActions, LaunchPresets::PickerActionKind::Configure)->reason.empty());
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::SetGameDefault) != nullptr &&
           !findAction(badActions, LaunchPresets::PickerActionKind::SetGameDefault)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::SetSystemDefault) != nullptr &&
           !findAction(badActions, LaunchPresets::PickerActionKind::SetSystemDefault)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::rename) != nullptr &&
           findAction(badActions, LaunchPresets::PickerActionKind::rename)->enabled);
    EXPECT(findAction(badActions, LaunchPresets::PickerActionKind::Delete) != nullptr &&
           findAction(badActions, LaunchPresets::PickerActionKind::Delete)->enabled);
    const std::vector<LaunchPresets::PickerAction> badLaunchOnly {picker.actions(*userBad, true)};
    EXPECT(badLaunchOnly.size() == 2);
    EXPECT(findAction(badLaunchOnly, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           !findAction(badLaunchOnly, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(badLaunchOnly, LaunchPresets::PickerActionKind::Configure) == nullptr);
    EXPECT(findAction(badLaunchOnly, LaunchPresets::PickerActionKind::rename) == nullptr);
    EXPECT(findAction(badLaunchOnly, LaunchPresets::PickerActionKind::Delete) == nullptr);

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
    EXPECT(findAction(deviceActions, LaunchPresets::PickerActionKind::rename) == nullptr);
    EXPECT(findAction(deviceActions, LaunchPresets::PickerActionKind::Delete) != nullptr);
    if (const LaunchPresets::PickerAction* remove {
            findAction(deviceActions, LaunchPresets::PickerActionKind::Delete)}) {
        EXPECT(!remove->enabled);
        EXPECT(remove->reason.empty());
    }
    const std::vector<LaunchPresets::PickerAction> badDeviceActions {
        picker.actions(*deviceBad, false)};
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           !findAction(badDeviceActions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           !findAction(badDeviceActions, LaunchPresets::PickerActionKind::Configure)->enabled);
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetGameDefault) !=
               nullptr &&
           !findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetGameDefault)->enabled);
    EXPECT(
        findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetSystemDefault) !=
            nullptr &&
        !findAction(badDeviceActions, LaunchPresets::PickerActionKind::SetSystemDefault)->enabled);
    EXPECT(findAction(badDeviceActions, LaunchPresets::PickerActionKind::rename) == nullptr);

    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::User, false}) == false);
    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::Admin, false}) == false);
    EXPECT(LaunchPresets::pickerLaunchOnly(true, {ProfileRbac::Role::User, false}) == true);
    EXPECT(LaunchPresets::pickerLaunchOnly(true, {ProfileRbac::Role::Admin, false}) == true);
    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::User, true}) == true);
    EXPECT(LaunchPresets::pickerLaunchOnly(false, {ProfileRbac::Role::Guest, false}) == true);
}

TEST_CASE(pickerMutationsPersistAndNakedSystemsStayCompatible)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset({"user-ok", "Player Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-ok", "compatible")},
                                  error));
    EXPECT(store.createUserPreset({"user-bad", "Broken Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-bad", "incompatible")},
                                  error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes",
                                          integratedCommands(), devices, &store, client, error));
    const LaunchPresets::PickerPreset* userOk {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* userBad {picker.findPreset("user-bad")};
    const LaunchPresets::PickerPreset* device {picker.findPreset("dev-default")};
    EXPECT(userOk != nullptr && userBad != nullptr && device != nullptr);
    if (userOk == nullptr || userBad == nullptr || device == nullptr)
        return;

    EXPECT(picker.setGameDefault(store, *userOk, error));
    ProfilePresets::UserGameDefault gameDefault;
    bool found {false};
    EXPECT(store.getUserGameDefault("nes", "Precedence Game.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::preset &&
           gameDefault.presetUuid == "user-ok");
    EXPECT(picker.setSystemDefault(store, *userOk, error));
    std::string systemDefault;
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found && systemDefault == "user-ok");
    EXPECT(!picker.setGameDefault(store, *userBad, error));
    EXPECT(!error.empty());
    EXPECT(!picker.setSystemDefault(store, *userBad, error));
    EXPECT(!picker.deleteUserPreset(store, *device, error));
    EXPECT(error.find("device") != std::string::npos);
    EXPECT(picker.unsetGameDefault(store, error));
    EXPECT(store.getUserGameDefault("nes", "Precedence Game.nes", gameDefault, found, error));
    EXPECT(!found);
    EXPECT(picker.unsetSystemDefault(store, error));
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(!found);

    // A device preset can be set as a user game/system default and unset again.
    EXPECT(picker.setGameDefault(store, *device, error));
    EXPECT(error.empty());
    EXPECT(store.getUserGameDefault("nes", "Precedence Game.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.presetUuid == "dev-default");
    EXPECT(picker.setSystemDefault(store, *device, error));
    EXPECT(error.empty());
    EXPECT(store.getUserSystemDefault("nes", systemDefault, found, error));
    EXPECT(found && systemDefault == "dev-default");
    EXPECT(picker.unsetGameDefault(store, error));
    EXPECT(picker.unsetSystemDefault(store, error));
    EXPECT(picker.deleteUserPreset(store, *userBad, error));
    ProfilePresets::UserPreset gone;
    EXPECT(store.getUserPreset("user-bad", gone, found, error));
    EXPECT(!found);

    // A naked system's commands are synthetic compatible presets with no option sets; the old
    // label-based default selects the effective command.
    LaunchPresets::DevicePresets nakedDevices;
    EXPECT(nakedDevices.loadLaunchDefaultsFromJson(R"({"snes":{"Naked Game.sfc":"Beta"}})", error));
    const std::vector<LaunchCommand> nakedCommands {
        LaunchCommand {"true %ROM%", "Alpha", false, ""},
        LaunchCommand {"true %ROM%", "Beta", false, ""}};
    LaunchPresets::Picker nakedPicker;
    EXPECT(nakedPicker.load("snes", "Naked Game.sfc", nakedCommands, nakedDevices, nullptr, client,
                            error));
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
    EXPECT(findAction(nakedActions, LaunchPresets::PickerActionKind::rename) == nullptr);
    EXPECT(findAction(nakedActions, LaunchPresets::PickerActionKind::Delete) == nullptr);

    LaunchPresets::Picker nakedDefaultPicker;
    EXPECT(nakedDefaultPicker.load("snes", "Other Game.sfc", nakedCommands, nakedDevices, nullptr,
                                   client, error));
    const LaunchPresets::PickerPreset* alpha {nakedDefaultPicker.findPreset("command:Alpha")};
    EXPECT(alpha != nullptr && alpha->effective);
    if (alpha != nullptr)
        EXPECT(alpha->effectiveSource == LaunchPresets::PresetSource::DeviceSystemDefault);
}

TEST_CASE(pickerRejectsInvalidLoadsAndActions)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    LaunchPresets::DevicePresets devices;
    std::string error;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};

    LaunchPresets::Picker picker;
    EXPECT(!picker.loadStructure("", "Game.nes", integratedCommands(), devices, &store, error));
    EXPECT(error.find("system and a game key") != std::string::npos);
    EXPECT(!picker.loadStructure("nes", "", integratedCommands(), devices, &store, error));
    EXPECT(error.find("system and a game key") != std::string::npos);
    EXPECT(!picker.classify(integratedCommands(), devices, &store, client, error));
    EXPECT(error.find("system and a game key") != std::string::npos);

    // The editor cannot set a game key default before a game key is loaded.
    LaunchPresets::PickerPreset userPreset;
    userPreset.uuid = "user-id";
    userPreset.name = "User";
    userPreset.kind = LaunchPresets::PickerPresetKind::User;
    EXPECT(!picker.setGameDefault(store, userPreset, error));
    EXPECT(error.find("game key") != std::string::npos);
    EXPECT(!picker.unsetGameDefault(store, error));
    EXPECT(error.find("game key") != std::string::npos);

    // Non-user/non-device presets are rejected as defaults and cannot be deleted.
    LaunchPresets::PickerPreset nakedPreset {userPreset};
    nakedPreset.kind = LaunchPresets::PickerPresetKind::Naked;
    EXPECT(!picker.setSystemDefault(store, nakedPreset, error));
    EXPECT(error.find("only device or user") != std::string::npos);
    EXPECT(!picker.deleteUserPreset(store, nakedPreset, error));
    EXPECT(error.find("command presets") != std::string::npos);
    EXPECT(!picker.renameUserPreset(store, nakedPreset, "Renamed", error));
    EXPECT(error.find("command presets") != std::string::npos);
    LaunchPresets::PickerPreset adHocPreset {userPreset};
    adHocPreset.kind = LaunchPresets::PickerPresetKind::AdHoc;
    EXPECT(!picker.deleteUserPreset(store, adHocPreset, error));
    EXPECT(error.find("ad-hoc presets") != std::string::npos);
    EXPECT(!picker.renameUserPreset(store, adHocPreset, "Renamed", error));
    EXPECT(error.find("ad-hoc presets") != std::string::npos);
    const std::vector<LaunchPresets::PickerAction> adHocActions {
        picker.actions(adHocPreset, false)};
    EXPECT(findAction(adHocActions, LaunchPresets::PickerActionKind::rename) == nullptr);
    LaunchPresets::PickerPreset devicePreset {userPreset};
    devicePreset.kind = LaunchPresets::PickerPresetKind::Device;
    EXPECT(!picker.renameUserPreset(store, devicePreset, "Renamed", error));
    EXPECT(error.find("device presets") != std::string::npos);

    // A configurator failure during structural classification surfaces as an error.
    LaunchPresets::Picker failingPicker;
    EXPECT(failingPicker.loadStructure("nes", "Precedence Game.nes",
                                       {LaunchCommand {"", "RetroArch", true, "nes"}}, devices,
                                       &store, error));
    EXPECT(!failingPicker.classify({LaunchCommand {"", "RetroArch", true, "nes"}}, devices, &store,
                                   client, error));
    EXPECT(error.find("configurator validate failed") != std::string::npos);
}

TEST_CASE(pickerHidesRepairForSchemaTooNewUserPreset)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const std::string uuid {"33333333-3333-4333-8333-333333333333"};
    EXPECT(store.createUserPreset(
        {uuid, "Future Choice", "nes", "RetroArch",
         R"({"schema":"nitropod.preset","version":2,"uuid":")" + uuid +
             R"(","name":"Future Choice","origin":"user","template":"nes-retroarch","selection":{"fake_id":"future","fake_status":"compatible"}})"},
        error));

    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes",
                                          integratedCommands(), devices, &store, client, error));
    EXPECT(error.empty());
    const LaunchPresets::PickerPreset* future {picker.findPreset(uuid)};
    EXPECT(future != nullptr);
    if (future == nullptr)
        return;
    EXPECT(future->classification == Configurator::Classification::Incompatible);
    EXPECT(!future->repairAvailable);
    EXPECT(future->classificationReason == "schema-too-new");
    const std::vector<LaunchPresets::PickerAction> actions {picker.actions(*future, false)};
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::Launch) != nullptr &&
           !findAction(actions, LaunchPresets::PickerActionKind::Launch)->enabled);
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::Configure) != nullptr &&
           !findAction(actions, LaunchPresets::PickerActionKind::Configure)->enabled);
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::Configure)->reason ==
           "INCOMPATIBLE");
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::SetGameDefault) != nullptr &&
           !findAction(actions, LaunchPresets::PickerActionKind::SetGameDefault)->enabled);
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::SetSystemDefault) != nullptr &&
           !findAction(actions, LaunchPresets::PickerActionKind::SetSystemDefault)->enabled);
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::rename) != nullptr &&
           findAction(actions, LaunchPresets::PickerActionKind::rename)->enabled);
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::Delete) != nullptr &&
           findAction(actions, LaunchPresets::PickerActionKind::Delete)->enabled);
    const std::vector<LaunchPresets::PickerAction> launchOnly {picker.actions(*future, true)};
    EXPECT(launchOnly.size() == 2);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::Configure) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::rename) == nullptr);
    EXPECT(findAction(launchOnly, LaunchPresets::PickerActionKind::Delete) == nullptr);

    bool changed {false};
    EXPECT(picker.renameUserPreset(store, *future, "  Future Renamed  ", error, &changed));
    EXPECT(changed);
    EXPECT(error.empty());
    ProfilePresets::UserPreset renamed;
    bool found {false};
    EXPECT(store.getUserPreset(uuid, renamed, found, error));
    EXPECT(found && renamed.name == "Future Renamed");
    EXPECT(
        renamed.optionSetJson ==
        R"({"schema":"nitropod.preset","version":2,"uuid":"33333333-3333-4333-8333-333333333333","name":"Future Renamed","origin":"user","template":"nes-retroarch","selection":{"fake_id":"future","fake_status":"compatible"}})");
}

TEST_CASE(pickerClassifiesConfiguratorExit78AsIncompatible)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    EXPECT(store.createUserPreset({"user-ok", "Player Choice", "nes", "RetroArch",
                                   presetJson("nes", "user-ok", "compatible")},
                                  error));
    LaunchPresets::DevicePresets devices;
    EXPECT(loadDevicesFromFixture(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    const std::vector<LaunchCommand> commands {LaunchCommand {
        LaunchPresetTestSupport::configErrorPrefix("incompatible"), "RetroArch", true, "nes"}};
    EXPECT(loadPickerWithCachedValidation(picker, "nes", "Precedence Game.nes", commands, devices,
                                          &store, client, error));
    EXPECT(error.empty());
    const LaunchPresets::PickerPreset* user {picker.findPreset("user-ok")};
    const LaunchPresets::PickerPreset* deviceDefault {picker.findPreset("dev-default")};
    EXPECT(user != nullptr && deviceDefault != nullptr);
    if (user != nullptr) {
        EXPECT(user->classification == Configurator::Classification::Incompatible);
        EXPECT(!user->effective);
    }
    if (deviceDefault != nullptr) {
        EXPECT(deviceDefault->classification == Configurator::Classification::Incompatible);
        EXPECT(!deviceDefault->effective);
    }
}

TEST_CASE(pickerRenamePreservesIdentityDocumentAndReferences)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const std::string uuid {"user-bad"};
    const std::string originalDocument {
        R"({"schema":"nitropod.preset","version":1,"uuid":"user-bad","name":"Broken Choice","origin":"user","aliases":[],"template":"nes-retroarch","selection":{"fake_status":"incompatible","core":"fceumm","fake_id":"test","fceumm.game_genie":"false","retroarch.video_threaded":"true"}})"};
    EXPECT(store.createUserPreset({uuid, "Broken Choice", "nes", "RetroArch", originalDocument},
                                  error));
    EXPECT(store.setUserGameDefault(
        "nes", "Precedence Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, uuid},
        error));
    EXPECT(
        store.setAdHocConfiguration({"nes", "Ad Hoc Game.nes", R"({"adHoc":true})", uuid}, error));

    LaunchPresets::DevicePresets devices;
    EXPECT(LaunchPresetTestSupport::loadDevices(devices, error));
    Configurator::Client client {std::chrono::milliseconds {3000}};
    LaunchPresets::Picker picker;
    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store, client,
                       error));
    const LaunchPresets::PickerPreset* userBad {picker.findPreset(uuid)};
    EXPECT(userBad != nullptr);
    if (userBad == nullptr)
        return;
    EXPECT(userBad->kind == LaunchPresets::PickerPresetKind::User);
    EXPECT(userBad->classification == Configurator::Classification::Incompatible);
    EXPECT(!userBad->effective && userBad->userGameDefault);
    const std::vector<LaunchPresets::PickerAction> actions {picker.actions(*userBad, false)};
    EXPECT(findAction(actions, LaunchPresets::PickerActionKind::rename) != nullptr &&
           findAction(actions, LaunchPresets::PickerActionKind::rename)->enabled);

    bool changed {false};
    EXPECT(picker.renameUserPreset(store, *userBad, "  Renamed Choice  ", error, &changed));
    EXPECT(changed);
    EXPECT(error.empty());
    const std::string expectedDocument {
        R"({"schema":"nitropod.preset","version":1,"uuid":"user-bad","name":"Renamed Choice","origin":"user","aliases":[],"template":"nes-retroarch","selection":{"fake_status":"incompatible","core":"fceumm","fake_id":"test","fceumm.game_genie":"false","retroarch.video_threaded":"true"}})"};
    ProfilePresets::UserPreset renamed;
    bool found {false};
    EXPECT(store.getUserPreset(uuid, renamed, found, error));
    EXPECT(found);
    EXPECT(renamed.uuid == uuid);
    EXPECT(renamed.name == "Renamed Choice");
    EXPECT(renamed.system == "nes");
    EXPECT(renamed.launcherLabel == "RetroArch");
    EXPECT(renamed.optionSetJson == expectedDocument);
    Configurator::Preset parsed;
    Configurator::Preset originalParsed;
    Configurator::Error parseError;
    EXPECT(Configurator::parsePresetText(renamed.optionSetJson, parsed, parseError));
    EXPECT(Configurator::parsePresetText(originalDocument, originalParsed, parseError));
    EXPECT(parsed.uuid == originalParsed.uuid);
    EXPECT(parsed.name == "Renamed Choice");
    EXPECT(parsed.origin == originalParsed.origin);
    EXPECT(parsed.aliases == originalParsed.aliases);
    EXPECT(parsed.templateId == originalParsed.templateId);
    EXPECT(parsed.selection == originalParsed.selection);

    ProfilePresets::UserGameDefault gameDefault;
    EXPECT(store.getUserGameDefault("nes", "Precedence Game.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::preset &&
           gameDefault.presetUuid == uuid);
    ProfilePresets::AdHocConfiguration adHoc;
    EXPECT(store.getAdHocConfiguration("nes", "Ad Hoc Game.nes", adHoc, found, error));
    EXPECT(found && adHoc.sourcePresetUuid == uuid && adHoc.optionSetJson == R"({"adHoc":true})");

    EXPECT(picker.load("nes", "Precedence Game.nes", integratedCommands(), devices, &store, client,
                       error));
    const LaunchPresets::PickerPreset* reloaded {picker.findPreset(uuid)};
    EXPECT(reloaded != nullptr);
    if (reloaded != nullptr) {
        EXPECT(reloaded->name == "Renamed Choice");
        EXPECT(reloaded->kind == LaunchPresets::PickerPresetKind::User);
        EXPECT(reloaded->classification == Configurator::Classification::Incompatible);
        EXPECT(!reloaded->effective && reloaded->userGameDefault);
    }
    const LaunchPresets::PickerPreset* deviceDefault {picker.findPreset("dev-default")};
    EXPECT(deviceDefault != nullptr && deviceDefault->effective &&
           deviceDefault->effectiveSource == LaunchPresets::PresetSource::DeviceSystemDefault);
}

TEST_CASE(pickerRenameRejectsInvalidUnchangedAndFailedWrites)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-preset-picker"};
    const fs::path path {tempDirectory.path() / "profile.db"};
    ProfileDatabase database {path.string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const std::string spacedDocument {
        presetJson("nes", "compatible", "user-spaced", "  Spaced Choice  ")};
    EXPECT(store.createUserPreset(
        {"user-spaced", "  Spaced Choice  ", "nes", "RetroArch", spacedDocument}, error));
    EXPECT(store.createUserPreset({"user-malformed", "Malformed", "nes", "RetroArch", "not json"},
                                  error));

    LaunchPresets::Picker picker;
    LaunchPresets::PickerPreset spaced;
    spaced.uuid = "user-spaced";
    spaced.name = "  Spaced Choice  ";
    spaced.kind = LaunchPresets::PickerPresetKind::User;

    RawDatabase raw;
    EXPECT(openRaw(path, SQLITE_OPEN_READWRITE, raw));
    if (raw.db == nullptr)
        return;
    EXPECT(execute(
        raw.db,
        "CREATE TRIGGER rename_no_write BEFORE UPDATE ON user_presets BEGIN SELECT RAISE(ABORT, "
        "'unexpected update'); END"));
    bool changed {true};
    EXPECT(picker.renameUserPreset(store, spaced, "Spaced Choice", error, &changed));
    EXPECT(!changed);
    EXPECT(error.empty());
    ProfilePresets::UserPreset read;
    bool found {false};
    EXPECT(store.getUserPreset("user-spaced", read, found, error));
    EXPECT(found && read.name == "  Spaced Choice  " && read.optionSetJson == spacedDocument);
    EXPECT(execute(raw.db, "DROP TRIGGER rename_no_write"));

    changed = true;
    EXPECT(!picker.renameUserPreset(store, spaced, "", error, &changed));
    EXPECT(!changed);
    EXPECT(error.find("name is required") != std::string::npos);
    EXPECT(!picker.renameUserPreset(store, spaced, " \t ", error, &changed));
    EXPECT(error.find("name is required") != std::string::npos);
    EXPECT(store.getUserPreset("user-spaced", read, found, error));
    EXPECT(found && read.name == "  Spaced Choice  " && read.optionSetJson == spacedDocument);

    LaunchPresets::PickerPreset malformed;
    malformed.uuid = "user-malformed";
    malformed.name = "Malformed";
    malformed.kind = LaunchPresets::PickerPresetKind::User;
    EXPECT(!picker.renameUserPreset(store, malformed, "Renamed", error, &changed));
    EXPECT(!changed);
    EXPECT(error.find("document") != std::string::npos);
    EXPECT(store.getUserPreset("user-malformed", read, found, error));
    EXPECT(found && read.name == "Malformed" && read.optionSetJson == "not json");

    EXPECT(execute(
        raw.db,
        "CREATE TRIGGER rename_fails BEFORE UPDATE ON user_presets BEGIN SELECT RAISE(ABORT, "
        "'rename denied'); END"));
    changed = true;
    EXPECT(!picker.renameUserPreset(store, spaced, "Another Name", error, &changed));
    EXPECT(!changed);
    EXPECT(error.find("rename denied") != std::string::npos);
    EXPECT(store.getUserPreset("user-spaced", read, found, error));
    EXPECT(found && read.name == "  Spaced Choice  " && read.optionSetJson == spacedDocument);
    EXPECT(execute(raw.db, "DROP TRIGGER rename_fails"));
    EXPECT(closeCleanly(raw, path));
}
#endif
