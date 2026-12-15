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

        // 1. User game default (preset UUID or ad-hoc configuration).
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
                        ProfilePresets::UserPreset sourcePreset;
                        bool foundSource {false};
                        if (mUserStore->getUserPreset(adHoc.sourcePresetUuid, sourcePreset,
                                                      foundSource, error)) {
                            if (foundSource) {
                                candidate.name = sourcePreset.name;
                                candidate.launcherLabel = sourcePreset.launcherLabel;
                            }
                        }
                        else {
                            error = "cannot read the source user preset: " + error;
                            return false;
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
                    ProfilePresets::UserPreset preset;
                    bool foundPreset {false};
                    if (!mUserStore->getUserPreset(gameDefault.presetUuid, preset, foundPreset,
                                                   error)) {
                        error = "cannot read the user preset: " + error;
                        return false;
                    }
                    if (foundPreset) {
                        candidate.uuid = preset.uuid;
                        candidate.name = preset.name;
                        candidate.launcherLabel = preset.launcherLabel;
                        candidate.optionSetJson = preset.optionSetJson;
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
                ProfilePresets::UserPreset preset;
                bool foundPreset {false};
                if (!mUserStore->getUserPreset(presetUuid, preset, foundPreset, error)) {
                    error = "cannot read the user preset: " + error;
                    return false;
                }
                if (foundPreset) {
                    Candidate candidate;
                    candidate.source = PresetSource::UserSystemDefault;
                    candidate.uuid = preset.uuid;
                    candidate.name = preset.name;
                    candidate.launcherLabel = preset.launcherLabel;
                    candidate.optionSetJson = preset.optionSetJson;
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
