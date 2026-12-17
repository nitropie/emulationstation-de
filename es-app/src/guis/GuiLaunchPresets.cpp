//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiLaunchPresets.cpp
//
//  User interface to select a launch preset (device, user or naked command) when launching a
//  game. This replaces the old label-only picker.
//

#include "guis/GuiLaunchPresets.h"

#include "FileData.h"
#include "Log.h"
#include "SystemData.h"
#include "UIModeController.h"
#include "Window.h"
#include "components/TextComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiOptionEditor.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileRecordKey.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"

#include <SDL2/SDL_events.h>

#include <algorithm>
#include <utility>

namespace
{
    std::string sourceDisplayName(const LaunchPresets::PresetSource source)
    {
        switch (source) {
            case LaunchPresets::PresetSource::UserGameDefault:
                return "USER GAME";
            case LaunchPresets::PresetSource::DeviceGameDefault:
                return "DEVICE GAME";
            case LaunchPresets::PresetSource::UserSystemDefault:
                return "USER SYSTEM";
            case LaunchPresets::PresetSource::DeviceSystemDefault:
                return "DEVICE SYSTEM";
        }
        return "UNKNOWN";
    }

    std::string kindDisplayName(const LaunchPresets::PickerPresetKind kind)
    {
        switch (kind) {
            case LaunchPresets::PickerPresetKind::Device:
                return "DEVICE";
            case LaunchPresets::PickerPresetKind::User:
                return "USER";
            case LaunchPresets::PickerPresetKind::Naked:
                return "COMMAND";
            case LaunchPresets::PickerPresetKind::AdHoc:
                return std::string {_("AD-HOC")};
        }
        return "UNKNOWN";
    }

    std::string actionLabel(const LaunchPresets::PickerActionKind kind)
    {
        switch (kind) {
            case LaunchPresets::PickerActionKind::Launch:
                return _("LAUNCH");
            case LaunchPresets::PickerActionKind::Configure:
                return _("CONFIGURE");
            case LaunchPresets::PickerActionKind::SetGameDefault:
                return _("SET AS GAME DEFAULT");
            case LaunchPresets::PickerActionKind::UnsetGameDefault:
                return _("UNSET GAME DEFAULT");
            case LaunchPresets::PickerActionKind::SetSystemDefault:
                return _("SET AS SYSTEM DEFAULT");
            case LaunchPresets::PickerActionKind::UnsetSystemDefault:
                return _("UNSET SYSTEM DEFAULT");
            case LaunchPresets::PickerActionKind::Delete:
                return _("DELETE PRESET");
            case LaunchPresets::PickerActionKind::Back:
                return _("BACK");
        }
        return "";
    }

    std::string presetDisplayLabel(const LaunchPresets::PickerPreset& preset)
    {
        std::string label {preset.name};
        label += " [" + kindDisplayName(preset.kind) + "]";
        if (preset.effective) {
            label += " [" + std::string {_("EFFECTIVE")} + ": " +
                     sourceDisplayName(preset.effectiveSource) + "]";
            if (preset.adHocEffective)
                label += " [" + std::string {_("AD-HOC")} + "]";
        }
        if (preset.classification == Configurator::Classification::Incompatible)
            label += " [" + std::string {_("INCOMPATIBLE")} + "]";
        return label;
    }

    // Discard key and controller input queued while the blocking configurator classification
    // ran. Pump first so events that arrived in the OS/evdev queue while the main thread was
    // blocked are pulled into SDL's queue before flushing; SDL only delivers events on the next
    // poll, which would otherwise activate a picker row that was not yet presented when the
    // press was made.
    void dropPendingInputEvents()
    {
        SDL_PumpEvents();
        SDL_FlushEvents(SDL_KEYDOWN, SDL_KEYUP);
        SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_JOYBUTTONUP);
        SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERBUTTONUP);
    }
} // namespace

