//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOptionEditor.cpp
//

#include "guis/GuiOptionEditor.h"

#include "FileData.h"
#include "Log.h"
#include "Settings.h"
#include "SystemCommand.h"
#include "SystemData.h"
#include "UIModeController.h"
#include "Window.h"
#include "components/OptionListComponent.h"
#include "components/SwitchComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/ProfileRecordKey.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"
#include "views/ViewController.h"

#include <algorithm>
#include <utility>

namespace
{
    std::string optionValueText(const std::optional<std::string>& value)
    {
        return value.has_value() ? *value : "null";
    }

    std::string choiceKey(const std::optional<std::string>& value)
    {
        return value.has_value() ? "v:" + *value : "null";
    }

    std::optional<std::string> choiceValue(const std::string& key)
    {
        if (key == "null")
            return std::nullopt;
        if (key.rfind("v:", 0) == 0)
            return key.substr(2);
        return std::nullopt;
    }

    void showMessage(const std::string& title, const std::string& detail = std::string {})
    {
        if (Window::getInstance() == nullptr)
            return;
        std::string message {title};
        if (!detail.empty())
            message += "\n\n" + detail;
        Window::getInstance()->pushGui(new GuiMsgBox(message));
    }

    std::string withDetail(const std::string& message, const std::string& detail)
    {
        if (detail.empty())
            return message;
        return message + "\n\n" + detail;
    }

    bool refuseUnavailableEditor(std::string& error)
    {
        const ProfileRbac::State state {ProfileRbac::current()};
        if (state.role == ProfileRbac::Role::Guest) {
            error = "the option editor is not available for guest sessions";
            showMessage(_("OPTION EDITOR"), _("NOT AVAILABLE FOR GUEST SESSIONS"));
        }
        else {
            error = "the option editor is not available in kid or kiosk mode";
            showMessage(_("OPTION EDITOR"), _("NOT AVAILABLE IN KID OR KIOSK MODE"));
        }
        return false;
    }

    bool createAndPushEditor(FileData* game,
                             const std::string& sourceUuid,
                             const std::string& sourceName,
                             const std::string& launcherLabel,
                             const std::string& optionSetJson,
                             std::string& error,
                             std::function<void(const std::string&)> onLaunch,
                             std::function<void()> onPresetSaved)
    {
        SystemData* gameSystem {game->getSourceFileData()->getSystem()};
        if (gameSystem == nullptr || gameSystem->getSystemEnvData() == nullptr) {
            error = "the game system is not available for the option editor";
            showMessage(_("OPTION EDITOR"), _("THE GAME SYSTEM IS NOT AVAILABLE"));
            return false;
        }
        const std::string system {gameSystem->getName()};
        SystemEnvironmentData* envData {gameSystem->getSystemEnvData()};
        const LaunchCommand* integrated {
            SystemCommands::findIntegratedCommand(envData->mLaunchCommands, system, launcherLabel)};
        if (integrated == nullptr) {
            error = "system \"" + system + "\" has no integrated launcher";
            showMessage(_("OPTION EDITOR"),
                        _("NO INTEGRATED LAUNCHER IS CONFIGURED FOR THIS SYSTEM"));
            return false;
        }

        Configurator::Client client;
        Configurator::OptionsDocument options;
        Configurator::Error clientError;
        if (!client.optionsWithConfig(integrated->command, system, optionSetJson, options,
                                      clientError)) {
            error = "cannot load the option descriptor: " + clientError.describe();
            showMessage(
                _("OPTION EDITOR"),
                withDetail(_("THE OPTION DESCRIPTOR COULD NOT BE LOADED"), clientError.describe()));
            return false;
        }

        // The picker keeps an empty label for the default integrated launcher; resolve it here so
        // the edited ad-hoc copy always carries a concrete launcher label for Save as preset.
        const std::string resolvedLauncherLabel {launcherLabel.empty() ? integrated->label :
                                                                         launcherLabel};
        LaunchPresets::PresetEditor editor;
        std::string loadError;
        if (!editor.load(options, system, sourceUuid, sourceName, resolvedLauncherLabel,
                         optionSetJson, loadError)) {
            error = "cannot open the option set: " + loadError;
            showMessage(_("OPTION EDITOR"),
                        withDetail(_("THE OPTION SET COULD NOT BE OPENED"), loadError));
            return false;
        }

        ProfilePresets::Store* store {ProfileMode::presetStore()};
        const std::string sourceUuidCopy {editor.sourcePresetUuid()};
        const std::string launcherLabelCopy {editor.launcherLabel()};
        if (!onLaunch) {
            onLaunch = [game, sourceUuidCopy,
                        launcherLabelCopy](const std::string& editedOptionSetJson) {
                FileData::LaunchSelection selection;
                selection.adHoc = true;
                selection.editedAdHoc = true;
                selection.launcherLabel = launcherLabelCopy;
                selection.presetUuid = sourceUuidCopy;
                selection.optionSetJson = editedOptionSetJson;
                ViewController::getInstance()->launchGameWithSelection(game, selection);
            };
        }
        Window::getInstance()->pushGui(new GuiOptionEditor(
            std::move(editor), store, std::move(onLaunch), std::move(onPresetSaved)));
        return true;
    }
} // namespace

