//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetResolver.h
//
//  Resolves the effective launch preset for one game using the agreed precedence:
//  user game default > device game default (launch_defaults.json via preset aliases) > user
//  system default > device system default. Each candidate is classified through the
//  configurator's validate command; an incompatible candidate is skipped so resolution falls
//  through to the next level.
//

#ifndef ES_APP_PROFILES_LAUNCH_PRESET_RESOLVER_H
#define ES_APP_PROFILES_LAUNCH_PRESET_RESOLVER_H

#include "SystemCommand.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ProfilePresets
{
    class Store;
}

namespace LaunchPresets
{
    enum class PresetSource {
        UserGameDefault,
        DeviceGameDefault,
        UserSystemDefault,
        DeviceSystemDefault
    };

    const char* presetSourceName(PresetSource source);

    struct ValidationOutcome {
        bool ok {true};
        Configurator::Classification classification {Configurator::Classification::Compatible};
        // An incompatible preset is repairable unless validate reported a non-fixable problem
        // such as schema-too-new.
        bool repairAvailable {false};
        std::string reason;
        std::string error;
    };

    // Keyed by (launcher prefix, preset JSON), matching one validate invocation.
    using ValidationKey = std::pair<std::string, std::string>;
    using ValidationOutcomes = std::map<ValidationKey, ValidationOutcome>;

    // Interprets one validate result with the protocol error rules: exit-78 ConfigError is an
    // incompatible preset with its message as the reason; any other failure is fatal.
    ValidationOutcome interpretValidationResult(const Configurator::ValidationResult* validation,
                                                const Configurator::Error& error);

    struct ResolutionCandidate {
        PresetSource source {PresetSource::DeviceSystemDefault};
        bool isAdHoc {false};
        std::string uuid;
        std::string name;
        std::string launcherLabel;
        std::string optionSetJson;
    };

    struct ResolvedPreset {
        PresetSource source {PresetSource::DeviceSystemDefault};
        bool isAdHoc {false};
        // The selected preset's UUID; for an ad-hoc configuration, the copied-from preset UUID.
        std::string presetUuid;
        std::string name;
        std::string launcherLabel;
        std::string optionSetJson;
        Configurator::Classification classification {Configurator::Classification::Compatible};
    };

    class Resolver
    {
    public:
        Resolver(const Configurator::Client& client,
                 const DevicePresets& devices,
                 const ProfilePresets::Store* userStore = nullptr);

        // Classifies one preset option set through validate.
        bool classify(const std::string& launcherPrefix,
                      const std::string& system,
                      const std::string& optionSetJson,
                      Configurator::Classification& classification,
                      std::string& error) const;

        // Resolves the effective preset for the game. When `commands` is provided, each
        // candidate is validated with the launcher prefix resolved from its launcherLabel on a
        // multi-launcher system (falling back to `launcherPrefix` when no entry matches).
        bool resolve(const std::string& launcherPrefix,
                     const std::string& system,
                     const std::string& gameKey,
                     ResolvedPreset& resolved,
                     std::string& error,
                     const std::vector<LaunchCommand>* commands = nullptr) const;

        // Async-planning seam: collects the unique validate keys needed to resolve the game,
        // and resolves from results delivered by the runner without calling the client.
        bool validationKeys(const std::string& launcherPrefix,
                            const std::string& system,
                            const std::string& gameKey,
                            const std::vector<LaunchCommand>* commands,
                            std::vector<ValidationKey>& keys,
                            std::string& error) const;
        bool resolveWithOutcomes(const std::string& launcherPrefix,
                                 const std::string& system,
                                 const std::string& gameKey,
                                 const ValidationOutcomes& outcomes,
                                 ResolvedPreset& resolved,
                                 std::string& error,
                                 const std::vector<LaunchCommand>* commands = nullptr) const;

    private:
        bool collectCandidates(const std::string& system,
                               const std::string& gameKey,
                               std::vector<ResolutionCandidate>& candidates,
                               std::string& error) const;

        const Configurator::Client& mClient;
        const DevicePresets& mDevices;
        const ProfilePresets::Store* mUserStore;
    };
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_LAUNCH_PRESET_RESOLVER_H