GuiLaunchPresets::GuiLaunchPresets(FileData* game)
    : mWindow {Window::getInstance()}
    , mMenu {_("LAUNCH PRESETS")}
    , mGame {game}
    , mAlive {std::make_shared<bool>(true)}
{
    addChild(&mMenu);

    SystemData* gameSystem {
        game != nullptr && game->getType() == GAME ?
            game->getSourceFileData()->getSystem() :
            nullptr};
    SystemEnvironmentData* envData {
        gameSystem != nullptr ? gameSystem->getSystemEnvData() : nullptr};
    if (gameSystem != nullptr && envData != nullptr) {
        mSystem = gameSystem->getName();
        mCommands = envData->mLaunchCommands;
        const auto key {ProfileRecordKey::fromRootPath(
            mSystem, ProfileRecordType::game, envData->mStartPath, game->getPath())};
        if (key)
            mGameKey = key->path();
    }
    mStore = ProfileMode::presetStore();
    mLaunchOnly = LaunchPresets::pickerLaunchOnly(
        UIModeController::getInstance()->isUIModeKid(), ProfileRbac::current());

    Configurator::Client::clearDescriptorCache();
    std::string deviceError;
    if (!mDevices.loadFile(LaunchPresets::DevicePresetReader::defaultPresetsPath(), deviceError)) {
        LOG(LogWarning) << "Cannot load device launch presets: " << deviceError;
    }
    std::string defaultsError;
    if (!mDevices.loadLaunchDefaultsFile(
            LaunchPresets::DevicePresetReader::defaultLaunchDefaultsPath(), defaultsError)) {
        LOG(LogWarning) << "Cannot load launch defaults: " << defaultsError;
    }
    ViewController::getInstance()->refreshAdHocMarkers();

    if (!loadStructure()) {
        mLoading = false;
        showMessage(mModelError.empty() ? std::string {_("NO LAUNCH PRESETS DEFINED")} : mModelError);
    }
    else {
        mLoading = true;
        mLoadDelayFrames = 1;
    }
    rebuildRows();
}

GuiLaunchPresets::~GuiLaunchPresets()
{
    if (mAlive != nullptr)
        *mAlive = false;
}

void GuiLaunchPresets::showMessage(const std::string& message)
{
    if (mWindow != nullptr)
        mWindow->pushGui(new GuiMsgBox(message));
}

bool GuiLaunchPresets::loadStructure()
{
    std::string error;
    if (mSystem.empty() || mGameKey.empty()) {
        mModelError = "the game system or game key is not available";
        return false;
    }
    if (!mPicker.loadStructure(mSystem, mGameKey, mCommands, mDevices, mStore, error)) {
        mModelError = error;
        return false;
    }
    mModelError.clear();
    return true;
}

bool GuiLaunchPresets::reloadModel()
{
    std::string error;
    if (mSystem.empty() || mGameKey.empty()) {
        mModelError = "the game system or game key is not available";
        return false;
    }
    if (!mPicker.load(mSystem, mGameKey, mCommands, mDevices, mStore, mClient, error)) {
        mModelError = error;
        return false;
    }
    mModelError.clear();
    return true;
}

void GuiLaunchPresets::finishLoading()
{
    std::string error;
    const bool classified {mPicker.classify(mCommands, mDevices, mStore, mClient, error)};
    dropPendingInputEvents();
    mLoading = false;
    if (!classified) {
        mModelError = error;
        showMessage(mModelError.empty() ? std::string {_("NO LAUNCH PRESETS DEFINED")} : mModelError);
    }
    else {
        mModelError.clear();
    }
    rebuildRows();
}

void GuiLaunchPresets::update(int deltaTime)
{
    if (mLoading) {
        if (mLoadDelayFrames > 0) {
            --mLoadDelayFrames;
        }
        else {
            finishLoading();
        }
    }
    GuiComponent::update(deltaTime);
}

void GuiLaunchPresets::refreshLayout()
{
    // Window owns this top-level component's position, origin and scale while the menu opening
    // effect runs; only the menu is laid out here.
    const float screenWidth {Renderer::getScreenWidth()};
    const float screenHeight {Renderer::getScreenHeight()};
    setSize(screenWidth, screenHeight);

    const float wantedWidth {
        std::min(screenWidth * 0.90f, std::max(mMenu.getSize().x, screenHeight * 1.35f))};
    if (mMenu.getSize().x < wantedWidth)
        mMenu.setSize(wantedWidth, mMenu.getSize().y);

    mMenu.setPosition((screenWidth - mMenu.getSize().x) / 2.0f, screenHeight * 0.13f);
}

