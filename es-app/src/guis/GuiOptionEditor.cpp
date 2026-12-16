//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOptionEditor.cpp
//

#include "guis/GuiOptionEditor.h"

#include "FileData.h"
#include "Log.h"
#include "Settings.h"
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
#include "profiles/DeviceLaunchPresets.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/ProfileRecordKey.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"
#include "views/ViewController.h"

#include <algorithm>
#include <utility>

namespace
{
    std::string optionValueText(const Configurator::Value& value)
    {
        switch (value.kind) {
            case Configurator::ValueKind::Bool:
                return value.boolean ? "true" : "false";
            case Configurator::ValueKind::String:
                return value.text;
            case Configurator::ValueKind::Integer:
                return std::to_string(value.integer);
            case Configurator::ValueKind::Number:
                return std::to_string(value.number);
        }
        return "";
    }

    void showMessage(const std::string& message)
    {
        if (Window::getInstance() != nullptr)
            Window::getInstance()->pushGui(new GuiMsgBox(message));
    }

    bool createAndPushEditor(FileData* game,
                             const std::string& sourceUuid,
                             const std::string& sourceName,
                             const std::string& launcherLabel,
                             const std::string& optionSetJson,
                             std::string& error,
                             std::function<void(const std::string&)> onLaunch)
    {
        SystemData* gameSystem {game->getSourceFileData()->getSystem()};
        if (gameSystem == nullptr || gameSystem->getSystemEnvData() == nullptr) {
            error = "the game system is not available for the option editor";
            showMessage(error);
            return false;
        }
        const std::string system {gameSystem->getName()};
        SystemEnvironmentData* envData {gameSystem->getSystemEnvData()};
        const LaunchCommand* integrated {nullptr};
        for (const LaunchCommand& command : envData->mLaunchCommands) {
            if (command.integrated &&
                (command.system.empty() || command.system == system)) {
                if (integrated == nullptr)
                    integrated = &command;
                if (launcherLabel.empty() || command.label == launcherLabel) {
                    integrated = &command;
                    break;
                }
            }
        }
        if (integrated == nullptr) {
            error = "system \"" + system + "\" has no integrated launcher";
            showMessage(error);
            return false;
        }

        Configurator::Client client;
        Configurator::OptionDescriptor descriptor;
        Configurator::Error clientError;
        if (!client.options(integrated->command, system, descriptor, clientError)) {
            error = "cannot load the option descriptor: " + clientError.describe();
            showMessage(error);
            return false;
        }

        LaunchPresets::PresetEditor editor;
        std::string loadError;
        if (!editor.load(descriptor, system, sourceUuid, sourceName, launcherLabel, optionSetJson,
                         loadError)) {
            error = "cannot open the option set: " + loadError;
            showMessage(error);
            return false;
        }

        ProfilePresets::Store* store {ProfileMode::presetStore()};
        const std::string sourceUuidCopy {editor.sourcePresetUuid()};
        const std::string launcherLabelCopy {editor.launcherLabel()};
        if (!onLaunch) {
            onLaunch = [game, sourceUuidCopy, launcherLabelCopy](
                           const std::string& editedOptionSetJson) {
                FileData::LaunchSelection selection;
                selection.adHoc = true;
                selection.editedAdHoc = true;
                selection.launcherLabel = launcherLabelCopy;
                selection.presetUuid = sourceUuidCopy;
                selection.optionSetJson = editedOptionSetJson;
                ViewController::getInstance()->launchGameWithSelection(game, selection);
            };
        }
        Window::getInstance()->pushGui(
            new GuiOptionEditor(game, std::move(editor), store, std::move(onLaunch)));
        return true;
    }
} // namespace

GuiOptionEditor::GuiOptionEditor(FileData* game,
                                 LaunchPresets::PresetEditor editor,
                                 ProfilePresets::Store* store,
                                 std::function<void(const std::string&)> onLaunch)
    : mWindow {Window::getInstance()}
    , mMenu {_("LAUNCH OPTIONS")}
    , mGame {game}
    , mEditor {std::move(editor)}
    , mStore {store}
    , mOnLaunch {std::move(onLaunch)}
    , mAlive {std::make_shared<bool>(true)}
{
    addChild(&mMenu);
    rebuildRows("");
}

GuiOptionEditor::~GuiOptionEditor()
{
    if (mAlive != nullptr)
        *mAlive = false;
}

void GuiOptionEditor::refreshLayout()
{
    // Window owns this top-level component's position, origin and scale while the menu
    // opening effect runs; only the menu is laid out here.
    const float screenWidth {Renderer::getScreenWidth()};
    const float screenHeight {Renderer::getScreenHeight()};
    setSize(screenWidth, screenHeight);

    // Unavailable options carry their reason in the label, so keep the menu wide enough for
    // the full reason to stay readable instead of being clipped by the control column.
    const float wantedWidth {
        std::min(screenWidth * 0.90f, std::max(mMenu.getSize().x, screenHeight * 1.35f))};
    if (mMenu.getSize().x < wantedWidth)
        mMenu.setSize(wantedWidth, mMenu.getSize().y);

    mMenu.setPosition((screenWidth - mMenu.getSize().x) / 2.0f, screenHeight * 0.13f);
}

