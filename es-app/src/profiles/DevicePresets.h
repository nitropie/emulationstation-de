//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DevicePresets.h
//
//  Device presets and their system default loaded from the nitropod `presets --system`
//  protocol document, plus the unchanged legacy launch_defaults.json per-game label overrides.
//  Device presets are immutable; their aliases resolve old game_prefs altemulator values and
//  launch_defaults.json labels to a device preset.
//

#ifndef ES_APP_PROFILES_DEVICE_PRESETS_H
#define ES_APP_PROFILES_DEVICE_PRESETS_H

#include "profiles/ConfiguratorClient.h"

#include <map>
#include <string>
#include <vector>

namespace LaunchPresets
{
    class DevicePresets
    {
    public:
        // Loads one system's presets through `presets --system <system>`.
        bool loadSystem(const Configurator::Client& client,
                        const std::string& launcherPrefix,
                        const std::string& system,
                        std::string& error);
        // Stores an already parsed presets document (for tests or preloaded documents).
        bool setDocument(Configurator::PresetsDocument document, std::string& error);

        bool loadLaunchDefaultsFile(const std::string& path, std::string& error);
        bool loadLaunchDefaultsFromJson(const std::string& json, std::string& error);
        void clear();

        const Configurator::PresetsDocument* findSystem(const std::string& system) const;
        const Configurator::Preset* findPreset(const std::string& system,
                                               const std::string& uuid) const;
        const Configurator::Preset* findSystemDefault(const std::string& system) const;

        // Resolves a legacy game_prefs altemulator value through a device preset alias.
        const Configurator::Preset* resolveAltEmulatorValue(const std::string& system,
                                                            const std::string& value) const;
        // Resolves a launch_defaults.json label through a device preset alias (falling back to
        // the preset name).
        const Configurator::Preset* resolveLaunchDefaultLabel(const std::string& system,
                                                              const std::string& label) const;

        // Returns the configured launch_defaults.json label for a game, if any.
        const std::string* launchDefaultLabel(const std::string& system,
                                              const std::string& gameKey) const;
        // Returns the resolved device preset for a game's launch_defaults.json label, if any.
        const Configurator::Preset* resolveLaunchDefault(const std::string& system,
                                                         const std::string& gameKey) const;

        static std::string defaultLaunchDefaultsPath();

    private:
        const Configurator::Preset* findAlias(const std::string& system,
                                              const std::string& value) const;

        std::map<std::string, Configurator::PresetsDocument> mSystems;
        std::map<std::string, std::map<std::string, std::string>> mLaunchDefaults;
    };
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_DEVICE_PRESETS_H
