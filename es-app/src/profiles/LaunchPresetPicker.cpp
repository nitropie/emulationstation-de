//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetPicker.cpp
//

#include "profiles/LaunchPresetPicker.h"

#include "profiles/LaunchPresetEditor.h"
#include "profiles/ProfilePresetStore.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace
{
    using LaunchPresets::DevicePresets;
    using LaunchPresets::PickerPreset;
    using LaunchPresets::PickerPresetKind;
    using LaunchPresets::PresetSource;

    bool classifyPreset(const Configurator::Client& client,
                        const std::string& launcherPrefix,
                        const std::string& system,
                        const std::string& optionSetJson,
                        Configurator::Classification& classification,
                        bool& repairAvailable,
                        std::string& reason,
                        std::string& error)
    {
        error.clear();
        Configurator::ValidationResult validation;
        Configurator::Error clientError;
        const bool validated {
            client.validate(launcherPrefix, system, optionSetJson, validation, clientError)};
        const LaunchPresets::ValidationOutcome outcome {LaunchPresets::interpretValidationResult(
            validated ? &validation : nullptr, clientError)};
        if (!outcome.ok) {
            error = outcome.error;
            return false;
        }
        classification = outcome.classification;
        repairAvailable = outcome.repairAvailable;
        reason = outcome.reason;
        return true;
    }

    struct PickerInputs {
        ProfilePresets::UserGameDefault userGameDefault;
        bool userGameDefaultFound {false};
        std::string userSystemDefaultUuid;
        bool userSystemDefaultFound {false};
        ProfilePresets::AdHocConfiguration activeAdHoc;
        bool activeAdHocFound {false};
        std::vector<ProfilePresets::UserPreset> userPresets;
    };

    bool loadPickerInputs(const ProfilePresets::Store* store,
                          const std::string& system,
                          const std::string& gameKey,
                          PickerInputs& inputs,
                          std::string& error)
    {
        if (store == nullptr)
            return true;
        if (!store->getUserGameDefault(system, gameKey, inputs.userGameDefault,
                                       inputs.userGameDefaultFound, error)) {
            error = "cannot read the user game default: " + error;
            return false;
        }
        if (!store->getUserSystemDefault(system, inputs.userSystemDefaultUuid,
                                         inputs.userSystemDefaultFound, error)) {
            error = "cannot read the user system default: " + error;
            return false;
        }
        if (inputs.userGameDefaultFound &&
            inputs.userGameDefault.kind == ProfilePresets::UserGameDefaultKind::adHoc) {
            if (!store->getAdHocConfiguration(system, gameKey, inputs.activeAdHoc,
                                              inputs.activeAdHocFound, error)) {
                error = "cannot read the ad-hoc configuration: " + error;
                return false;
            }
        }
        if (!store->listUserPresets(system, inputs.userPresets, error)) {
            error = "cannot list the user presets: " + error;
            return false;
        }
        return true;
    }

    void appendStoredPresets(const std::string& system,
                             const std::string& gameKey,
                             const std::vector<LaunchCommand>& commands,
                             const DevicePresets& devices,
                             const PickerInputs& inputs,
                             std::vector<PickerPreset>& presets,
                             std::set<std::string>& usedUuids)
    {
        const Configurator::Preset* deviceGameDefault {
            devices.resolveLaunchDefault(system, gameKey)};
        const Configurator::Preset* deviceSystemDefault {devices.findSystemDefault(system)};
        const std::string deviceGameDefaultUuid {
            deviceGameDefault != nullptr ? deviceGameDefault->uuid : std::string {}};
        const std::string deviceSystemDefaultUuid {
            deviceSystemDefault != nullptr ? deviceSystemDefault->uuid : std::string {}};
        bool adHocSourceIsUser {false};
        if (inputs.activeAdHocFound) {
            for (const ProfilePresets::UserPreset& userPreset : inputs.userPresets) {
                if (userPreset.uuid == inputs.activeAdHoc.sourcePresetUuid) {
                    adHocSourceIsUser = true;
                    break;
                }
            }
        }
        bool activeAdHocMatched {false};
        const auto addPreset = [&](const PickerPresetKind kind, const std::string& uuid,
                                   const std::string& name, const std::string& launcherLabel,
                                   const std::string& optionSetJson) {
            PickerPreset entry;
            entry.uuid = uuid;
            entry.name = name;
            entry.launcherLabel = launcherLabel;
            entry.kind = kind;
            entry.optionSetJson = optionSetJson;
            entry.integrated =
                SystemCommands::findIntegratedCommand(commands, system, launcherLabel) != nullptr;
            if (kind == PickerPresetKind::Device) {
                entry.deviceGameDefault =
                    !deviceGameDefaultUuid.empty() && uuid == deviceGameDefaultUuid;
                entry.deviceSystemDefault =
                    !deviceSystemDefaultUuid.empty() && uuid == deviceSystemDefaultUuid;
            }
            const bool carriesAdHoc {inputs.activeAdHocFound &&
                                     inputs.activeAdHoc.sourcePresetUuid == uuid &&
                                     ((kind == PickerPresetKind::User && adHocSourceIsUser) ||
                                      (kind == PickerPresetKind::Device && !adHocSourceIsUser))};
            if (carriesAdHoc) {
                entry.userGameDefault = true;
                entry.adHocDefault = true;
                entry.optionSetJson = inputs.activeAdHoc.optionSetJson;
                activeAdHocMatched = true;
            }
            else if (inputs.userGameDefaultFound &&
                     inputs.userGameDefault.kind == ProfilePresets::UserGameDefaultKind::preset &&
                     inputs.userGameDefault.presetUuid == uuid) {
                entry.userGameDefault = true;
            }
            if (inputs.userSystemDefaultFound && inputs.userSystemDefaultUuid == uuid)
                entry.userSystemDefault = true;
            usedUuids.insert(uuid);
            presets.push_back(std::move(entry));
        };
        const Configurator::PresetsDocument* deviceSystem {devices.findSystem(system)};
        if (deviceSystem != nullptr) {
            for (const Configurator::Preset& devicePreset : deviceSystem->presets) {
                addPreset(PickerPresetKind::Device, devicePreset.uuid, devicePreset.name,
                          std::string {}, Configurator::serializePreset(devicePreset));
            }
        }
        for (const ProfilePresets::UserPreset& userPreset : inputs.userPresets) {
            addPreset(PickerPresetKind::User, userPreset.uuid, userPreset.name,
                      userPreset.launcherLabel, userPreset.optionSetJson);
        }
        if (inputs.activeAdHocFound && !activeAdHocMatched) {
            PickerPreset entry;
            entry.uuid = inputs.activeAdHoc.sourcePresetUuid;
            entry.name = inputs.activeAdHoc.sourcePresetUuid;
            const LaunchCommand* integrated {
                SystemCommands::findIntegratedCommand(commands, system, "")};
            entry.launcherLabel = integrated != nullptr ? integrated->label : std::string {};
            entry.kind = PickerPresetKind::AdHoc;
            entry.integrated = integrated != nullptr;
            entry.userGameDefault = true;
            entry.adHocDefault = true;
            entry.optionSetJson = inputs.activeAdHoc.optionSetJson;
            usedUuids.insert(entry.uuid);
            presets.push_back(std::move(entry));
        }
    }

    void appendNakedPresets(const std::string& system,
                            const std::string& gameKey,
                            const std::vector<LaunchCommand>& commands,
                            const DevicePresets& devices,
                            const bool hasIntegratedLauncher,
                            std::vector<PickerPreset>& presets,
                            std::set<std::string>& usedUuids)
    {
        const std::string* nakedDefaultLabel {devices.launchDefaultLabel(system, gameKey)};
        bool nakedEffectiveAssigned {false};
        for (const LaunchCommand& command : commands) {
            if (command.integrated)
                continue;
            const std::string baseUuid {command.label.empty() ? std::string {"command:default"} :
                                                                "command:" + command.label};
            std::string uuid {baseUuid};
            int suffix {2};
            while (!usedUuids.insert(uuid).second)
                uuid = baseUuid + "#" + std::to_string(suffix++);
            PickerPreset entry;
            entry.uuid = uuid;
            entry.name = command.label.empty() ? _("DEFAULT") : command.label;
            entry.launcherLabel = command.label;
            entry.kind = PickerPresetKind::Naked;
            entry.classification = Configurator::Classification::Compatible;
            entry.integrated = false;
            if (!hasIntegratedLauncher && nakedDefaultLabel != nullptr &&
                !nakedDefaultLabel->empty() && *nakedDefaultLabel == command.label) {
                entry.effective = true;
                entry.effectiveSourceSet = true;
                entry.effectiveSource = PresetSource::DeviceGameDefault;
                entry.deviceGameDefault = true;
                nakedEffectiveAssigned = true;
            }
            presets.push_back(std::move(entry));
        }
        if (!hasIntegratedLauncher && !nakedEffectiveAssigned) {
            for (PickerPreset& entry : presets) {
                if (entry.kind == PickerPresetKind::Naked) {
                    entry.effective = true;
                    entry.effectiveSourceSet = true;
                    entry.effectiveSource = PresetSource::DeviceSystemDefault;
                    entry.deviceSystemDefault = true;
                    break;
                }
            }
        }
    }

    int presetSortRank(const PickerPreset& preset)
    {
        if (preset.effective)
            return 0;
        if (preset.userGameDefault)
            return 1;
        if (preset.deviceGameDefault)
            return 2;
        if (preset.userSystemDefault)
            return 3;
        if (preset.deviceSystemDefault)
            return 4;
        return 5;
    }

    void sortPresets(std::vector<PickerPreset>& presets)
    {
        std::stable_sort(presets.begin(), presets.end(),
                         [](const PickerPreset& left, const PickerPreset& right) {
                             return presetSortRank(left) < presetSortRank(right);
                         });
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
            case PickerPresetKind::AdHoc:
                return "ad-hoc";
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
            case PickerActionKind::rename:
                return "rename";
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
                               const DevicePresets& devices,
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

        PickerInputs inputs;
        if (!loadPickerInputs(store, system, gameKey, inputs, error))
            return false;

        const bool hasIntegratedLauncher {
            SystemCommands::findIntegratedCommand(commands, system, "") != nullptr};
        mHasIntegratedLauncher = hasIntegratedLauncher;
        std::set<std::string> usedUuids;
        appendStoredPresets(system, gameKey, commands, devices, inputs, mPresets, usedUuids);
        appendNakedPresets(system, gameKey, commands, devices, hasIntegratedLauncher, mPresets,
                           usedUuids);
        sortPresets(mPresets);
        return true;
    }

    bool Picker::classify(const std::vector<LaunchCommand>& commands,
                          const DevicePresets& devices,
                          const ProfilePresets::Store* store,
                          const Configurator::Client& client,
                          std::string& error)
    {
        error.clear();
        if (mSystem.empty() || mGameKey.empty()) {
            error = "the picker needs a system and a game key";
            return false;
        }

        const LaunchCommand* defaultIntegrated {
            SystemCommands::findIntegratedCommand(commands, mSystem, "")};
        mHasIntegratedLauncher = defaultIntegrated != nullptr;

        ResolvedPreset resolved;
        bool effectiveFound {false};
        if (mHasIntegratedLauncher) {
            Resolver resolver {client, devices, store};
            std::string resolveError;
            if (resolver.resolve(defaultIntegrated->command, mSystem, mGameKey, resolved,
                                 resolveError, &commands)) {
                effectiveFound = true;
            }
            else {
                const std::string noCompatible {"no compatible preset exists for system \"" +
                                                mSystem + "\""};
                if (resolveError != noCompatible) {
                    error = resolveError;
                    return false;
                }
            }
        }

        // Reuse classifications for identical launcher/option-set pairs in this open, including
        // the classification the resolver already obtained for the effective candidate.
        struct CachedClassification {
            Configurator::Classification classification {Configurator::Classification::Compatible};
            bool repairAvailable {false};
            std::string reason;
        };
        std::map<std::pair<std::string, std::string>, CachedClassification> classifications;
        if (effectiveFound && defaultIntegrated != nullptr) {
            const LaunchCommand* resolvedIntegrated {
                SystemCommands::findIntegratedCommand(commands, mSystem, resolved.launcherLabel)};
            if (resolvedIntegrated == nullptr)
                resolvedIntegrated = defaultIntegrated;
            classifications.emplace(
                std::make_pair(resolvedIntegrated->command, resolved.optionSetJson),
                CachedClassification {resolved.classification, false, std::string {}});
        }

        for (PickerPreset& entry : mPresets) {
            if (entry.kind == PickerPresetKind::Naked)
                continue;
            entry.classification = Configurator::Classification::Compatible;
            entry.repairAvailable = false;
            entry.classificationReason.clear();
            entry.effective = false;
            entry.effectiveSourceSet = false;
            entry.adHocEffective = false;
            const LaunchCommand* integrated {
                SystemCommands::findIntegratedCommand(commands, mSystem, entry.launcherLabel)};
            entry.integrated = integrated != nullptr;
            if (integrated != nullptr) {
                const auto key {std::make_pair(integrated->command, entry.optionSetJson)};
                const auto cached {classifications.find(key)};
                if (cached != classifications.end()) {
                    entry.classification = cached->second.classification;
                    entry.repairAvailable = cached->second.repairAvailable;
                    entry.classificationReason = cached->second.reason;
                }
                else {
                    std::string classifyError;
                    if (!classifyPreset(client, integrated->command, mSystem, entry.optionSetJson,
                                        entry.classification, entry.repairAvailable,
                                        entry.classificationReason, classifyError)) {
                        error = classifyError;
                        return false;
                    }
                    classifications.emplace(key, CachedClassification {entry.classification,
                                                                       entry.repairAvailable,
                                                                       entry.classificationReason});
                }
            }
            if (effectiveFound && resolved.presetUuid == entry.uuid) {
                entry.effective = true;
                entry.effectiveSourceSet = true;
                entry.effectiveSource = resolved.source;
                entry.adHocEffective = resolved.isAdHoc;
            }
        }
        sortPresets(mPresets);
        return true;
    }

    bool Picker::validationRequests(const std::vector<LaunchCommand>& commands,
                                    const DevicePresets& devices,
                                    const ProfilePresets::Store* store,
                                    std::vector<PickerValidationRequest>& requests,
                                    std::string& error) const
    {
        error.clear();
        requests.clear();
        if (mSystem.empty() || mGameKey.empty()) {
            error = "the picker needs a system and a game key";
            return false;
        }
        std::set<ValidationKey> seen;
        const auto add = [&](const std::string& prefix, const std::string& presetJson) {
            if (seen.insert({prefix, presetJson}).second)
                requests.push_back(PickerValidationRequest {prefix, mSystem, presetJson});
        };
        const LaunchCommand* defaultIntegrated {
            SystemCommands::findIntegratedCommand(commands, mSystem, "")};
        if (defaultIntegrated != nullptr) {
            Configurator::Client unusedClient;
            Resolver resolver {unusedClient, devices, store};
            std::vector<ValidationKey> keys;
            if (!resolver.validationKeys(defaultIntegrated->command, mSystem, mGameKey, &commands,
                                         keys, error))
                return false;
            for (const ValidationKey& key : keys)
                add(key.first, key.second);
        }
        for (const PickerPreset& entry : mPresets) {
            if (entry.kind == PickerPresetKind::Naked)
                continue;
            const LaunchCommand* integrated {
                SystemCommands::findIntegratedCommand(commands, mSystem, entry.launcherLabel)};
            if (integrated != nullptr)
                add(integrated->command, entry.optionSetJson);
        }
        return true;
    }

    bool Picker::applyValidationResults(const std::vector<LaunchCommand>& commands,
                                        const DevicePresets& devices,
                                        const ProfilePresets::Store* store,
                                        const ValidationOutcomes& outcomes,
                                        std::string& error)
    {
        error.clear();
        if (mSystem.empty() || mGameKey.empty()) {
            error = "the picker needs a system and a game key";
            return false;
        }
        const LaunchCommand* defaultIntegrated {
            SystemCommands::findIntegratedCommand(commands, mSystem, "")};
        mHasIntegratedLauncher = defaultIntegrated != nullptr;

        ResolvedPreset resolved;
        bool effectiveFound {false};
        if (mHasIntegratedLauncher) {
            Configurator::Client unusedClient;
            Resolver resolver {unusedClient, devices, store};
            std::string resolveError;
            if (resolver.resolveWithOutcomes(defaultIntegrated->command, mSystem, mGameKey,
                                             outcomes, resolved, resolveError, &commands)) {
                effectiveFound = true;
            }
            else {
                const std::string noCompatible {"no compatible preset exists for system \"" +
                                                mSystem + "\""};
                if (resolveError != noCompatible) {
                    error = resolveError;
                    return false;
                }
            }
        }

        for (PickerPreset& entry : mPresets) {
            if (entry.kind == PickerPresetKind::Naked)
                continue;
            entry.classification = Configurator::Classification::Compatible;
            entry.repairAvailable = false;
            entry.classificationReason.clear();
            entry.effective = false;
            entry.effectiveSourceSet = false;
            entry.adHocEffective = false;
            const LaunchCommand* integrated {
                SystemCommands::findIntegratedCommand(commands, mSystem, entry.launcherLabel)};
            entry.integrated = integrated != nullptr;
            if (integrated != nullptr) {
                const auto found {
                    outcomes.find(ValidationKey {integrated->command, entry.optionSetJson})};
                if (found == outcomes.end()) {
                    error = "configurator validate failed: missing validation result";
                    return false;
                }
                if (!found->second.ok) {
                    error = found->second.error;
                    return false;
                }
                entry.classification = found->second.classification;
                entry.repairAvailable = found->second.repairAvailable;
                entry.classificationReason = found->second.reason;
            }
            if (effectiveFound && resolved.presetUuid == entry.uuid) {
                entry.effective = true;
                entry.effectiveSourceSet = true;
                entry.effectiveSource = resolved.source;
                entry.adHocEffective = resolved.isAdHoc;
            }
        }
        sortPresets(mPresets);
        return true;
    }

    bool Picker::load(const std::string& system,
                      const std::string& gameKey,
                      const std::vector<LaunchCommand>& commands,
                      const DevicePresets& devices,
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
        const std::string incompatibleReason {compatible ? std::string {} : _("INCOMPATIBLE")};
        const bool editablePreset {preset.kind == PickerPresetKind::User ||
                                   preset.kind == PickerPresetKind::AdHoc || preset.adHocDefault};
        const bool canRepair {!compatible && preset.repairAvailable && editablePreset};

        add(PickerActionKind::Launch, compatible, incompatibleReason);
        if (!launchOnly) {
            if (preset.integrated && preset.kind != PickerPresetKind::Naked)
                add(PickerActionKind::Configure, compatible || canRepair,
                    compatible || canRepair ? std::string {} : incompatibleReason);
            if (preset.kind == PickerPresetKind::User || preset.kind == PickerPresetKind::Device ||
                preset.kind == PickerPresetKind::AdHoc) {
                if (preset.userGameDefault)
                    add(PickerActionKind::UnsetGameDefault, true, "");
                else
                    add(PickerActionKind::SetGameDefault, compatible, incompatibleReason);
            }
            if (preset.kind == PickerPresetKind::User || preset.kind == PickerPresetKind::Device) {
                if (preset.userSystemDefault)
                    add(PickerActionKind::UnsetSystemDefault, true, "");
                else
                    add(PickerActionKind::SetSystemDefault, compatible, incompatibleReason);
            }
            if (preset.kind == PickerPresetKind::User) {
                add(PickerActionKind::rename, true, "");
                add(PickerActionKind::Delete, true, "");
            }
            else if (preset.kind == PickerPresetKind::Device)
                add(PickerActionKind::Delete, false, "");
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
                                const PickerPreset& preset,
                                std::string& error) const
    {
        error.clear();
        if (mGameKey.empty()) {
            error = "a game key is required";
            return false;
        }
        if (!validateDefaultTarget(preset, error))
            return false;
        return store.setUserGameDefault(
            mSystem, mGameKey,
            ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset,
                                             preset.uuid},
            error);
    }

    bool Picker::unsetGameDefault(ProfilePresets::Store& store, std::string& error) const
    {
        error.clear();
        if (mGameKey.empty()) {
            error = "a game key is required";
            return false;
        }
        return store.clearUserGameDefault(mSystem, mGameKey, error);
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

    bool Picker::renameUserPreset(ProfilePresets::Store& store,
                                  const PickerPreset& preset,
                                  const std::string& newName,
                                  std::string& error,
                                  bool* changed) const
    {
        error.clear();
        if (changed != nullptr)
            *changed = false;
        if (preset.kind != PickerPresetKind::User) {
            if (preset.kind == PickerPresetKind::Device)
                error = "device presets cannot be renamed";
            else if (preset.kind == PickerPresetKind::AdHoc)
                error = "ad-hoc presets cannot be renamed";
            else
                error = "command presets cannot be renamed";
            return false;
        }
        std::string name;
        if (!normalizePresetName(newName, name, error))
            return false;
        ProfilePresets::UserPreset existing;
        bool found {false};
        if (!store.getUserPreset(preset.uuid, existing, found, error))
            return false;
        if (!found) {
            error = "the user preset \"" + preset.uuid + "\" does not exist";
            return false;
        }
        std::string existingName;
        std::string existingNameError;
        if (!normalizePresetName(existing.name, existingName, existingNameError))
            existingName = existing.name;
        if (name == existingName)
            return true;
        std::string document;
        Configurator::Error documentError;
        if (!Configurator::renamePresetText(existing.optionSetJson, name, document,
                                            documentError)) {
            error = "cannot rename the preset document: " + documentError.describe();
            return false;
        }
        ProfilePresets::UserPreset updated {existing};
        updated.name = name;
        updated.optionSetJson = std::move(document);
        if (!store.updateUserPreset(updated, existing, error))
            return false;
        if (changed != nullptr)
            *changed = true;
        return true;
    }

    bool Picker::deleteUserPreset(ProfilePresets::Store& store,
                                  const PickerPreset& preset,
                                  std::string& error) const
    {
        error.clear();
        if (preset.kind == PickerPresetKind::User)
            return store.deleteUserPreset(preset.uuid, error);
        if (preset.kind == PickerPresetKind::Device)
            error = "device presets cannot be deleted";
        else if (preset.kind == PickerPresetKind::AdHoc)
            error = "ad-hoc presets cannot be deleted";
        else
            error = "command presets cannot be deleted";
        return false;
    }
} // namespace LaunchPresets