void GuiOptionEditor::rebuildRows(const std::string& focusKey)
{
    std::string desiredFocus {focusKey};
    if (desiredFocus.empty() && !mRowKeys.empty()) {
        const int cursor {mMenu.getList()->getCursorId()};
        if (cursor >= 0 && static_cast<std::size_t>(cursor) < mRowKeys.size())
            desiredFocus = mRowKeys.at(static_cast<std::size_t>(cursor));
    }

    mMenu.clearRows();
    mRowKeys.clear();

    const auto addRow = [this](const ComponentListRow& row, const std::string& key) {
        mMenu.addRow(row);
        mRowKeys.push_back(key);
    };

    for (const LaunchPresets::EditorOption& option : mEditor.options()) {
        if (!option.visible)
            continue;

        ComponentListRow row;
        std::string label {option.label};
        if (!option.available) {
            label += " [" + std::string {_("UNAVAILABLE")} + ": " + option.unavailableReason +
                     "]";
        }
        auto labelText {std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                        mMenuColorPrimary, ALIGN_LEFT)};
        labelText->setSelectable(true);
        if (!option.available)
            labelText->setOpacity(DISABLED_OPACITY);
        row.addElement(labelText, true);

        if (option.type == Configurator::OptionType::Bool) {
            auto toggle {std::make_shared<SwitchComponent>(option.value.boolean)};
            toggle->setChangedColor(mMenuColorBlue);
            const std::string optionId {option.id};
            const std::weak_ptr<SwitchComponent> weakToggle {toggle};
            toggle->setCallback([this, alive = mAlive, optionId, weakToggle] {
                if (alive == nullptr || !*alive)
                    return;
                if (const auto control = weakToggle.lock()) {
                    std::string error;
                    mEditor.setBool(optionId, control->getState(), error);
                    mWindow->defer([this, alive, optionId] {
                        if (alive != nullptr && *alive)
                            rebuildRows("option:" + optionId);
                    });
                }
            });
            if (!option.available) {
                toggle->setEnabled(false);
                toggle->setOpacity(DISABLED_OPACITY);
            }
            row.addElement(toggle, false);
        }
        else {
            auto list {std::make_shared<OptionListComponent<std::string>>("", false)};
            bool selected {false};
            for (const std::string& value : option.values) {
                const bool isCurrent {option.value.kind == Configurator::ValueKind::String &&
                                      option.value.text == value};
                list->add(value, value, isCurrent);
                selected = selected || isCurrent;
            }
            if (!selected && option.value.kind == Configurator::ValueKind::String &&
                !option.value.text.empty())
                list->add(option.value.text, option.value.text, true);
            const std::string optionId {option.id};
            const std::weak_ptr<OptionListComponent<std::string>> weakList {list};
            list->setCallback([this, alive = mAlive, optionId, weakList](const std::string& value) {
                if (alive == nullptr || !*alive)
                    return;
                if (const auto control = weakList.lock()) {
                    (void)control;
                    std::string error;
                    mEditor.setEnum(optionId, value, error);
                    mWindow->defer([this, alive, optionId] {
                        if (alive != nullptr && *alive)
                            rebuildRows("option:" + optionId);
                    });
                }
            });
            if (!option.available) {
                list->setEnabled(false);
                list->setOpacity(DISABLED_OPACITY);
            }
            row.addElement(list, false);
        }
        addRow(row, "option:" + option.id);
    }

    {
        ComponentListRow row;
        auto label {std::make_shared<TextComponent>(_("LAUNCH"), Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary)};
        label->setSelectable(true);
        row.addElement(label, true);
        row.makeAcceptInputHandler([this] { launch(); });
        addRow(row, "action:launch");
    }
    {
        ComponentListRow row;
        auto label {std::make_shared<TextComponent>(_("SAVE AS PRESET"),
                                                    Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary)};
        label->setSelectable(true);
        row.addElement(label, true);
        row.makeAcceptInputHandler([this] { saveAsPreset(); });
        addRow(row, "action:save");
    }
    {
        ComponentListRow row;
        auto label {std::make_shared<TextComponent>(_("BACK"), Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary)};
        label->setSelectable(true);
        row.addElement(label, true);
        row.makeAcceptInputHandler([this] { delete this; });
        addRow(row, "action:back");
    }

    int targetIndex {0};
    for (std::size_t index {0}; index < mRowKeys.size(); ++index) {
        if (mRowKeys[index] == desiredFocus) {
            targetIndex = static_cast<int>(index);
            break;
        }
    }
    mMenu.getList()->refreshCursor();
    if (targetIndex > 0)
        mMenu.getList()->moveCursor(targetIndex);
    refreshLayout();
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
            showMessage(error.empty() ? std::string {_("THE PRESET COULD NOT BE SAVED")} : error);
            return;
        }
        mWindow->pushGui(new GuiMsgBox(_("PRESET SAVED")));
    };
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(
            0.0f, _("PRESET NAME"), "", saveWithName, false));
    else
        mWindow->pushGui(new GuiTextEditPopup(
            _("PRESET NAME"), "", saveWithName, false, _("SAVE"), _("SAVE CHANGES?")));
}

