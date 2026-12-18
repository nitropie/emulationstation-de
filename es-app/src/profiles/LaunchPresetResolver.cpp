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
#include <set>
#include <utility>
#include <vector>

namespace
{
    using Candidate = LaunchPresets::ResolutionCandidate;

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
                    const LaunchPresets::DevicePresets& devices,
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
        if (const Configurator::Preset* devicePreset {devices.findPreset(system, uuid)}) {
            lookup.found = true;
            lookup.name = devicePreset->name;
            lookup.launcherLabel.clear();
            lookup.optionSetJson = Configurator::serializePreset(*devicePreset);
        }
        return true;
    }

    bool appendUserGameDefaultCandidates(const ProfilePresets::Store* store,
                                         const LaunchPresets::DevicePresets& devices,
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

    void appendDeviceGameDefaultCandidate(const LaunchPresets::DevicePresets& devices,
                                          const std::string& system,
                                          const std::string& gameKey,
                                          std::vector<Candidate>& candidates)
    {
        if (const Configurator::Preset* deviceGame {
                devices.resolveLaunchDefault(system, gameKey)}) {
            Candidate candidate;
            candidate.source = LaunchPresets::PresetSource::DeviceGameDefault;
            candidate.uuid = deviceGame->uuid;
            candidate.name = deviceGame->name;
            candidate.launcherLabel.clear();
            candidate.optionSetJson = Configurator::serializePreset(*deviceGame);
            candidates.push_back(std::move(candidate));
        }
    }

    bool appendUserSystemDefaultCandidate(const ProfilePresets::Store* store,
                                          const LaunchPresets::DevicePresets& devices,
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

    void appendDeviceSystemCandidates(const LaunchPresets::DevicePresets& devices,
                                      const std::string& system,
                                      std::vector<Candidate>& candidates)
    {
        const Configurator::PresetsDocument* deviceSystem {devices.findSystem(system)};
        if (deviceSystem == nullptr)
            return;
        const Configurator::Preset* defaultPreset {devices.findSystemDefault(system)};
        const auto appendDevice = [&candidates](const Configurator::Preset& preset) {
            Candidate candidate;
            candidate.source = LaunchPresets::PresetSource::DeviceSystemDefault;
            candidate.uuid = preset.uuid;
            candidate.name = preset.name;
            candidate.launcherLabel.clear();
            candidate.optionSetJson = Configurator::serializePreset(preset);
            candidates.push_back(std::move(candidate));
        };
        if (defaultPreset != nullptr)
            appendDevice(*defaultPreset);
        for (const Configurator::Preset& preset : deviceSystem->presets) {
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

    ValidationOutcome interpretValidationResult(const Configurator::ValidationResult* validation,
                                                const Configurator::Error& error)
    {
        ValidationOutcome outcome;
        if (validation == nullptr) {
            if (error.kind == Configurator::ErrorKind::ConfigError) {
                outcome.ok = true;
                outcome.classification = Configurator::Classification::Incompatible;
                outcome.repairAvailable = false;
                outcome.reason = error.message.empty() ? error.describe() : error.message;
                return outcome;
            }
            outcome.ok = false;
            outcome.error = "configurator validate failed: " + error.describe();
            return outcome;
        }
        outcome.ok = true;
        outcome.classification = validation->status;
        outcome.repairAvailable = Configurator::validationCanRepair(*validation);
        if (outcome.classification == Configurator::Classification::Incompatible) {
            for (const Configurator::Problem& problem : validation->problems) {
                if (problem.rule.has_value() && !problem.rule->empty()) {
                    outcome.reason = *problem.rule;
                    break;
                }
                if (outcome.reason.empty())
                    outcome.reason = Configurator::problemKindName(problem.kind);
            }
        }
        return outcome;
    }

    Resolver::Resolver(const Configurator::Client& client,
                       const DevicePresets& devices,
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
        const bool validated {
            mClient.validate(launcherPrefix, system, optionSetJson, validation, clientError)};
        const ValidationOutcome outcome {
            interpretValidationResult(validated ? &validation : nullptr, clientError)};
        if (!outcome.ok) {
            error = outcome.error;
            return false;
        }
        classification = outcome.classification;
        return true;
    }

    bool Resolver::collectCandidates(const std::string& system,
                                     const std::string& gameKey,
                                     std::vector<ResolutionCandidate>& candidates,
                                     std::string& error) const
    {
        candidates.clear();
        if (system.empty() || gameKey.empty()) {
            error = "resolve needs a system and a game key";
            return false;
        }
        if (!appendUserGameDefaultCandidates(mUserStore, mDevices, system, gameKey, candidates,
                                             error))
            return false;
        appendDeviceGameDefaultCandidate(mDevices, system, gameKey, candidates);
        if (!appendUserSystemDefaultCandidate(mUserStore, mDevices, system, candidates, error))
            return false;
        appendDeviceSystemCandidates(mDevices, system, candidates);
        return true;
    }

    bool Resolver::validationKeys(const std::string& launcherPrefix,
                                  const std::string& system,
                                  const std::string& gameKey,
                                  const std::vector<LaunchCommand>* commands,
                                  std::vector<ValidationKey>& keys,
                                  std::string& error) const
    {
        error.clear();
        keys.clear();
        std::vector<ResolutionCandidate> candidates;
        if (!collectCandidates(system, gameKey, candidates, error))
            return false;
        std::set<ValidationKey> seen;
        for (const ResolutionCandidate& candidate : candidates) {
            ValidationKey key {launcherPrefix, candidate.optionSetJson};
            if (!candidate.launcherLabel.empty() && commands != nullptr && !commands->empty()) {
                if (const LaunchCommand* command {SystemCommands::findIntegratedCommand(
                        *commands, system, candidate.launcherLabel)})
                    key.first = command->command;
            }
            if (seen.insert(key).second)
                keys.push_back(std::move(key));
        }
        return true;
    }

    bool Resolver::resolveWithOutcomes(const std::string& launcherPrefix,
                                       const std::string& system,
                                       const std::string& gameKey,
                                       const ValidationOutcomes& outcomes,
                                       ResolvedPreset& resolved,
                                       std::string& error,
                                       const std::vector<LaunchCommand>* commands) const
    {
        error.clear();
        std::vector<ResolutionCandidate> candidates;
        if (!collectCandidates(system, gameKey, candidates, error))
            return false;
        for (const ResolutionCandidate& candidate : candidates) {
            std::string prefix {launcherPrefix};
            if (!candidate.launcherLabel.empty() && commands != nullptr && !commands->empty()) {
                if (const LaunchCommand* command {SystemCommands::findIntegratedCommand(
                        *commands, system, candidate.launcherLabel)})
                    prefix = command->command;
            }
            const ValidationKey key {prefix, candidate.optionSetJson};
            const auto found {outcomes.find(key)};
            if (found == outcomes.end()) {
                error = "configurator validate failed: missing validation result";
                return false;
            }
            if (!found->second.ok) {
                error = found->second.error;
                return false;
            }
            if (found->second.classification == Configurator::Classification::Incompatible)
                continue;
            resolved.source = candidate.source;
            resolved.isAdHoc = candidate.isAdHoc;
            resolved.presetUuid = candidate.uuid;
            resolved.name = candidate.name;
            resolved.launcherLabel = candidate.launcherLabel;
            resolved.optionSetJson = candidate.optionSetJson;
            resolved.classification = found->second.classification;
            return true;
        }
        error = "no compatible preset exists for system \"" + system + "\"";
        return false;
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
            if (!launcherLabel.empty() && commands != nullptr && !commands->empty()) {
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
