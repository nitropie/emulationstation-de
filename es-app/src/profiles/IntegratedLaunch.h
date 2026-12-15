//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  IntegratedLaunch.h
//
//  Helpers for launching an integrated launcher: the per-launch option-set file in the
//  profile's runtime directory, the command assembled from the opaque launcher prefix, and the
//  profile-store mutations of the ad-hoc success rule.
//

#ifndef ES_APP_PROFILES_INTEGRATED_LAUNCH_H
#define ES_APP_PROFILES_INTEGRATED_LAUNCH_H

#include <string>

namespace ProfilePresets
{
    class Store;
}

namespace LaunchPresets
{
    class PerLaunchOptionSetFile
    {
    public:
        PerLaunchOptionSetFile() = default;
        ~PerLaunchOptionSetFile();
        PerLaunchOptionSetFile(const PerLaunchOptionSetFile&) = delete;
        PerLaunchOptionSetFile& operator=(const PerLaunchOptionSetFile&) = delete;

        // Writes the option set verbatim to a unique 0600 file in the profile's runtime
        // directory (XDG_RUNTIME_DIR, falling back to the app data runtime directory).
        bool write(const std::string& optionSetJson, std::string& error);
        void remove();
        const std::string& path() const { return mPath; }

    private:
        std::string mPath;
    };

    std::string runtimeDirectory();
    std::string buildIntegratedRunCommand(const std::string& launcherPrefix,
                                          const std::string& system,
                                          const std::string& configPath,
                                          const std::string& romPath);

    // Exit status 0 of an ad-hoc launch persists the ad-hoc configuration and makes it the
    // game default.
    bool persistAdHocDefault(ProfilePresets::Store* store,
                             const std::string& system,
                             const std::string& gameKey,
                             const std::string& optionSetJson,
                             const std::string& sourcePresetUuid,
                             std::string& error);

    // Reset of a failed stored ad-hoc launch discards the configuration and its game default.
    bool discardAdHocDefault(ProfilePresets::Store* store,
                             const std::string& system,
                             const std::string& gameKey,
                             std::string& error);

    // True when the profile store has an ad-hoc game default and a stored ad-hoc configuration
    // for the game.
    bool hasStoredAdHocDefault(const ProfilePresets::Store* store,
                               const std::string& system,
                               const std::string& gameKey);

    // True when the effective preset for the game is its ad-hoc configuration: the profile
    // store has the ad-hoc default and configuration and the configurator validates it, so
    // preset resolution selects it instead of falling through to a lower level.
    bool isAdHocConfigurationEffective(const ProfilePresets::Store* store,
                                       const std::string& launcherPrefix,
                                       const std::string& system,
                                       const std::string& gameKey);

    // The gamelist display name for a game. The stored metadata name is never changed; when the
    // effective preset is the ad-hoc configuration, an asterisk follows the displayed name.
    std::string gamelistDisplayName(const std::string& name, bool adHocEffective);
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_INTEGRATED_LAUNCH_H
