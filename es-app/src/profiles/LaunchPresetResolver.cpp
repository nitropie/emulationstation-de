//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetResolver.cpp
//

#include "profiles/LaunchPresetResolver.h"

#include "profiles/ProfilePresetStore.h"

namespace
{
    struct Candidate {
        LaunchPresets::PresetSource source {LaunchPresets::PresetSource::DeviceSystemDefault};
        bool isAdHoc {false};
        std::string uuid;
        std::string name;
        std::string launcherLabel;
        std::string optionSetJson;
    };
} // namespace

namespace LaunchPresets
{
    const char* presetSourceName(const PresetSource source)
    {
        switch (source) {
            case PresetSource::UserGameDefault:
                return "user-game";
            case PresetSource::DeviceGameDefault:
                return "device-game";
            case PresetSource::UserSystemDefault:
                return "user-system";
            case PresetSource::DeviceSystemDefault:
                return "device-system";
        }
        return "unknown";
    }

    Resolver::Resolver(const Configurator::Client& client,
                       const DevicePresetReader& devices,
                       const ProfilePresets::Store* userStore)
        : mClient {client}
        , mDevices {devices}
        , mUserStore {userStore}
    {
    }

    bool Resolver::classify(const std::string& launcherPrefix,
                            const std::string& system,
                            const std::string& optionSetJson,
                            Configurator::Classification& classification,
                            std::string& error) const
    {
        Configurator::ValidationResult validation;
        Configurator::Error clientError;
        if (!mClient.validate(launcherPrefix, system, optionSetJson, validation, clientError)) {
            error = "configurator validate failed: " + clientError.describe();
            return false;
        }
        classification = validation.status;
        return true;
    }