GuiOptionEditor::GuiOptionEditor(LaunchPresets::PresetEditor editor,
                                 ProfilePresets::Store* store,
                                 std::function<void(const std::string&)> onLaunch,
                                 std::function<void()> onPresetSaved)
    : mMenu {_("LAUNCH OPTIONS")}
    , mRows {mMenu}
    , mEditor {std::move(editor)}
    , mStore {store}
    , mOnLaunch {std::move(onLaunch)}
    , mOnPresetSaved {std::move(onPresetSaved)}
    , mAlive {std::make_shared<bool>(true)}
{
    addChild(&mMenu);
    mMenu.addButton(_("LAUNCH"), _("launch"), [this, alive = mAlive] {
        if (alive == nullptr || !*alive)
            return;
        launch();
    });
    mMenu.addButton(_("SAVE AS PRESET"), _("save preset"), [this, alive = mAlive] {
        if (alive == nullptr || !*alive)
            return;
        queueAction([this, alive] {
            if (alive != nullptr && *alive)
                saveAsPreset();
        });
    });
    mMenu.addButton(_("BACK"), _("back"), [this, alive = mAlive] {
        if (alive == nullptr || !*alive)
            return;
        close();
    });
    rebuildRows("");
}

GuiOptionEditor::~GuiOptionEditor()
{
    if (mAlive != nullptr)
        *mAlive = false;
}

void GuiOptionEditor::queueAction(std::function<void()> action)
{
    if (mActionQueued)
        return;
    mActionQueued = true;
    mWindow->defer([this, alive = mAlive, action = std::move(action)] {
        if (alive == nullptr || !*alive)
            return;
        mActionQueued = false;
        action();
    });
}

void GuiOptionEditor::close()
{
    queueAction([this] {
        Window* window {mWindow};
        delete this;
        if (window->getGuiStackSize() <= 1)
            ViewController::getInstance()->startViewVideos();
    });
}

void GuiOptionEditor::rebuildRows(const std::string& focusKey)
{
    mRows.beginRebuild(focusKey);

    for (const LaunchPresets::EditorOption& option : mEditor.options()) {
        if (!option.visible)
            continue;

        ComponentListRow row;
        std::string label {option.label};
        if (!option.available) {
            label += " [" + std::string {_("UNAVAILABLE")};
            if (!option.unavailableReason.empty())
                label += ": " + option.unavailableReason;
            label += "]";
        }
        auto labelText {std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                        mMenuColorPrimary, ALIGN_LEFT)};
        if (option.available) {
            labelText->setSelectable(true);
        }
        else {
            labelText->setOpacity(DISABLED_OPACITY);
        }
        row.addElement(labelText, true);

        if (option.widget == Configurator::RowWidget::Switch) {
            const bool initialState {
                option.value.has_value() ?
                    *option.value == option.onLabel :
                    (option.defaultValue.has_value() && *option.defaultValue == option.onLabel)};
            auto toggle {std::make_shared<SwitchComponent>(initialState)};
            toggle->setState(initialState);
            toggle->setChangedColor(mMenuColorBlue);
            const std::string optionId {option.id};
            const std::weak_ptr<SwitchComponent> weakToggle {toggle};
            toggle->setCallback([this, alive = mAlive, optionId, weakToggle] {
                if (alive == nullptr || !*alive || mActionQueued)
                    return;
                if (const auto control = weakToggle.lock()) {
                    std::string error;
                    if (!mEditor.setSwitch(optionId, control->getState(), error)) {
                        LOG(LogWarning)
                            << "Could not change option \"" << optionId << "\": " << error;
                    }
                    queueAction([this, optionId] { rebuildRows("option:" + optionId); });
                }
            });
            if (!option.available) {
                toggle->setEnabled(false);
                toggle->setOpacity(DISABLED_OPACITY);
            }
            row.addElement(toggle, false);
        }
        else {
            auto list {std::make_shared<OptionListComponent<std::string>>(option.label, false)};
            bool selected {false};
            for (const LaunchPresets::EditorChoice& choice : option.choices) {
                const bool isCurrent {option.value == choice.value};
                list->add(choice.label, choiceKey(choice.value), isCurrent);
                selected = selected || isCurrent;
            }
            if (!selected && option.value.has_value())
                list->add(optionValueText(option.value), choiceKey(option.value), true);
            const std::string optionId {option.id};
            const std::weak_ptr<OptionListComponent<std::string>> weakList {list};
            list->setCallback([this, alive = mAlive, optionId, weakList](const std::string& key) {
                if (alive == nullptr || !*alive || mActionQueued)
                    return;
                if (weakList.expired())
                    return;
                std::string error;
                if (!mEditor.setChoice(optionId, choiceValue(key), error)) {
                    LOG(LogWarning) << "Could not change option \"" << optionId << "\": " << error;
                }
                queueAction([this, optionId] { rebuildRows("option:" + optionId); });
            });
            if (!option.available) {
                list->setEnabled(false);
                list->setOpacity(DISABLED_OPACITY);
            }
            row.addElement(list, false);
        }
        mRows.addRow(row, "option:" + option.id);
    }

    mRows.finishRebuild(*this);
}

