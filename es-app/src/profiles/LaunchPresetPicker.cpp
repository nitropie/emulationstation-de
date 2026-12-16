//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetPicker.cpp
//

#include "profiles/LaunchPresetPicker.h"

#include "profiles/ProfilePresetStore.h"

#include <algorithm>
#include <map>
#include <utility>

namespace
{
    const LaunchCommand* findIntegratedCommand(const std::vector<LaunchCommand>& commands,
                                               const std::string& system,
                                               const std::string& preferredLabel)
    {
        const auto matchesSystem = [&system](const LaunchCommand& command) {
            return command.integrated && (command.system.empty() || command.system == system);
        };
        if (!preferredLabel.empty()) {
            for (const LaunchCommand& command : commands) {
                if (matchesSystem(command) && command.label == preferredLabel)
                    return &command;
            }
        }
        for (const LaunchCommand& command : commands) {
            if (matchesSystem(command))
                return &command;
        }
        return nullptr;
    }

    void classifyPreset(const Configurator::Client& client,
                        const std::string& launcherPrefix,
                        const std::string& system,
                        const std::string& optionSetJson,
                        Configurator::Classification& classification,
                        std::string& reason)
    {
        Configurator::ValidationResult validation;
        Configurator::Error error;
        if (!client.validate(launcherPrefix, system, optionSetJson, validation, error)) {
            classification = Configurator::Classification::Incompatible;
            reason = error.describe();
            return;
        }
        classification = validation.status;
        reason.clear();
        if (classification == Configurator::Classification::Incompatible) {
            for (const Configurator::ComponentClassification& component : validation.components) {
                if (component.reason.has_value() && !component.reason->empty()) {
                    reason = *component.reason;
                    break;
                }
            }
        }
    }

} // namespace

namespace LaunchPresets
{
    const char* pickerPresetKindName(const PickerPresetKind kind)
    {
        switch (kind) {
            case PickerPresetKind::Device:
                return "device";
            case PickerPresetKind::User:
                return "user";
            case PickerPresetKind::Naked:
                return "naked";
        }
        return "unknown";
    }

    const char* pickerActionName(const PickerActionKind kind)
    {
        switch (kind) {
            case PickerActionKind::Launch:
                return "launch";
            case PickerActionKind::Configure:
                return "configure";
            case PickerActionKind::SetGameDefault:
                return "set-game-default";
            case PickerActionKind::UnsetGameDefault:
                return "unset-game-default";
            case PickerActionKind::SetSystemDefault:
                return "set-system-default";
            case PickerActionKind::UnsetSystemDefault:
                return "unset-system-default";
            case PickerActionKind::Delete:
                return "delete";
            case PickerActionKind::Back:
                return "back";
        }
        return "unknown";
    }

    bool pickerLaunchOnly(const bool kidMode, const ProfileRbac::State& state)
    {
        return kidMode || !ProfileRbac::canManageOwnSettings(state);
    }

