//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceLaunchPresets.h
//
//  Read-only reader for the device configuration's custom_systems/launch_presets.json and its
//  legacy launch_defaults.json overrides. Device presets are immutable; their legacy aliases
//  resolve old game_prefs altemulator values and launch_defaults.json labels to a device preset.
//

#ifndef ES_APP_PROFILES_DEVICE_LAUNCH_PRESETS_H
#define ES_APP_PROFILES_DEVICE_LAUNCH_PRESETS_H

#include <map>
#include <string>
#include <vector>

namespace LaunchPresets
{
    struct DevicePreset {
        std::string uuid;
        std::string name;
        std::string label;
        std::vector<std::string> aliases;
        bool systemDefault {false};
        // The opaque option-set document from launch_presets.json, serialized as compact JSON.
        std::string optionSetJson;
    };

    struct DeviceSystem {
        std::string name;
        std::vector<DevicePreset> presets;
    };

    class DevicePresetReader
    {
    public:
        // Replaces the reader's document from a JSON file or text. Invalid input leaves the
        // previous state untouched and fills `error`.
        bool loadFile(const std::string& path, std::string& error);
        bool loadFromJson(const std::string& json, std::string& error);
        bool loadLaunchDefaultsFile(const std::string& path, std::string& error);
        bool loadLaunchDefaultsFromJson(const std::string& json, std::string& error);
        void clear();

        const DeviceSystem* findSystem(const std::string& system) const;
        const DevicePreset* findPreset(const std::string& system, const std::string& uuid) const;
        const DevicePreset* findSystemDefault(const std::string& system) const;

        // Resolves a legacy game_prefs altemulator value through a device preset alias.
        const DevicePreset* resolveAltEmulatorValue(const std::string& system,
                                                    const std::string& value) const;
        // Resolves a launch_defaults.json label through a device preset alias (falling back to
        // the preset name and launcher label).
        const DevicePreset* resolveLaunchDefaultLabel(const std::string& system,
                                                      const std::string& label) const;

        // Returns the configured launch_defaults.json label for a game, if any.
        const std::string* launchDefaultLabel(const std::string& system,
                                              const std::string& gameKey) const;
        // Returns the resolved device preset for a game's launch_defaults.json label, if any.
        const DevicePreset* resolveLaunchDefault(const std::string& system,
                                                 const std::string& gameKey) const;

        static std::string defaultPresetsPath();
        static std::string defaultLaunchDefaultsPath();

    private:
        const DevicePreset* findAlias(const std::string& system, const std::string& value) const;

        std::map<std::string, DeviceSystem> mSystems;
        std::map<std::string, std::map<std::string, std::string>> mLaunchDefaults;
    };
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_DEVICE_LAUNCH_PRESETS_H
