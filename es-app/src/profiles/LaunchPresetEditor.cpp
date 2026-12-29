//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetEditor.cpp
//

#include "profiles/LaunchPresetEditor.h"

#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"

#include <algorithm>
#include <cstdio>
#include <random>
#include <utility>

namespace LaunchPresets
{
    bool normalizePresetName(const std::string& raw, std::string& name, std::string& error)
    {
        error.clear();
        name = Utils::String::trim(raw);
        if (name.empty()) {
            error = "a preset name is required";
            return false;
        }
        return true;
    }

    std::string defaultClonePresetName(const std::string& sourcePresetName)
    {
        const std::string trimmed {Utils::String::trim(sourcePresetName)};
        if (trimmed.empty())
            return {};
        return trimmed + " " + std::string {_("[copy]")};
    }

    std::string generatePresetUuidV4()
    {
        std::random_device device;
        std::mt19937 generator {device()};
        unsigned char bytes[16] {};
        for (unsigned char& byte : bytes)
            byte = static_cast<unsigned char>(generator() & 0xffU);
        bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0fU) | 0x40U);
        bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3fU) | 0x80U);
        char text[37] {};
        std::snprintf(text, sizeof(text),
                      "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                      bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6],
                      bytes[7], bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13],
                      bytes[14], bytes[15]);
        return text;
    }

    bool PresetEditor::copyRows(const Configurator::OptionsDocument& options)
    {
        std::vector<EditorOption> editorOptions;
        editorOptions.reserve(options.rows.size());
        for (const Configurator::OptionsRow& row : options.rows) {
            EditorOption option;
            option.id = row.path;
            option.widget = row.widget;
            option.label = row.label;
            option.group = row.group;
            option.onLabel = row.on;
            option.offLabel = row.off;
            for (const Configurator::RowChoice& choice : row.choices)
                option.choices.push_back(EditorChoice {choice.value, choice.label});
            option.value = row.value;
            option.explicitValue = row.explicitValue;
            option.defaultValue = row.defaultValue;
            option.available = row.availability.available;
            option.unavailableReason = row.availability.reason;
            option.problems = row.problems;
            editorOptions.push_back(std::move(option));
        }
        mOptions = std::move(editorOptions);
        mTemplates = options.templates;
        mUnmatchedProblems.clear();
        return true;
    }

    bool PresetEditor::load(const Configurator::OptionsDocument& options,
                            const std::string& system,
                            const std::string& sourcePresetUuid,
                            const std::string& sourcePresetName,
                            const std::string& launcherLabel,
                            const std::string& sourcePresetJson,
                            std::string& error)
    {
        error.clear();
        if (!options.system.empty() && options.system != system) {
            error = "the options document names system \"" + options.system + "\", expected \"" +
                    system + "\"";
            return false;
        }
        Configurator::Preset parsed;
        Configurator::Error parseError;
        if (!Configurator::parsePresetText(sourcePresetJson, parsed, parseError)) {
            error = "cannot parse the preset: " + parseError.describe();
            return false;
        }
        if (options.templateId != parsed.templateId) {
            error = "the options document names template \"" + options.templateId +
                    "\", expected \"" + parsed.templateId + "\"";
            return false;
        }
        if (!sourcePresetUuid.empty())
            parsed.uuid = sourcePresetUuid;
        if (!sourcePresetName.empty())
            parsed.name = sourcePresetName;

        mSystem = system;
        mSourcePresetUuid = sourcePresetUuid.empty() ? parsed.uuid : sourcePresetUuid;
        mSourcePresetName = sourcePresetName;
        mLauncherLabel = launcherLabel;
        mSourceOptionSetJson = sourcePresetJson;
        mPreset = std::move(parsed);
        mInitialTemplateId = mPreset.templateId;
        mInitialSelection = mPreset.selection;
        return copyRows(options);
    }

    bool PresetEditor::applyOptions(const Configurator::OptionsDocument& options,
                                    std::string& error)
    {
        error.clear();
        if (!options.system.empty() && options.system != mSystem) {
            error = "the options document names system \"" + options.system + "\", expected \"" +
                    mSystem + "\"";
            return false;
        }
        if (options.templateId != mPreset.templateId) {
            error = "the options document names template \"" + options.templateId +
                    "\", expected \"" + mPreset.templateId + "\"";
            return false;
        }
        return copyRows(options);
    }

    void PresetEditor::applyValidationProblems(const std::vector<Configurator::Problem>& problems)
    {
        mUnmatchedProblems.clear();
        for (const Configurator::Problem& problem : problems) {
            EditorOption* matched {nullptr};
            for (EditorOption& option : mOptions) {
                if (option.id == problem.path) {
                    matched = &option;
                    break;
                }
            }
            if (matched == nullptr) {
                mUnmatchedProblems.push_back(problem);
                continue;
            }
            const auto existing {std::find_if(
                matched->problems.cbegin(), matched->problems.cend(),
                [&problem](const Configurator::RowProblem& rowProblem) {
                    return rowProblem.kind == problem.kind && rowProblem.rule == problem.rule;
                })};
            if (existing != matched->problems.cend())
                continue;
            Configurator::RowProblem rowProblem;
            rowProblem.kind = problem.kind;
            // Validate problems do not carry a presentation message; options rows do. This
            // fallback shows the protocol kind verbatim if a row arrived without its message.
            rowProblem.message = Configurator::problemKindName(problem.kind);
            rowProblem.rule = problem.rule;
            rowProblem.paths = problem.paths;
            rowProblem.hasFix = problem.hasFix;
            rowProblem.fix = problem.fix;
            matched->problems.push_back(std::move(rowProblem));
        }
    }

    const EditorOption* PresetEditor::findOption(const std::string& id) const
    {
        const auto found {
            std::find_if(mOptions.cbegin(), mOptions.cend(),
                         [&id](const EditorOption& option) { return option.id == id; })};
        return found == mOptions.cend() ? nullptr : &*found;
    }

    bool PresetEditor::setValue(const std::string& optionId,
                                const std::optional<std::string>& value,
                                std::string& error)
    {
        error.clear();
        for (EditorOption& option : mOptions) {
            if (option.id != optionId)
                continue;
            if (!option.available) {
                error = "option \"" + optionId + "\" is unavailable" +
                        (option.unavailableReason.empty() ? "" : ": " + option.unavailableReason);
                return false;
            }
            if (option.widget == Configurator::RowWidget::Switch) {
                if (!value.has_value() || (*value != option.onLabel && *value != option.offLabel)) {
                    error = "option \"" + optionId + "\" does not allow that value";
                    return false;
                }
            }
            else {
                const auto foundChoice {std::find_if(
                    option.choices.cbegin(), option.choices.cend(),
                    [&value](const EditorChoice& choice) { return choice.value == value; })};
                if (foundChoice == option.choices.cend()) {
                    error = "option \"" + optionId + "\" does not allow that value";
                    return false;
                }
            }
            option.value = value;
            option.explicitValue = true;
            mPreset.selection[option.id] = value;
            return true;
        }
        error = "unknown option \"" + optionId + "\"";
        return false;
    }

    bool PresetEditor::setSwitch(const std::string& optionId, const bool on, std::string& error)
    {
        const EditorOption* option {findOption(optionId)};
        if (option == nullptr || option->widget != Configurator::RowWidget::Switch) {
            error = "unknown option \"" + optionId + "\"";
            return false;
        }
        return setValue(optionId, on ? option->onLabel : option->offLabel, error);
    }

    bool PresetEditor::setChoice(const std::string& optionId,
                                 const std::optional<std::string>& value,
                                 std::string& error)
    {
        const EditorOption* option {findOption(optionId)};
        if (option == nullptr || option->widget != Configurator::RowWidget::Choice) {
            error = "unknown option \"" + optionId + "\"";
            return false;
        }
        return setValue(optionId, value, error);
    }

    bool PresetEditor::resetValue(const std::string& optionId, std::string& error)
    {
        error.clear();
        for (EditorOption& option : mOptions) {
            if (option.id != optionId)
                continue;
            mPreset.selection.erase(optionId);
            option.value = option.defaultValue;
            option.explicitValue = false;
            return true;
        }
        error = "unknown option \"" + optionId + "\"";
        return false;
    }

    bool PresetEditor::setTemplate(const std::string& templateId, std::string& error)
    {
        error.clear();
        if (templateId.empty()) {
            error = "a template id is required";
            return false;
        }
        if (!mTemplates.empty()) {
            const auto found {std::find_if(mTemplates.cbegin(), mTemplates.cend(),
                                           [&templateId](const Configurator::TemplateInfo& entry) {
                                               return entry.id == templateId;
                                           })};
            if (found == mTemplates.cend()) {
                error = "unknown template \"" + templateId + "\"";
                return false;
            }
        }
        mPreset.templateId = templateId;
        mPreset.selection.clear();
        return true;
    }

    bool PresetEditor::applyRepairedPreset(const Configurator::Preset& repaired, std::string& error)
    {
        error.clear();
        if (repaired.templateId != mPreset.templateId) {
            error = "the repaired preset names template \"" + repaired.templateId +
                    "\", expected \"" + mPreset.templateId + "\"";
            return false;
        }
        mPreset = repaired;
        return true;
    }

    std::string PresetEditor::optionSetJson() const
    {
        return Configurator::serializePreset(mPreset);
    }

    bool PresetEditor::isEditedFromOpened() const
    {
        return mPreset.templateId != mInitialTemplateId || mPreset.selection != mInitialSelection;
    }

    bool PresetEditor::saveAsPreset(ProfilePresets::Store& store,
                                    const std::string& name,
                                    std::string& newUuid,
                                    std::string& error) const
    {
        error.clear();
        std::string normalizedName;
        if (!normalizePresetName(name, normalizedName, error))
            return false;
        const std::string uuid {generatePresetUuidV4()};
        Configurator::Preset saved {mPreset};
        saved.uuid = uuid;
        saved.name = normalizedName;
        saved.origin = Configurator::PresetOrigin::User;
        saved.aliases.clear();
        ProfilePresets::UserPreset preset {uuid, normalizedName, mSystem, mLauncherLabel,
                                           Configurator::serializePreset(saved)};
        if (!store.createUserPreset(preset, error))
            return false;
        newUuid = uuid;
        return true;
    }

    bool PresetEditor::updateUserPreset(ProfilePresets::Store& store, std::string& error) const
    {
        error.clear();
        if (mSourcePresetUuid.empty()) {
            error = "the source user preset has no uuid";
            return false;
        }
        ProfilePresets::UserPreset existing;
        bool found {false};
        if (!store.getUserPreset(mSourcePresetUuid, existing, found, error))
            return false;
        if (!found) {
            error = "the user preset \"" + mSourcePresetUuid + "\" does not exist";
            return false;
        }
        Configurator::Preset saved {mPreset};
        saved.uuid = existing.uuid;
        saved.name = existing.name;
        saved.origin = Configurator::PresetOrigin::User;
        saved.aliases.clear();
        existing.optionSetJson = Configurator::serializePreset(saved);
        return store.updateUserPreset(existing, error);
    }
} // namespace LaunchPresets
