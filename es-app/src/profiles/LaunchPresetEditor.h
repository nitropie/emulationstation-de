//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetEditor.h
//
//  Editable copy of one launch preset's option set. The model owns the descriptor-driven option
//  values, visibleWhen visibility, availability, option-set serialization and Save as preset
//  semantics (a fresh UUID is always assigned; the source preset is never modified).
//

#ifndef ES_APP_PROFILES_LAUNCH_PRESET_EDITOR_H
#define ES_APP_PROFILES_LAUNCH_PRESET_EDITOR_H

#include "profiles/ConfiguratorClient.h"
#include "profiles/ProfilePresetStore.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace LaunchPresets
{
    struct EditorOption {
        std::string id;
        std::string component;
        Configurator::OptionType type {Configurator::OptionType::Bool};
        std::string label;
        std::vector<std::string> values;
        Configurator::Value value;
        std::optional<Configurator::VisibleWhen> visibleWhen;
        bool available {true};
        std::string unavailableReason;
        bool visible {true};
    };

    struct EditorComponent {
        int version {1};
        std::map<std::string, Configurator::Value> values;
    };

    std::string generatePresetUuidV4();

    class PresetEditor
    {
    public:
        // Copies the source option set and binds it to the descriptor. The source JSON string is
        // retained verbatim for comparison and is never mutated.
        bool load(const Configurator::OptionDescriptor& descriptor,
                  const std::string& system,
                  const std::string& sourcePresetUuid,
                  const std::string& sourcePresetName,
                  const std::string& launcherLabel,
                  const std::string& sourceOptionSetJson,
                  std::string& error);

        const std::vector<EditorOption>& options() const { return mOptions; }
        const EditorOption* findOption(const std::string& id) const;
        const std::string& system() const { return mSystem; }
        const std::string& sourcePresetUuid() const { return mSourcePresetUuid; }
        const std::string& sourcePresetName() const { return mSourcePresetName; }
        const std::string& launcherLabel() const { return mLauncherLabel; }
        const std::string& sourceOptionSetJson() const { return mSourceOptionSetJson; }

        bool setValue(const std::string& optionId,
                      const Configurator::Value& value,
                      std::string& error);
        bool setBool(const std::string& optionId, bool value, std::string& error);
        bool setEnum(const std::string& optionId,
                     const std::string& value,
                     std::string& error);

        void refreshVisibility();

        // Compact, deterministic JSON of the edited copy. The source preset is unchanged.
        std::string optionSetJson() const;

        // Persists a new user preset with a fresh UUIDv4. Duplicate equivalent presets are
        // allowed and keep their distinct UUIDs.
        bool saveAsPreset(ProfilePresets::Store& store,
                          const std::string& name,
                          std::string& newUuid,
                          std::string& error) const;

    private:
        std::string mSystem;
        std::string mSourcePresetUuid;
        std::string mSourcePresetName;
        std::string mLauncherLabel;
        std::string mSourceOptionSetJson;
        std::map<std::string, EditorComponent> mComponents;
        std::vector<EditorOption> mOptions;
    };
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_LAUNCH_PRESET_EDITOR_H