void GuiOptionEditor::saveAsPreset()
{
    const auto saveWithName = [this, alive = mAlive](const std::string& value) {
        if (alive == nullptr || !*alive)
            return;
        const std::string name {Utils::String::trim(value)};
        if (name.empty()) {
            showMessage(_("A PRESET NAME IS REQUIRED"));
            return;
        }
        if (mStore == nullptr) {
            showMessage(_("THE PRESET COULD NOT BE SAVED"));
            return;
        }
        std::string uuid;
        std::string error;
        if (!mEditor.saveAsPreset(*mStore, name, uuid, error)) {
            LOG(LogWarning) << "Could not save the preset: " << error;
            showMessage(_("THE PRESET COULD NOT BE SAVED"));
            return;
        }
        if (mOnPresetSaved)
            mOnPresetSaved();
        mWindow->pushGui(new GuiMsgBox(_("PRESET SAVED")));
    };
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(0.0f, _("PRESET NAME"), "", saveWithName,
                                                      false, _("SAVE"), _("SAVE CHANGES?")));
    else
        mWindow->pushGui(new GuiTextEditPopup(_("PRESET NAME"), "", saveWithName, false, _("SAVE"),
                                              _("SAVE CHANGES?")));
}

void GuiOptionEditor::launch()
{
    const std::string optionSetJson {mEditor.optionSetJson()};
    const auto callback {mOnLaunch};
    queueAction([this, optionSetJson, callback] {
        Window* window {mWindow};
        // Close the editor and any picker/actions screen below it before the launch hand-off.
        // Nothing from this stack may be alive across the DEINIT_ON_LAUNCH window deinit/init.
        while (window->getGuiStackSize() > 1)
            delete window->peekGui();
        if (callback)
            callback(optionSetJson);
    });
}

bool GuiOptionEditor::input(InputConfig* config, Input input)
{
    if (input.value != 0 && config->isMappedTo("b", input)) {
        close();
        return true;
    }
    return GuiComponent::input(config, input);
}

std::vector<HelpPrompt> GuiOptionEditor::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts {mMenu.getHelpPrompts()};
    prompts.push_back(HelpPrompt("b", _("back")));
    return prompts;
}

std::string GuiOptionEditor::sceneState() const
{
    std::string state {"option-editor system=" + mEditor.system() +
                       " source=" + mEditor.sourcePresetUuid()};
    for (const LaunchPresets::EditorOption& option : mEditor.options()) {
        state += " " + option.id + "[visible=" + (option.visible ? "1" : "0") +
                 ",available=" + (option.available ? "1" : "0") +
                 ",value=" + optionValueText(option.value) + "]";
    }
    return state;
}

namespace OptionEditor
{
    bool editingAllowed(const bool kidMode, const ProfileRbac::State& state)
    {
        return !kidMode && ProfileRbac::canManageOwnSettings(state);
    }

    bool editingAllowed()
    {
        return editingAllowed(UIModeController::getInstance()->isUIModeKid(),
                              ProfileRbac::current());
    }