    bool Picker::loadStructure(const std::string& system,
                               const std::string& gameKey,
                               const std::vector<LaunchCommand>& commands,
                               const DevicePresetReader& devices,
                               const ProfilePresets::Store* store,
                               std::string& error)
    {
        error.clear();
        mSystem = system;
        mGameKey = gameKey;
        mPresets.clear();
        mHasIntegratedLauncher = false;

        if (system.empty() || gameKey.empty()) {
            error = "the picker needs a system and a game key";
            return false;
        }

        const LaunchCommand* defaultIntegrated {findIntegratedCommand(commands, system, "")};
        mHasIntegratedLauncher = defaultIntegrated != nullptr;

        ProfilePresets::UserGameDefault userGameDefault;
        bool userGameDefaultFound {false};
        std::string userSystemDefaultUuid;
        bool userSystemDefaultFound {false};
        if (store != nullptr) {
            if (!store->getUserGameDefault(system, gameKey, userGameDefault,
                                           userGameDefaultFound, error)) {
                error = "cannot read the user game default: " + error;
                return false;
            }
            if (!store->getUserSystemDefault(system, userSystemDefaultUuid,
                                             userSystemDefaultFound, error)) {
                error = "cannot read the user system default: " + error;
                return false;
            }
        }

        const DeviceSystem* deviceSystem {devices.findSystem(system)};
        if (deviceSystem != nullptr) {
            for (const DevicePreset& devicePreset : deviceSystem->presets) {
                PickerPreset entry;
                entry.uuid = devicePreset.uuid;
                entry.name = devicePreset.name;
                entry.launcherLabel = devicePreset.label;
                entry.kind = PickerPresetKind::Device;
                entry.optionSetJson = devicePreset.optionSetJson;
                const LaunchCommand* integrated {
                    findIntegratedCommand(commands, system, devicePreset.label)};
                entry.integrated = integrated != nullptr;
                if (userGameDefaultFound &&
                    userGameDefault.kind == ProfilePresets::UserGameDefaultKind::Preset &&
                    userGameDefault.presetUuid == entry.uuid)
                    entry.userGameDefault = true;
                if (userSystemDefaultFound && userSystemDefaultUuid == entry.uuid)
                    entry.userSystemDefault = true;
                mPresets.push_back(std::move(entry));
            }
        }

        if (store != nullptr) {
            std::vector<ProfilePresets::UserPreset> userPresets;
            if (!store->listUserPresets(system, userPresets, error)) {
                error = "cannot list the user presets: " + error;
                return false;
            }
            for (const ProfilePresets::UserPreset& userPreset : userPresets) {
                PickerPreset entry;
                entry.uuid = userPreset.uuid;
                entry.name = userPreset.name;
                entry.launcherLabel = userPreset.launcherLabel;
                entry.kind = PickerPresetKind::User;
                entry.optionSetJson = userPreset.optionSetJson;
                const LaunchCommand* integrated {
                    findIntegratedCommand(commands, system, userPreset.launcherLabel)};
                entry.integrated = integrated != nullptr;
                if (userGameDefaultFound &&
                    userGameDefault.kind == ProfilePresets::UserGameDefaultKind::Preset &&
                    userGameDefault.presetUuid == entry.uuid)
                    entry.userGameDefault = true;
                if (userSystemDefaultFound && userSystemDefaultUuid == entry.uuid)
                    entry.userSystemDefault = true;
                mPresets.push_back(std::move(entry));
            }
        }

        // Naked launchers keep working: every non-integrated <command> entry is a preset with
        // an empty option set. When the system has no integrated launcher, the old label-based
        // default (launch_defaults.json, otherwise the first command) is the effective one.
        const std::string* nakedDefaultLabel {devices.launchDefaultLabel(system, gameKey)};
        bool nakedEffectiveAssigned {false};
        for (const LaunchCommand& command : commands) {
            if (command.integrated)
                continue;
            PickerPreset entry;
            entry.uuid = "command:" + command.label;
            entry.name = command.label.empty() ? "DEFAULT" : command.label;
            entry.launcherLabel = command.label;
            entry.kind = PickerPresetKind::Naked;
            entry.classification = Configurator::Classification::Compatible;
            entry.integrated = false;
            if (!mHasIntegratedLauncher && nakedDefaultLabel != nullptr &&
                !nakedDefaultLabel->empty() && *nakedDefaultLabel == command.label) {
                entry.effective = true;
                entry.effectiveSourceSet = true;
                entry.effectiveSource = PresetSource::DeviceGameDefault;
                nakedEffectiveAssigned = true;
            }
            mPresets.push_back(std::move(entry));
        }
        if (!mHasIntegratedLauncher && !nakedEffectiveAssigned) {
            for (PickerPreset& entry : mPresets) {
                if (entry.kind == PickerPresetKind::Naked) {
                    entry.effective = true;
                    entry.effectiveSourceSet = true;
                    entry.effectiveSource = PresetSource::DeviceSystemDefault;
                    break;
                }
            }
        }

        return true;
    }

    bool Picker::classify(const std::vector<LaunchCommand>& commands,
                          const DevicePresetReader& devices,
                          const ProfilePresets::Store* store,
                          const Configurator::Client& client,
                          std::string& error)
    {
        error.clear();
        if (mSystem.empty() || mGameKey.empty()) {
            error = "the picker needs a system and a game key";
            return false;
        }

        const LaunchCommand* defaultIntegrated {findIntegratedCommand(commands, mSystem, "")};
        mHasIntegratedLauncher = defaultIntegrated != nullptr;

        ResolvedPreset resolved;
        bool effectiveFound {false};
        if (mHasIntegratedLauncher) {
            Resolver resolver {client, devices, store};
            std::string resolveError;
            if (resolver.resolve(defaultIntegrated->command, mSystem, mGameKey, resolved,
                                 resolveError))
                effectiveFound = true;
        }

        // Reuse classifications for identical launcher/option-set pairs in this open, including
        // the classification the resolver already obtained for the effective candidate.
        std::map<std::pair<std::string, std::string>,
                 std::pair<Configurator::Classification, std::string>>
            classifications;
        if (effectiveFound && defaultIntegrated != nullptr) {
            classifications.emplace(
                std::make_pair(defaultIntegrated->command, resolved.optionSetJson),
                std::make_pair(resolved.classification, std::string {}));
        }

        for (PickerPreset& entry : mPresets) {
            if (entry.kind == PickerPresetKind::Naked)
                continue;
            entry.classification = Configurator::Classification::Compatible;
            entry.classificationReason.clear();
            entry.effective = false;
            entry.effectiveSourceSet = false;
            entry.adHocEffective = false;
            const LaunchCommand* integrated {
                findIntegratedCommand(commands, mSystem, entry.launcherLabel)};
            entry.integrated = integrated != nullptr;
            if (integrated != nullptr) {
                const auto key {std::make_pair(integrated->command, entry.optionSetJson)};
                const auto cached {classifications.find(key)};
                if (cached != classifications.end()) {
                    entry.classification = cached->second.first;
                    entry.classificationReason = cached->second.second;
                }
                else {
                    classifyPreset(client, integrated->command, mSystem, entry.optionSetJson,
                                   entry.classification, entry.classificationReason);
                    classifications.emplace(
                        key,
                        std::make_pair(entry.classification, entry.classificationReason));
                }
            }
            if (effectiveFound && resolved.presetUuid == entry.uuid) {
                entry.effective = true;
                entry.effectiveSourceSet = true;
                entry.effectiveSource = resolved.source;
                entry.adHocEffective = resolved.isAdHoc;
            }
        }
        return true;
    }

