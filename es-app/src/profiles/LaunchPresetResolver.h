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

#include <string>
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

    private:
        const Configurator::Client& mClient;
        const DevicePresets& mDevices;
        const ProfilePresets::Store* mUserStore;
    };
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_LAUNCH_PRESET_RESOLVER_H
