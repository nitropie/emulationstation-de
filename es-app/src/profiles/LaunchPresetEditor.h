//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetEditor.h
//
//  Editable copy of one launch preset. The model keeps the sparse nitropod.preset selection and
//  binds it to the protocol v2 options rows returned by the configurator. It owns row values,
//  availability, problems, template selection, per-row reset and Save as preset semantics (a
//  fresh UUID is always assigned; the source preset is never modified).
//

#ifndef ES_APP_PROFILES_LAUNCH_PRESET_EDITOR_H
#define ES_APP_PROFILES_LAUNCH_PRESET_EDITOR_H

#include "profiles/ConfiguratorClient.h"
#include "profiles/ProfilePresetStore.h"

#include <optional>
#include <string>
#include <vector>

namespace LaunchPresets
{
    struct EditorChoice {
        std::optional<std::string> value;
        std::string label;
    };

    struct EditorOption {
        std::string id;
        Configurator::RowWidget widget {Configurator::RowWidget::Choice};
        std::string label;
        std::vector<std::string> group;
        std::string onLabel;
        std::string offLabel;
        std::vector<EditorChoice> choices;
        std::optional<std::string> value;
        bool explicitValue {false};
        std::optional<std::string> defaultValue;
        bool available {true};
        std::string unavailableReason;
        std::vector<Configurator::RowProblem> problems;
    };

    std::string generatePresetUuidV4();

    bool normalizePresetName(const std::string& raw, std::string& name, std::string& error);
    std::string defaultClonePresetName(const std::string& sourcePresetName);

    class PresetEditor
    {
    public:
        // Copies the source preset selection and binds it to the initial options rows. The source
        // JSON string is retained verbatim for comparison and is never mutated.
        bool load(const Configurator::OptionsDocument& options,
                  const std::string& system,
                  const std::string& sourcePresetUuid,
                  const std::string& sourcePresetName,
                  const std::string& launcherLabel,
                  const std::string& sourcePresetJson,
                  std::string& error);

        // Replaces the rendered rows and template list from a fresh options response without
        // changing the sparse selection maintained by the editor.
        bool applyOptions(const Configurator::OptionsDocument& options, std::string& error);

        // Merges a validate result into the current rows and keeps problems whose path has no
        // rendered row (for example a removed option) available for repair-mode presentation.
        void applyValidationProblems(const std::vector<Configurator::Problem>& problems);

        const std::vector<EditorOption>& options() const { return mOptions; }
        const std::vector<Configurator::TemplateInfo>& templates() const { return mTemplates; }
        const std::vector<Configurator::Problem>& unmatchedProblems() const
        {
            return mUnmatchedProblems;
        }
        const EditorOption* findOption(const std::string& id) const;
        const std::string& system() const { return mSystem; }
        const std::string& templateId() const { return mPreset.templateId; }
        const std::string& sourcePresetUuid() const { return mSourcePresetUuid; }
        const std::string& sourcePresetName() const { return mSourcePresetName; }
        const std::string& launcherLabel() const { return mLauncherLabel; }
        const std::string& sourceOptionSetJson() const { return mSourceOptionSetJson; }
        const Configurator::Preset& preset() const { return mPreset; }

        bool setValue(const std::string& optionId,
                      const std::optional<std::string>& value,
                      std::string& error);
        bool setSwitch(const std::string& optionId, bool on, std::string& error);
        bool setChoice(const std::string& optionId,
                       const std::optional<std::string>& value,
                       std::string& error);
        // Removes an explicit value from the sparse selection so the default applies again.
        bool resetValue(const std::string& optionId, std::string& error);
        // Selects another template and drops every value from the sparse selection.
        bool setTemplate(const std::string& templateId, std::string& error);

        // Replaces the editable preset with the configurator's repaired preset (same template).
        bool applyRepairedPreset(const Configurator::Preset& repaired, std::string& error);

        // Compact, deterministic nitropod.preset JSON of the edited copy.
        std::string optionSetJson() const;

        // True when the current canonical template and sparse selection differ from what the
        // editor was opened with.
        bool isEditedFromOpened() const;

        // Persists a new user preset with a fresh UUIDv4. Duplicate equivalent presets are
        // allowed and keep their distinct UUIDs.
        bool saveAsPreset(ProfilePresets::Store& store,
                          const std::string& name,
                          std::string& newUuid,
                          std::string& error) const;

        // Updates the existing source user preset in place (repair save), preserving its name,
        // system and launcher label.
        bool updateUserPreset(ProfilePresets::Store& store, std::string& error) const;

    private:
        bool copyRows(const Configurator::OptionsDocument& options);

        std::string mSystem;
        std::string mSourcePresetUuid;
        std::string mSourcePresetName;
        std::string mLauncherLabel;
        std::string mSourceOptionSetJson;
        std::string mInitialTemplateId;
        std::map<std::string, std::optional<std::string>> mInitialSelection;
        Configurator::Preset mPreset;
        std::vector<EditorOption> mOptions;
        std::vector<Configurator::TemplateInfo> mTemplates;
        std::vector<Configurator::Problem> mUnmatchedProblems;
    };
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_LAUNCH_PRESET_EDITOR_H
