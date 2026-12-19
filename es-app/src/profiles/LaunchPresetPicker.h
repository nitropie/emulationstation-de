//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetPicker.h
//
//  Model behind the launch preset picker. It enumerates the device presets, the profile's
//  user presets and the synthetic presets of a naked system's <command> entries, classifies
//  every preset through the configurator, marks the effective preset and its source level, and
//  owns the picker's action permissions and profile-store mutations.
//

#ifndef ES_APP_PROFILES_LAUNCH_PRESET_PICKER_H
#define ES_APP_PROFILES_LAUNCH_PRESET_PICKER_H

#include "SystemCommand.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfileRbac.h"

#include <string>
#include <vector>

namespace ProfilePresets
{
    class Store;
}

namespace LaunchPresets
{
    enum class PickerPresetKind {
        Device,
        User,
        Naked,
        AdHoc
    };

    const char* pickerPresetKindName(PickerPresetKind kind);

    enum class PickerActionKind {
        Launch,
        Configure,
        SetGameDefault,
        UnsetGameDefault,
        SetSystemDefault,
        UnsetSystemDefault,
        rename,
        Delete,
        Back
    };

    const char* pickerActionName(PickerActionKind kind);

    struct PickerPreset {
        std::string uuid;
        std::string name;
        std::string launcherLabel;
        PickerPresetKind kind {PickerPresetKind::Device};
        Configurator::Classification classification {Configurator::Classification::Compatible};
        bool repairAvailable {false};
        std::string classificationReason;
        bool effective {false};
        bool effectiveSourceSet {false};
        PresetSource effectiveSource {PresetSource::DeviceSystemDefault};
        // The game's stored ad-hoc default is represented by this row; optionSetJson and
        // launcher details refer to the ad-hoc configuration rather than the source preset.
        bool adHocDefault {false};
        bool adHocEffective {false};
        bool userGameDefault {false};
        bool deviceGameDefault {false};
        bool userSystemDefault {false};
        bool deviceSystemDefault {false};
        bool integrated {false};
        std::string optionSetJson;
    };

    struct PickerAction {
        PickerActionKind kind {PickerActionKind::Back};
        bool enabled {true};
        std::string reason;
    };

    // Kid and kiosk sessions (and Guest) may only launch existing compatible presets.
    bool pickerLaunchOnly(bool kidMode, const ProfileRbac::State& state);

    struct PickerValidationRequest {
        std::string launcherPrefix;
        std::string system;
        std::string presetJson;
    };

    class Picker
    {
    public:
        // Builds the preset list from the device and profile stores without running the
        // configurator. classify() then checks every preset through the configurator and
        // resolves the effective default; load() runs both steps together.
        bool loadStructure(const std::string& system,
                           const std::string& gameKey,
                           const std::vector<LaunchCommand>& commands,
                           const DevicePresets& devices,
                           const ProfilePresets::Store* store,
                           std::string& error);
        bool classify(const std::vector<LaunchCommand>& commands,
                      const DevicePresets& devices,
                      const ProfilePresets::Store* store,
                      const Configurator::Client& client,
                      std::string& error);
        bool load(const std::string& system,
                  const std::string& gameKey,
                  const std::vector<LaunchCommand>& commands,
                  const DevicePresets& devices,
                  const ProfilePresets::Store* store,
                  const Configurator::Client& client,
                  std::string& error);

        // Async seam: after loadStructure(), lists the unique validate calls needed to classify
        // every preset and resolve the effective default, then applies their outcomes.
        bool validationRequests(const std::vector<LaunchCommand>& commands,
                                const DevicePresets& devices,
                                const ProfilePresets::Store* store,
                                std::vector<PickerValidationRequest>& requests,
                                std::string& error) const;
        bool applyValidationResults(const std::vector<LaunchCommand>& commands,
                                    const DevicePresets& devices,
                                    const ProfilePresets::Store* store,
                                    const ValidationOutcomes& outcomes,
                                    std::string& error);

        const std::string& system() const { return mSystem; }
        const std::string& gameKey() const { return mGameKey; }
        bool hasIntegratedLauncher() const { return mHasIntegratedLauncher; }
        const std::vector<PickerPreset>& presets() const { return mPresets; }
        const PickerPreset* findPreset(const std::string& uuid) const;

        std::vector<PickerAction> actions(const PickerPreset& preset, bool launchOnly) const;

        bool setGameDefault(ProfilePresets::Store& store,
                            const PickerPreset& preset,
                            std::string& error) const;
        bool unsetGameDefault(ProfilePresets::Store& store, std::string& error) const;
        bool setSystemDefault(ProfilePresets::Store& store,
                              const PickerPreset& preset,
                              std::string& error) const;
        bool unsetSystemDefault(ProfilePresets::Store& store, std::string& error) const;
        bool renameUserPreset(ProfilePresets::Store& store,
                              const PickerPreset& preset,
                              const std::string& newName,
                              std::string& error,
                              bool* changed = nullptr) const;
        bool deleteUserPreset(ProfilePresets::Store& store,
                              const PickerPreset& preset,
                              std::string& error) const;

    private:
        bool validateDefaultTarget(const PickerPreset& preset, std::string& error) const;

        std::string mSystem;
        std::string mGameKey;
        bool mHasIntegratedLauncher {false};
        std::vector<PickerPreset> mPresets;
    };
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_LAUNCH_PRESET_PICKER_H