void GuiOptionEditor::launch()
{
    const std::string optionSetJson {mEditor.optionSetJson()};
    const auto callback {mOnLaunch};
    Window* window {mWindow};
    // Close the editor and any picker/actions screen below it before the launch hand-off.
    // Nothing from this stack may be alive across the DEINIT_ON_LAUNCH window deinit/init.
    while (window->getGuiStackSize() > 1)
        delete window->peekGui();
    if (callback)
        callback(optionSetJson);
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
              std::function<void(const std::string&)> onLaunch)
    {
        error.clear();
        if (!editingAllowed()) {
            error = "the option editor is not available in kid or kiosk mode";
            showMessage(std::string {_("OPTION EDITOR")} + "\n\n" +
                        _("NOT AVAILABLE IN KID OR KIOSK MODE"));
            return false;
        }
        if (game == nullptr || game->getType() != GAME) {
            error = "no game is selected for the option editor";
            showMessage(error);
            return false;
        }
        SystemData* gameSystem {game->getSourceFileData()->getSystem()};
        if (gameSystem == nullptr || gameSystem->getSystemEnvData() == nullptr) {
            error = "the game system is not available for the option editor";
            showMessage(error);
            return false;
        }
        const std::string system {gameSystem->getName()};

        LaunchPresets::DevicePresetReader devices;
        std::string deviceError;
        const bool devicesLoaded {
            devices.loadFile(LaunchPresets::DevicePresetReader::defaultPresetsPath(),
                             deviceError)};
        std::string sourceUuid;
        std::string sourceName;
        std::string launcherLabel;
        std::string optionSetJson;
        if (devicesLoaded) {
            const LaunchPresets::DevicePreset* devicePreset {
                devices.findPreset(system, presetIdentifier)};
            if (devicePreset == nullptr)
                devicePreset = devices.resolveLaunchDefaultLabel(system, presetIdentifier);
            if (devicePreset != nullptr) {
                sourceUuid = devicePreset->uuid;
                sourceName = devicePreset->name;
                launcherLabel = devicePreset->label;
                optionSetJson = devicePreset->optionSetJson;
            }
        }

        ProfilePresets::Store* store {ProfileMode::presetStore()};
        if (sourceUuid.empty() && store != nullptr) {
            ProfilePresets::UserPreset userPreset;
            bool found {false};
            std::string storeError;
            if (!store->getUserPreset(presetIdentifier, userPreset, found, storeError)) {
                error = "cannot read the user preset: " + storeError;
                showMessage(error);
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
            showMessage(error);
            return false;
        }

        return createAndPushEditor(game, sourceUuid, sourceName, launcherLabel, optionSetJson,
                                   error, std::move(onLaunch));
    }

    bool openAdHoc(FileData* game,
                   const std::string& sourcePresetUuid,
                   const std::string& launcherLabel,
                   const std::string& optionSetJson,
                   std::string& error)
    {
        error.clear();
        if (!editingAllowed()) {
            error = "the option editor is not available in kid or kiosk mode";
            showMessage(std::string {_("OPTION EDITOR")} + "\n\n" +
                        _("NOT AVAILABLE IN KID OR KIOSK MODE"));
            return false;
        }
        if (game == nullptr || game->getType() != GAME) {
            error = "no game is selected for the option editor";
            showMessage(error);
            return false;
        }
        SystemData* gameSystem {game->getSourceFileData()->getSystem()};
        if (gameSystem == nullptr || gameSystem->getSystemEnvData() == nullptr) {
            error = "the game system is not available for the option editor";
            showMessage(error);
            return false;
        }
        const std::string system {gameSystem->getName()};
        std::string sourceName;
        LaunchPresets::DevicePresetReader devices;
        std::string deviceError;
        if (devices.loadFile(LaunchPresets::DevicePresetReader::defaultPresetsPath(),
                             deviceError)) {
            if (const LaunchPresets::DevicePreset* devicePreset {
                    devices.findPreset(system, sourcePresetUuid)}) {
                sourceName = devicePreset->name;
            }
        }
        if (sourceName.empty()) {
            if (ProfilePresets::Store* store {ProfileMode::presetStore()}) {
                ProfilePresets::UserPreset preset;
                bool found {false};
                std::string storeError;
                if (store->getUserPreset(sourcePresetUuid, preset, found, storeError) && found)
                    sourceName = preset.name;
            }
        }
        if (sourceName.empty())
            sourceName = sourcePresetUuid;
        return createAndPushEditor(game, sourcePresetUuid, sourceName, launcherLabel,
                                   optionSetJson, error, nullptr);
    }
} // namespace OptionEditor