void GuiLaunchPresets::rebuildRows(const std::string& focusKey)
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
    const auto addTextRow = [this, &addRow](const std::string& label,
                                            const bool enabled,
                                            const std::string& key,
                                            const std::function<void()>& action) {
        ComponentListRow row;
        auto labelText {std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                        mMenuColorPrimary, ALIGN_LEFT)};
        labelText->setSelectable(true);
        if (!enabled) {
            labelText->setOpacity(DISABLED_OPACITY);
            labelText->setEnabled(false);
        }
        row.addElement(labelText, true);
        if (enabled && action)
            row.makeAcceptInputHandler(action);
        addRow(row, key);
    };

    const std::shared_ptr<Font> titleFont {
        Font::get(FONT_SIZE_LARGE * Utils::Localization::sMenuTitleScaleFactor)};
    if (mScreen == Screen::Presets) {
        mMenu.setTitle(mLoading ? _("Opening launch presets...") : _("LAUNCH PRESETS"), titleFont);
        if (mPicker.presets().empty()) {
            addTextRow(ViewController::EXCLAMATION_CHAR + " " +
                           std::string {_("NO LAUNCH PRESETS DEFINED")},
                       false, "empty", nullptr);
        }
        for (const LaunchPresets::PickerPreset& preset : mPicker.presets()) {
            const std::string uuid {preset.uuid};
            const bool incompatible {
                preset.classification == Configurator::Classification::Incompatible};
            ComponentListRow row;
            auto labelText {std::make_shared<TextComponent>(
                presetDisplayLabel(preset), Font::get(FONT_SIZE_MEDIUM), mMenuColorPrimary,
                ALIGN_LEFT)};
            labelText->setSelectable(true);
            if (incompatible)
                labelText->setOpacity(DISABLED_OPACITY);
            row.addElement(labelText, true);
            row.makeAcceptInputHandler([this, alive = mAlive, uuid] {
                if (alive == nullptr || !*alive)
                    return;
                mWindow->defer([this, alive, uuid] {
                    if (alive != nullptr && *alive)
                        showActions(uuid);
                });
            });
            addRow(row, "preset:" + uuid);
        }
        addTextRow(_("BACK"), true, "back", [this] { delete this; });
    }
    else {
        const LaunchPresets::PickerPreset* selected {mPicker.findPreset(mSelectedUuid)};
        if (selected == nullptr) {
            mScreen = Screen::Presets;
            mSelectedUuid.clear();
            rebuildRows();
            return;
        }
        mMenu.setTitle(_("PRESET ACTIONS") + ": " + selected->name, titleFont);
        const std::vector<LaunchPresets::PickerAction> actions {
            mPicker.actions(*selected, mLaunchOnly)};
        for (const LaunchPresets::PickerAction& action : actions) {
            std::string label {actionLabel(action.kind)};
            if (!action.enabled && !action.reason.empty())
                label += " [" + action.reason + "]";
            const LaunchPresets::PickerActionKind kind {action.kind};
            const std::string uuid {selected->uuid};
            addTextRow(label, action.enabled, "action:" + std::string {
                LaunchPresets::pickerActionName(kind)},
                       [this, alive = mAlive, kind, uuid] {
                           if (alive == nullptr || !*alive)
                               return;
                           mWindow->defer([this, alive, kind, uuid] {
                               if (alive != nullptr && *alive)
                                   executeAction(kind, uuid);
                           });
                       });
        }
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

void GuiLaunchPresets::showActions(const std::string& presetUuid)
{
    if (mPicker.findPreset(presetUuid) == nullptr)
        return;
    mScreen = Screen::Actions;
    mSelectedUuid = presetUuid;
    rebuildRows();
}

void GuiLaunchPresets::showPresets(const std::string& focusPresetUuid)
{
    mScreen = Screen::Presets;
    mSelectedUuid.clear();
    const std::string focusKey {
        focusPresetUuid.empty() ? std::string {} : "preset:" + focusPresetUuid};
    rebuildRows(focusKey);
}

void GuiLaunchPresets::executeAction(const LaunchPresets::PickerActionKind kind,
                                     const std::string& presetUuid)
{
    const LaunchPresets::PickerPreset* preset {mPicker.findPreset(presetUuid)};
    if (preset == nullptr)
        return;
    if (kind == LaunchPresets::PickerActionKind::Back) {
        if (mScreen == Screen::Actions)
            showPresets(presetUuid);
        else
            delete this;
        return;
    }

    const std::vector<LaunchPresets::PickerAction> actions {mPicker.actions(*preset, mLaunchOnly)};
    bool allowed {false};
    for (const LaunchPresets::PickerAction& action : actions) {
        if (action.kind == kind && action.enabled) {
            allowed = true;
            break;
        }
    }
    if (!allowed)
        return;

    const LaunchPresets::PickerPreset selected {*preset};
    if (kind == LaunchPresets::PickerActionKind::Launch) {
        FileData* game {mGame};
        Window* window {mWindow};
        const bool useSelection {
            selected.integrated && selected.kind != LaunchPresets::PickerPresetKind::Naked};
        FileData::LaunchSelection selection;
        if (useSelection) {
            selection.adHoc = selected.adHocDefault;
            selection.editedAdHoc = false;
            selection.launcherLabel = selected.launcherLabel;
            selection.presetUuid = selected.uuid;
            selection.optionSetJson = selected.optionSetJson;
        }
        const std::string label {selected.launcherLabel};
        // Close the picker and anything above the base view before the launch hand-off. Nothing
        // from this stack may be alive across the DEINIT_ON_LAUNCH window deinit/init.
        while (window->getGuiStackSize() > 1)
            delete window->peekGui();
        if (useSelection)
            ViewController::getInstance()->launchGameWithSelection(game, selection);
        else
            ViewController::getInstance()->launchGameWithPreset(game, label);
        return;
    }
    if (kind == LaunchPresets::PickerActionKind::Configure) {
        std::string error;
        const bool opened {selected.adHocDefault ?
                               OptionEditor::openAdHoc(mGame, selected.uuid, selected.launcherLabel,
                                                       selected.optionSetJson, error) :
                               OptionEditor::open(mGame, selected.uuid, error)};
        if (!opened && !error.empty()) {
            LOG(LogWarning) << "Could not open the option editor: " << error;
        }
        return;
    }

    if (mStore == nullptr) {
        showMessage(_("THE PROFILE PRESET STORE IS NOT AVAILABLE"));
        return;
    }
    const auto refreshGamelist = [this] {
        if (mGame != nullptr)
            ViewController::getInstance()->refreshAdHocGameViews(mGame);
    };
    std::string error;
    switch (kind) {
        case LaunchPresets::PickerActionKind::SetGameDefault:
            if (!mPicker.setGameDefault(*mStore, selected, error)) {
                showMessage(error);
                return;
            }
            refreshGamelist();
            break;
        case LaunchPresets::PickerActionKind::UnsetGameDefault:
            if (!mPicker.unsetGameDefault(*mStore, error)) {
                showMessage(error);
                return;
            }
            refreshGamelist();
            break;
        case LaunchPresets::PickerActionKind::SetSystemDefault:
            if (!mPicker.setSystemDefault(*mStore, selected, error)) {
                showMessage(error);
                return;
            }
            break;
        case LaunchPresets::PickerActionKind::UnsetSystemDefault:
            if (!mPicker.unsetSystemDefault(*mStore, error)) {
                showMessage(error);
                return;
            }
            break;
        case LaunchPresets::PickerActionKind::Delete:
            if (!mPicker.deleteUserPreset(*mStore, selected, error)) {
                showMessage(error);
                return;
            }
            refreshGamelist();
            if (!reloadModel()) {
                showMessage(mModelError);
                return;
            }
            mScreen = Screen::Presets;
            mSelectedUuid.clear();
            rebuildRows();
            return;
        case LaunchPresets::PickerActionKind::Launch:
        case LaunchPresets::PickerActionKind::Configure:
        case LaunchPresets::PickerActionKind::Back:
            return;
    }

    if (!reloadModel()) {
        showMessage(mModelError);
        return;
    }
    rebuildRows();
}

bool GuiLaunchPresets::input(InputConfig* config, Input input)
{
    if (mLoading)
        return true;

    if (input.value != 0 && config->isMappedTo("b", input)) {
        if (mScreen == Screen::Actions) {
            mWindow->defer([this, alive = mAlive] {
                if (alive != nullptr && *alive)
                    showPresets();
            });
        }
        else {
            delete this;
        }
        return true;
    }
    return GuiComponent::input(config, input);
}

std::vector<HelpPrompt> GuiLaunchPresets::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts {mMenu.getHelpPrompts()};
    prompts.push_back(HelpPrompt("b", _("back")));
    return prompts;
}