    bool open(FileData* game,
              const std::string& presetIdentifier,
              std::string& error,
              std::function<void(const std::string&)> onLaunch,
              std::function<void()> onPresetSaved)
    {
        error.clear();
        if (!editingAllowed())
            return refuseUnavailableEditor(error);
        if (game == nullptr || game->getType() != GAME) {
            error = "no game is selected for the option editor";
            showMessage(_("OPTION EDITOR"), _("NO GAME IS SELECTED"));
            return false;
        }
        SystemData* gameSystem {game->getSourceFileData()->getSystem()};
        if (gameSystem == nullptr || gameSystem->getSystemEnvData() == nullptr) {
            error = "the game system is not available for the option editor";
            showMessage(_("OPTION EDITOR"), _("THE GAME SYSTEM IS NOT AVAILABLE"));
            return false;
        }
        const std::string system {gameSystem->getName()};

        Configurator::Client client;
        LaunchPresets::DevicePresets devices;
        std::string deviceError;
        const LaunchCommand* integrated {SystemCommands::findIntegratedCommand(
            gameSystem->getSystemEnvData()->mLaunchCommands, system)};
        bool devicesLoaded {false};
        if (integrated != nullptr)
            devicesLoaded = devices.loadSystem(client, integrated->command, system, deviceError);
        else
            deviceError = "system \"" + system + "\" has no integrated launcher";
        std::string sourceUuid;
        std::string sourceName;
        std::string launcherLabel;
        std::string optionSetJson;
        if (devicesLoaded) {
            const Configurator::Preset* devicePreset {devices.findPreset(system, presetIdentifier)};
            if (devicePreset == nullptr)
                devicePreset = devices.resolveLaunchDefaultLabel(system, presetIdentifier);
            if (devicePreset != nullptr) {
                sourceUuid = devicePreset->uuid;
                sourceName = devicePreset->name;
                launcherLabel.clear();
                optionSetJson = Configurator::serializePreset(*devicePreset);
            }
        }

        ProfilePresets::Store* store {ProfileMode::presetStore()};
        if (sourceUuid.empty() && store != nullptr) {
            ProfilePresets::UserPreset userPreset;
            bool found {false};
            std::string storeError;
            if (!store->getUserPreset(presetIdentifier, userPreset, found, storeError)) {
                error = "cannot read the user preset: " + storeError;
                LOG(LogWarning) << "Could not read the user preset: " << storeError;
                showMessage(_("OPTION EDITOR"), _("THE USER PRESET COULD NOT BE READ"));
                return false;
            }
            if (found) {
                sourceUuid = userPreset.uuid;
                sourceName = userPreset.name;
                launcherLabel = userPreset.launcherLabel;
                optionSetJson = userPreset.optionSetJson;
            }
        }
        if (sourceUuid.empty()) {
            error = devicesLoaded ? "no launch preset \"" + presetIdentifier + "\" for system \"" +
                                        system + "\"" :
                                    "cannot load launch presets: " + deviceError;
            LOG(LogWarning) << "Could not open the launch preset: " << error;
            showMessage(_("OPTION EDITOR"), devicesLoaded ? _("THE LAUNCH PRESET WAS NOT FOUND") :
                                                            _("THE LAUNCH PRESETS COULD NOT BE "
                                                              "LOADED"));
            return false;
        }

        return createAndPushEditor(game, sourceUuid, sourceName, launcherLabel, optionSetJson,
                                   error, std::move(onLaunch), std::move(onPresetSaved));
    }

    bool openAdHoc(FileData* game,
                   const std::string& sourcePresetUuid,
                   const std::string& launcherLabel,
                   const std::string& optionSetJson,
                   std::string& error,
                   std::function<void(const std::string&)> onLaunch,
                   std::function<void()> onPresetSaved)
    {
        error.clear();
        if (!editingAllowed())
            return refuseUnavailableEditor(error);
        if (game == nullptr || game->getType() != GAME) {
            error = "no game is selected for the option editor";
            showMessage(_("OPTION EDITOR"), _("NO GAME IS SELECTED"));
            return false;
        }
        SystemData* gameSystem {game->getSourceFileData()->getSystem()};
        if (gameSystem == nullptr || gameSystem->getSystemEnvData() == nullptr) {
            error = "the game system is not available for the option editor";
            showMessage(_("OPTION EDITOR"), _("THE GAME SYSTEM IS NOT AVAILABLE"));
            return false;
        }
        const std::string system {gameSystem->getName()};
        std::string sourceName;
        const LaunchCommand* integrated {SystemCommands::findIntegratedCommand(
            gameSystem->getSystemEnvData()->mLaunchCommands, system)};
        if (integrated != nullptr) {
            Configurator::Client client;
            LaunchPresets::DevicePresets devices;
            std::string deviceError;
            if (!devices.loadSystem(client, integrated->command, system, deviceError)) {
                LOG(LogWarning) << "Cannot load device presets: " << deviceError;
            }
            else if (const Configurator::Preset* devicePreset {
                         devices.findPreset(system, sourcePresetUuid)}) {
                sourceName = devicePreset->name;
            }
        }
        if (sourceName.empty()) {
            if (ProfilePresets::Store * store {ProfileMode::presetStore()}) {
                ProfilePresets::UserPreset preset;
                bool found {false};
                std::string storeError;
                if (store->getUserPreset(sourcePresetUuid, preset, found, storeError) && found)
                    sourceName = preset.name;
            }
        }
        if (sourceName.empty())
            sourceName = sourcePresetUuid;
        return createAndPushEditor(game, sourcePresetUuid, sourceName, launcherLabel, optionSetJson,
                                   error, std::move(onLaunch), std::move(onPresetSaved));
    }
} // namespace OptionEditor