    bool Resolver::resolve(const std::string& launcherPrefix,
                           const std::string& system,
                           const std::string& gameKey,
                           ResolvedPreset& resolved,
                           std::string& error) const
    {
        error.clear();

        const auto tryCandidate = [&](const Candidate& candidate,
                                      Configurator::Classification& classification,
                                      bool& selected) -> bool {
            if (!classify(launcherPrefix, system, candidate.optionSetJson, classification,
                          error))
                return false;
            selected = classification != Configurator::Classification::Incompatible;
            if (!selected)
                return true;
            resolved.source = candidate.source;
            resolved.isAdHoc = candidate.isAdHoc;
            resolved.presetUuid = candidate.uuid;
            resolved.name = candidate.name;
            resolved.launcherLabel = candidate.launcherLabel;
            resolved.optionSetJson = candidate.optionSetJson;
            resolved.classification = classification;
            return true;
        };

        // Resolves a preset UUID against the profile's user presets first and then the device
        // presets for this system. A UUID found in neither is a dangling default and is skipped
        // by the calling level so resolution falls through to the next precedence level.
        const auto lookupUuid = [this, &system, &error](const std::string& uuid,
                                                        std::string& name,
                                                        std::string& launcherLabel,
                                                        std::string& optionSetJson,
                                                        bool& found) -> bool {
            found = false;
            if (mUserStore != nullptr) {
                ProfilePresets::UserPreset preset;
                if (!mUserStore->getUserPreset(uuid, preset, found, error)) {
                    error = "cannot read the user preset: " + error;
                    return false;
                }
                if (found) {
                    name = preset.name;
                    launcherLabel = preset.launcherLabel;
                    optionSetJson = preset.optionSetJson;
                    return true;
                }
            }
            if (const DevicePreset* devicePreset {mDevices.findPreset(system, uuid)}) {
                found = true;
                name = devicePreset->name;
                launcherLabel = devicePreset->label;
                optionSetJson = devicePreset->optionSetJson;
            }
            return true;
        };

        // 1. User game default (preset UUID or ad-hoc configuration). The UUID may name a user
        //    preset or a device preset.
        if (mUserStore != nullptr) {
            ProfilePresets::UserGameDefault gameDefault;
            bool foundGameDefault {false};
            if (!mUserStore->getUserGameDefault(system, gameKey, gameDefault, foundGameDefault,
                                                error)) {
                error = "cannot read the user game default: " + error;
                return false;
            }
            if (foundGameDefault) {
                Candidate candidate;
                candidate.source = PresetSource::UserGameDefault;
                if (gameDefault.kind == ProfilePresets::UserGameDefaultKind::AdHoc) {
                    ProfilePresets::AdHocConfiguration adHoc;
                    bool foundAdHoc {false};
                    if (!mUserStore->getAdHocConfiguration(system, gameKey, adHoc, foundAdHoc,
                                                           error)) {
                        error = "cannot read the ad-hoc configuration: " + error;
                        return false;
                    }
                    if (foundAdHoc) {
                        candidate.isAdHoc = true;
                        candidate.uuid = adHoc.sourcePresetUuid;
                        candidate.optionSetJson = adHoc.optionSetJson;
                        std::string sourceName;
                        std::string sourceLauncher;
                        std::string sourceOptionSet;
                        bool foundSource {false};
                        if (!lookupUuid(adHoc.sourcePresetUuid, sourceName, sourceLauncher,
                                        sourceOptionSet, foundSource))
                            return false;
                        if (foundSource) {
                            candidate.name = sourceName;
                            candidate.launcherLabel = sourceLauncher;
                        }
                        else {
                            // The source preset was removed; the ad-hoc configuration stays
                            // usable if it validates.
                            candidate.name = adHoc.sourcePresetUuid;
                        }
                        Configurator::Classification classification;
                        bool selected {false};
                        if (!tryCandidate(candidate, classification, selected))
                            return false;
                        if (selected)
                            return true;
                    }
                }
                else {
                    candidate.uuid = gameDefault.presetUuid;
                    std::string presetName;
                    std::string presetLauncher;
                    std::string presetOptionSet;
                    bool foundPreset {false};
                    if (!lookupUuid(gameDefault.presetUuid, presetName, presetLauncher,
                                    presetOptionSet, foundPreset))
                        return false;
                    if (foundPreset) {
                        candidate.name = presetName;
                        candidate.launcherLabel = presetLauncher;
                        candidate.optionSetJson = presetOptionSet;
                        Configurator::Classification classification;
                        bool selected {false};
                        if (!tryCandidate(candidate, classification, selected))
                            return false;
                        if (selected)
                            return true;
                    }
                }
            }
        }

        // 2. Device game default from launch_defaults.json, with legacy aliases.
        if (const DevicePreset* deviceGame {mDevices.resolveLaunchDefault(system, gameKey)}) {
            Candidate candidate;
            candidate.source = PresetSource::DeviceGameDefault;
            candidate.uuid = deviceGame->uuid;
            candidate.name = deviceGame->name;
            candidate.launcherLabel = deviceGame->label;
            candidate.optionSetJson = deviceGame->optionSetJson;
            Configurator::Classification classification;
            bool selected {false};
            if (!tryCandidate(candidate, classification, selected))
                return false;
            if (selected)
                return true;
        }

        // 3. User system default.
        if (mUserStore != nullptr) {
            std::string presetUuid;
            bool foundSystemDefault {false};
            if (!mUserStore->getUserSystemDefault(system, presetUuid, foundSystemDefault,
                                                  error)) {
                error = "cannot read the user system default: " + error;
                return false;
            }
            if (foundSystemDefault) {
                std::string presetName;
                std::string presetLauncher;
                std::string presetOptionSet;
                bool foundPreset {false};
                if (!lookupUuid(presetUuid, presetName, presetLauncher, presetOptionSet,
                                foundPreset))
                    return false;
                if (foundPreset) {
                    Candidate candidate;
                    candidate.source = PresetSource::UserSystemDefault;
                    candidate.uuid = presetUuid;
                    candidate.name = presetName;
                    candidate.launcherLabel = presetLauncher;
                    candidate.optionSetJson = presetOptionSet;
                    Configurator::Classification classification;
                    bool selected {false};
                    if (!tryCandidate(candidate, classification, selected))
                        return false;
                    if (selected)
                        return true;
                }
            }
        }

        // 4. Device system default. If the declared default itself is incompatible, try the
        //    remaining device presets so resolution still ends in a usable preset.
        const DeviceSystem* deviceSystem {mDevices.findSystem(system)};
        if (deviceSystem != nullptr) {
            const DevicePreset* defaultPreset {mDevices.findSystemDefault(system)};
            if (defaultPreset != nullptr) {
                Candidate candidate;
                candidate.source = PresetSource::DeviceSystemDefault;
                candidate.uuid = defaultPreset->uuid;
                candidate.name = defaultPreset->name;
                candidate.launcherLabel = defaultPreset->label;
                candidate.optionSetJson = defaultPreset->optionSetJson;
                Configurator::Classification classification;
                bool selected {false};
                if (!tryCandidate(candidate, classification, selected))
                    return false;
                if (selected)
                    return true;
            }
            for (const DevicePreset& preset : deviceSystem->presets) {
                if (defaultPreset != nullptr && preset.uuid == defaultPreset->uuid)
                    continue;
                Candidate candidate;
                candidate.source = PresetSource::DeviceSystemDefault;
                candidate.uuid = preset.uuid;
                candidate.name = preset.name;
                candidate.launcherLabel = preset.label;
                candidate.optionSetJson = preset.optionSetJson;
                Configurator::Classification classification;
                bool selected {false};
                if (!tryCandidate(candidate, classification, selected))
                    return false;
                if (selected)
                    return true;
            }
        }

        error = "no compatible preset exists for system \"" + system + "\"";
        return false;
    }
} // namespace LaunchPresets
