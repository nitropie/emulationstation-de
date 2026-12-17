//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetResolver.cpp
//
//  Effective launch-preset precedence resolution and configurator classification.
//

#include "profiles/LaunchPresetResolver.h"

#include "profiles/ProfilePresetStore.h"

#include <map>
#include <utility>
#include <vector>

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

    struct PresetLookup {
        bool found {false};
        std::string name;
        std::string launcherLabel;
        std::string optionSetJson;
    };

    // Resolves a preset UUID against the profile's user presets first and then the device
    // presets for this system. A user preset of another system is rejected, and a UUID found in
    // neither store is a dangling default that the calling level skips.
    bool lookupUuid(const ProfilePresets::Store* store,
                    const LaunchPresets::DevicePresetReader& devices,
                    const std::string& system,
                    const std::string& uuid,
                    PresetLookup& lookup,
                    std::string& error)
    {
        lookup = PresetLookup {};
        if (store != nullptr) {
            ProfilePresets::UserPreset preset;
            bool found {false};
            if (!store->getUserPreset(uuid, preset, found, error)) {
                error = "cannot read the user preset: " + error;
                return false;
            }
            if (found && preset.system == system) {
                lookup.found = true;
                lookup.name = preset.name;
                lookup.launcherLabel = preset.launcherLabel;
                lookup.optionSetJson = preset.optionSetJson;
                return true;
            }
        }
        if (const LaunchPresets::DevicePreset* devicePreset {devices.findPreset(system, uuid)}) {
            lookup.found = true;
            lookup.name = devicePreset->name;
            lookup.launcherLabel = devicePreset->label;
            lookup.optionSetJson = devicePreset->optionSetJson;
        }
        return true;
    }

    bool appendUserGameDefaultCandidates(const ProfilePresets::Store* store,
                                         const LaunchPresets::DevicePresetReader& devices,
                                         const std::string& system,
                                         const std::string& gameKey,
                                         std::vector<Candidate>& candidates,
                                         std::string& error)
    {
        if (store == nullptr)
            return true;
        ProfilePresets::UserGameDefault gameDefault;
        bool foundGameDefault {false};
        if (!store->getUserGameDefault(system, gameKey, gameDefault, foundGameDefault, error)) {
            error = "cannot read the user game default: " + error;
            return false;
        }
        if (!foundGameDefault)
            return true;
        if (gameDefault.kind == ProfilePresets::UserGameDefaultKind::adHoc) {
            ProfilePresets::AdHocConfiguration adHoc;
            bool foundAdHoc {false};
            if (!store->getAdHocConfiguration(system, gameKey, adHoc, foundAdHoc, error)) {
                error = "cannot read the ad-hoc configuration: " + error;
                return false;
            }
            if (!foundAdHoc)
                return true;
            PresetLookup source;
            if (!lookupUuid(store, devices, system, adHoc.sourcePresetUuid, source, error))
                return false;
            Candidate candidate;
            candidate.source = LaunchPresets::PresetSource::UserGameDefault;
            candidate.isAdHoc = true;
            candidate.uuid = adHoc.sourcePresetUuid;
            candidate.name = source.found ? source.name : adHoc.sourcePresetUuid;
            candidate.launcherLabel = source.found ? source.launcherLabel : "";
            candidate.optionSetJson = adHoc.optionSetJson;
            candidates.push_back(std::move(candidate));
            return true;
        }
        PresetLookup lookup;
        if (!lookupUuid(store, devices, system, gameDefault.presetUuid, lookup, error))
            return false;
        if (lookup.found) {
            Candidate candidate;
            candidate.source = LaunchPresets::PresetSource::UserGameDefault;
            candidate.uuid = gameDefault.presetUuid;
            candidate.name = lookup.name;
            candidate.launcherLabel = lookup.launcherLabel;
            candidate.optionSetJson = lookup.optionSetJson;
            candidates.push_back(std::move(candidate));
        }
        return true;
    }

    void appendDeviceGameDefaultCandidate(const LaunchPresets::DevicePresetReader& devices,
                                          const std::string& system,
                                          const std::string& gameKey,
                                          std::vector<Candidate>& candidates)
    {
        if (const LaunchPresets::DevicePreset* deviceGame {
                devices.resolveLaunchDefault(system, gameKey)}) {
            Candidate candidate;
            candidate.source = LaunchPresets::PresetSource::DeviceGameDefault;
            candidate.uuid = deviceGame->uuid;
            candidate.name = deviceGame->name;
            candidate.launcherLabel = deviceGame->label;
            candidate.optionSetJson = deviceGame->optionSetJson;
            candidates.push_back(std::move(candidate));
        }
    }

    bool appendUserSystemDefaultCandidate(const ProfilePresets::Store* store,
                                          const LaunchPresets::DevicePresetReader& devices,
                                          const std::string& system,
                                          std::vector<Candidate>& candidates,
                                          std::string& error)
    {
        if (store == nullptr)
            return true;
        std::string presetUuid;
        bool foundSystemDefault {false};
        if (!store->getUserSystemDefault(system, presetUuid, foundSystemDefault, error)) {
            error = "cannot read the user system default: " + error;
            return false;
        }
        if (!foundSystemDefault)
            return true;
        PresetLookup lookup;
        if (!lookupUuid(store, devices, system, presetUuid, lookup, error))
            return false;
        if (lookup.found) {
            Candidate candidate;
            candidate.source = LaunchPresets::PresetSource::UserSystemDefault;
            candidate.uuid = presetUuid;
            candidate.name = lookup.name;
            candidate.launcherLabel = lookup.launcherLabel;
            candidate.optionSetJson = lookup.optionSetJson;
            candidates.push_back(std::move(candidate));
        }
        return true;
    }

    void appendDeviceSystemCandidates(const LaunchPresets::DevicePresetReader& devices,
                                      const std::string& system,
                                      std::vector<Candidate>& candidates)
    {
        const LaunchPresets::DeviceSystem* deviceSystem {devices.findSystem(system)};
        if (deviceSystem == nullptr)
            return;
        const LaunchPresets::DevicePreset* defaultPreset {devices.findSystemDefault(system)};
        const auto appendDevice = [&candidates](const LaunchPresets::DevicePreset& preset) {
            Candidate candidate;
            candidate.source = LaunchPresets::PresetSource::DeviceSystemDefault;
            candidate.uuid = preset.uuid;
            candidate.name = preset.name;
            candidate.launcherLabel = preset.label;
            candidate.optionSetJson = preset.optionSetJson;
            candidates.push_back(std::move(candidate));
        };
        if (defaultPreset != nullptr)
            appendDevice(*defaultPreset);
        for (const LaunchPresets::DevicePreset& preset : deviceSystem->presets) {
            if (defaultPreset != nullptr && preset.uuid == defaultPreset->uuid)
                continue;
            appendDevice(preset);
        }
    }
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
        error.clear();
        Configurator::ValidationResult validation;
        Configurator::Error clientError;
        if (!mClient.validate(launcherPrefix, system, optionSetJson, validation, clientError)) {
            if (clientError.kind == Configurator::ErrorKind::ConfigError) {
                classification = Configurator::Classification::Incompatible;
                error.clear();
                return true;
            }
            error = "configurator validate failed: " + clientError.describe();
            return false;
        }
        classification = validation.status;
        error.clear();
        return true;
    }

    bool Resolver::resolve(const std::string& launcherPrefix,
                           const std::string& system,
                           const std::string& gameKey,
                           ResolvedPreset& resolved,
                           std::string& error,
                           const std::vector<LaunchCommand>* commands) const
    {
        error.clear();
        if (system.empty() || gameKey.empty()) {
            error = "resolve needs a system and a game key";
            return false;
        }

        std::vector<Candidate> candidates;
        if (!appendUserGameDefaultCandidates(mUserStore, mDevices, system, gameKey, candidates,
                                             error))
            return false;
        appendDeviceGameDefaultCandidate(mDevices, system, gameKey, candidates);
        if (!appendUserSystemDefaultCandidate(mUserStore, mDevices, system, candidates, error))
            return false;
        appendDeviceSystemCandidates(mDevices, system, candidates);

        const auto launcherPrefixFor = [&system, launcherPrefix,
                                        commands](const std::string& launcherLabel) {
            if (commands != nullptr && !commands->empty()) {
                if (const LaunchCommand* command {
                        SystemCommands::findIntegratedCommand(*commands, system, launcherLabel)})
                    return command->command;
            }
            return launcherPrefix;
        };

        // Reuses the classification when the same launcher/option-set pair appears at more than
        // one precedence level or among the fallback device presets.
        std::map<std::pair<std::string, std::string>, Configurator::Classification> classifications;
        const auto tryCandidate = [&](const Candidate& candidate, bool& selected) -> bool {
            selected = false;
            const std::string prefix {launcherPrefixFor(candidate.launcherLabel)};
            const auto key {std::make_pair(prefix, candidate.optionSetJson)};
            Configurator::Classification classification {Configurator::Classification::Compatible};
            const auto cached {classifications.find(key)};
            if (cached != classifications.end()) {
                classification = cached->second;
            }
            else {
                if (!classify(prefix, system, candidate.optionSetJson, classification, error))
                    return false;
                classifications.emplace(key, classification);
            }
            if (classification == Configurator::Classification::Incompatible)
                return true;
            selected = true;
            resolved.source = candidate.source;
            resolved.isAdHoc = candidate.isAdHoc;
            resolved.presetUuid = candidate.uuid;
            resolved.name = candidate.name;
            resolved.launcherLabel = candidate.launcherLabel;
            resolved.optionSetJson = candidate.optionSetJson;
            resolved.classification = classification;
            return true;
        };

        for (const Candidate& candidate : candidates) {
            bool selected {false};
            if (!tryCandidate(candidate, selected))
                return false;
            if (selected)
                return true;
        }

        error = "no compatible preset exists for system \"" + system + "\"";
        return false;
    }
} // namespace LaunchPresets