    bool Picker::load(const std::string& system,
                      const std::string& gameKey,
                      const std::vector<LaunchCommand>& commands,
                      const DevicePresetReader& devices,
                      const ProfilePresets::Store* store,
                      const Configurator::Client& client,
                      std::string& error)
    {
        if (!loadStructure(system, gameKey, commands, devices, store, error))
            return false;
        return classify(commands, devices, store, client, error);
    }

    const PickerPreset* Picker::findPreset(const std::string& uuid) const
    {
        const auto found {
            std::find_if(mPresets.cbegin(), mPresets.cend(),
                         [&uuid](const PickerPreset& preset) { return preset.uuid == uuid; })};
        return found == mPresets.cend() ? nullptr : &*found;
    }

    std::vector<PickerAction> Picker::actions(const PickerPreset& preset,
                                              const bool launchOnly) const
    {
        std::vector<PickerAction> result;
        const auto add = [&result](const PickerActionKind kind, const bool enabled,
                                   std::string reason) {
            result.push_back(PickerAction {kind, enabled, std::move(reason)});
        };
        const bool compatible {preset.classification != Configurator::Classification::Incompatible};
        const std::string incompatibleReason {compatible ? "" : "INCOMPATIBLE"};

        add(PickerActionKind::Launch, compatible, incompatibleReason);
        if (!launchOnly) {
            if (preset.integrated && preset.kind != PickerPresetKind::Naked)
                add(PickerActionKind::Configure, compatible, incompatibleReason);
            if (preset.kind == PickerPresetKind::User ||
                preset.kind == PickerPresetKind::Device) {
                if (preset.userGameDefault)
                    add(PickerActionKind::UnsetGameDefault, true, "");
                else
                    add(PickerActionKind::SetGameDefault, compatible, incompatibleReason);
                if (preset.userSystemDefault)
                    add(PickerActionKind::UnsetSystemDefault, true, "");
                else
                    add(PickerActionKind::SetSystemDefault, compatible, incompatibleReason);
            }
            if (preset.kind == PickerPresetKind::User)
                add(PickerActionKind::Delete, true, "");
            else if (preset.kind == PickerPresetKind::Device)
                add(PickerActionKind::Delete, false, "DEVICE PRESET");
        }
        add(PickerActionKind::Back, true, "");
        return result;
    }

    bool Picker::validateDefaultTarget(const PickerPreset& preset, std::string& error) const
    {
        if (preset.kind != PickerPresetKind::User && preset.kind != PickerPresetKind::Device) {
            error = "only device or user presets can be used as defaults";
            return false;
        }
        if (preset.classification == Configurator::Classification::Incompatible) {
            error = "incompatible presets cannot be set as a default";
            return false;
        }
        return true;
    }

    bool Picker::setGameDefault(ProfilePresets::Store& store,
                                const std::string& gameKey,
                                const PickerPreset& preset,
                                std::string& error) const
    {
        error.clear();
        if (gameKey.empty()) {
            error = "a game key is required";
            return false;
        }
        if (!validateDefaultTarget(preset, error))
            return false;
        return store.setUserGameDefault(
            mSystem, gameKey,
            ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset,
                                             preset.uuid},
            error);
    }

    bool Picker::unsetGameDefault(ProfilePresets::Store& store,
                                  const std::string& gameKey,
                                  std::string& error) const
    {
        error.clear();
        if (gameKey.empty()) {
            error = "a game key is required";
            return false;
        }
        return store.clearUserGameDefault(mSystem, gameKey, error);
    }

    bool Picker::setSystemDefault(ProfilePresets::Store& store,
                                  const PickerPreset& preset,
                                  std::string& error) const
    {
        error.clear();
        if (!validateDefaultTarget(preset, error))
            return false;
        return store.setUserSystemDefault(mSystem, preset.uuid, error);
    }

    bool Picker::unsetSystemDefault(ProfilePresets::Store& store, std::string& error) const
    {
        error.clear();
        return store.clearUserSystemDefault(mSystem, error);
    }

    bool Picker::deleteUserPreset(ProfilePresets::Store& store,
                                  const PickerPreset& preset,
                                  std::string& error) const
    {
        error.clear();
        if (preset.kind != PickerPresetKind::User) {
            error = "device presets cannot be deleted";
            return false;
        }
        return store.deleteUserPreset(preset.uuid, error);
    }
} // namespace LaunchPresets