std::string GuiLaunchPresets::sceneState() const
{
    std::string state {"launch-presets"};
    if (mLoading)
        state += " loading=1";
    state += " screen=" + std::string {mScreen == Screen::Actions ? "actions" : "presets"} +
             " system=" + mSystem + " launchOnly=" + (mLaunchOnly ? "1" : "0");
    if (mScreen == Screen::Actions)
        state += " selected=" + mSelectedUuid;
    for (const LaunchPresets::PickerPreset& preset : mPicker.presets()) {
        state += " preset[uuid=" + preset.uuid + ",name=" + preset.name +
                 ",kind=" + LaunchPresets::pickerPresetKindName(preset.kind) +
                 ",classification=" +
                 std::string {Configurator::classificationName(preset.classification)} +
                 ",effective=" + (preset.effective ? "1" : "0") + ",source=" +
                 (preset.effective && preset.effectiveSourceSet ?
                      LaunchPresets::presetSourceName(preset.effectiveSource) :
                      "none") +
                 ",userGameDefault=" + (preset.userGameDefault ? "1" : "0") +
                 ",userSystemDefault=" + (preset.userSystemDefault ? "1" : "0") +
                 ",integrated=" + (preset.integrated ? "1" : "0") +
                 ",reason=" + preset.classificationReason + "]";
    }
    if (mScreen == Screen::Actions) {
        if (const LaunchPresets::PickerPreset* selected {mPicker.findPreset(mSelectedUuid)}) {
            for (const LaunchPresets::PickerAction& action :
                 mPicker.actions(*selected, mLaunchOnly)) {
                state += " action[name=" +
                         std::string {LaunchPresets::pickerActionName(action.kind)} +
                         ",enabled=" + (action.enabled ? "1" : "0") +
                         ",reason=" + action.reason + "]";
            }
        }
    }
    return state;
}
