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
#include "SystemCommand.h"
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
                return _("USER GAME");
            case LaunchPresets::PresetSource::DeviceGameDefault:
                return _("DEVICE GAME");
            case LaunchPresets::PresetSource::UserSystemDefault:
                return _("USER SYSTEM");
            case LaunchPresets::PresetSource::DeviceSystemDefault:
                return _("DEVICE SYSTEM");
        }
        return _("UNKNOWN");
    }

    std::string kindDisplayName(const LaunchPresets::PickerPresetKind kind)
    {
        switch (kind) {
            case LaunchPresets::PickerPresetKind::Device:
                return _("DEVICE");
            case LaunchPresets::PickerPresetKind::User:
                return _("USER");
            case LaunchPresets::PickerPresetKind::Naked:
                return _("COMMAND");
            case LaunchPresets::PickerPresetKind::AdHoc:
                return _("AD-HOC");
        }
        return _("UNKNOWN");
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
        if (preset.classification == Configurator::Classification::Incompatible) {
            label += " [" + std::string {_("INCOMPATIBLE")};
            if (!preset.classificationReason.empty())
                label += ": " + preset.classificationReason;
            label += "]";
        }
        return label;
    }

    // Discard key and controller press events queued while the blocking configurator
    // classification ran. Pump first so events that arrived in the OS/evdev queue while the main
    // thread was blocked are pulled into SDL's queue before flushing; SDL only delivers events on
    // the next poll, which would otherwise activate a picker row that was not yet presented when
    // the press was made. Release events are kept so a held input still produces its matching
    // release once the picker is presented.
    void dropPendingInputEvents()
    {
        SDL_PumpEvents();
        SDL_FlushEvent(SDL_KEYDOWN);
        SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_JOYBUTTONDOWN);
        SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERBUTTONDOWN);
    }
} // namespace

GuiLaunchPresets::GuiLaunchPresets(FileData* game)
    : mMenu {_("LAUNCH PRESETS")}
    , mRows {mMenu}
    , mGame {game}
    , mAlive {std::make_shared<bool>(true)}
{
    addChild(&mMenu);
    mMenu.addButton(_("BACK"), _("back"), [this, alive = mAlive] {
        if (alive == nullptr || !*alive)
            return;
        if (mScreen == Screen::Actions) {
            queueAction([this] { showPresets(mSelectedUuid); });
        }
        else {
            close();
        }
    });

    SystemData* gameSystem {game != nullptr && game->getType() == GAME ?
                                game->getSourceFileData()->getSystem() :
                                nullptr};
    SystemEnvironmentData* envData {gameSystem != nullptr ? gameSystem->getSystemEnvData() :
                                                            nullptr};
    if (gameSystem != nullptr && envData != nullptr) {
        mSystem = gameSystem->getName();
        mCommands = envData->mLaunchCommands;
        const auto key {ProfileRecordKey::fromRootPath(mSystem, ProfileRecordType::game,
                                                       envData->mStartPath, game->getPath())};
        if (key)
            mGameKey = key->path();
    }
    mStore = ProfileMode::presetStore();
    mLaunchOnly = LaunchPresets::pickerLaunchOnly(UIModeController::getInstance()->isUIModeKid(),
                                                  ProfileRbac::current());

    const LaunchCommand* integrated {
        gameSystem != nullptr && envData != nullptr ?
            SystemCommands::findIntegratedCommand(envData->mLaunchCommands, mSystem) :
            nullptr};
    if (integrated != nullptr) {
        std::string deviceError;
        if (!mDevices.loadSystem(mClient, integrated->command, mSystem, deviceError)) {
            LOG(LogWarning) << "Cannot load device presets: " << deviceError;
        }
    }
    std::string defaultsError;
    if (!mDevices.loadLaunchDefaultsFile(LaunchPresets::DevicePresets::defaultLaunchDefaultsPath(),
                                         defaultsError)) {
        LOG(LogWarning) << "Cannot load launch defaults: " << defaultsError;
    }
    ViewController::getInstance()->refreshAdHocMarkers();

    if (!loadStructure()) {
        mLoading = false;
        LOG(LogWarning) << "Could not load launch presets: " << mModelError;
        deferMessage(_("THE LAUNCH PRESETS COULD NOT BE LOADED"));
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

void GuiLaunchPresets::showMessage(const std::string& title, const std::string& detail)
{
    if (mWindow == nullptr)
        return;
    std::string message {title};
    if (!detail.empty())
        message += "\n\n" + detail;
    mWindow->pushGui(new GuiMsgBox(message));
}

void GuiLaunchPresets::deferMessage(const std::string& title, const std::string& detail)
{
    mWindow->defer([this, alive = mAlive, title, detail] {
        if (alive != nullptr && *alive)
            showMessage(title, detail);
    });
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
    const bool loaded {
        mPicker.load(mSystem, mGameKey, mCommands, mDevices, mStore, mClient, error)};
    // Classification blocks on the configurator; discard presses that queued in the meantime so
    // they cannot activate a row or action after the rebuilt menu is presented.
    dropPendingInputEvents();
    if (!loaded) {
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
        LOG(LogWarning) << "Could not classify launch presets: " << mModelError;
        showMessage(_("THE LAUNCH PRESETS COULD NOT BE CLASSIFIED"), mModelError);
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

void GuiLaunchPresets::addTextRow(const std::string& label,
                                  const bool enabled,
                                  const std::string& key,
                                  const std::function<void()>& action)
{
    ComponentListRow row;
    auto labelText {std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary, ALIGN_LEFT)};
    if (enabled) {
        labelText->setSelectable(true);
    }
    else {
        labelText->setOpacity(DISABLED_OPACITY);
        labelText->setEnabled(false);
    }
    row.addElement(labelText, true);
    if (enabled && action)
        row.makeAcceptInputHandler(action);
    mRows.addRow(row, key);
}

void GuiLaunchPresets::rebuildRows(const std::string& focusKey)
{
    mRows.beginRebuild(focusKey);

    const std::shared_ptr<Font> titleFont {
        Font::get(FONT_SIZE_LARGE * Utils::Localization::sMenuTitleScaleFactor)};
    if (mScreen == Screen::Presets) {
        mMenu.setTitle(mLoading ? _("OPENING LAUNCH PRESETS") : _("LAUNCH PRESETS"), titleFont);
        if (mPicker.presets().empty()) {
            addTextRow(ViewController::EXCLAMATION_CHAR + " " +
                           std::string {_("NO LAUNCH PRESETS DEFINED")},
                       false, "empty", nullptr);
        }
        for (const LaunchPresets::PickerPreset& preset : mPicker.presets()) {
            const std::string uuid {preset.uuid};
            const bool incompatible {preset.classification ==
                                     Configurator::Classification::Incompatible};
            ComponentListRow row;
            auto labelText {std::make_shared<TextComponent>(presetDisplayLabel(preset),
                                                            Font::get(FONT_SIZE_MEDIUM),
                                                            mMenuColorPrimary, ALIGN_LEFT)};
            labelText->setSelectable(true);
            if (incompatible)
                labelText->setOpacity(DISABLED_OPACITY);
            row.addElement(labelText, true);
            row.makeAcceptInputHandler(
                [this, uuid] { queueAction([this, uuid] { showActions(uuid); }); });
            mRows.addRow(row, "preset:" + uuid);
        }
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
            // Back is provided by the menu footer.
            if (action.kind == LaunchPresets::PickerActionKind::Back)
                continue;
            std::string label {actionLabel(action.kind)};
            if (!action.enabled && !action.reason.empty())
                label += " [" + action.reason + "]";
            const LaunchPresets::PickerActionKind kind {action.kind};
            const std::string uuid {selected->uuid};
            addTextRow(label, action.enabled,
                       "action:" + std::string {LaunchPresets::pickerActionName(kind)},
                       [this, kind, uuid] {
                           queueAction([this, kind, uuid] { executeAction(kind, uuid); });
                       });
        }
    }

    mRows.finishRebuild(*this);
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
    // Callers may pass mSelectedUuid itself, so copy the focus target before clearing it.
    const std::string focusPreset {focusPresetUuid};
    mScreen = Screen::Presets;
    mSelectedUuid.clear();
    const std::string focusKey {focusPreset.empty() ? std::string {} : "preset:" + focusPreset};
    rebuildRows(focusKey);
}

bool GuiLaunchPresets::canManagePresets() const
{
    return !mLaunchOnly && !UIModeController::getInstance()->isUIModeKid() &&
           ProfileRbac::canManageOwnSettings(ProfileRbac::current());
}

void GuiLaunchPresets::queueAction(std::function<void()> action)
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

void GuiLaunchPresets::close()
{
    queueAction([this] {
        Window* window {mWindow};
        delete this;
        if (window->getGuiStackSize() <= 1)
            ViewController::getInstance()->startViewVideos();
    });
}

void GuiLaunchPresets::refreshGamelist()
{
    if (mGame != nullptr)
        ViewController::getInstance()->refreshAdHocGameViews(mGame);
}

void GuiLaunchPresets::refreshAfterPresetSaved()
{
    if (!reloadModel()) {
        LOG(LogWarning) << "Could not refresh launch presets after saving: " << mModelError;
        return;
    }
    rebuildRows();
}

void GuiLaunchPresets::launchPreset(const LaunchPresets::PickerPreset& preset)
{
    FileData* game {mGame};
    Window* window {mWindow};
    const bool useSelection {preset.integrated &&
                             preset.kind != LaunchPresets::PickerPresetKind::Naked};
    FileData::LaunchSelection selection;
    if (useSelection) {
        selection.adHoc = preset.adHocDefault;
        selection.editedAdHoc = false;
        selection.launcherLabel = preset.launcherLabel;
        selection.presetUuid = preset.uuid;
        selection.optionSetJson = preset.optionSetJson;
    }
    const std::string label {preset.launcherLabel};
    // Close the picker and anything above the base view before the launch hand-off. Nothing from
    // this stack may be alive across the DEINIT_ON_LAUNCH window deinit/init.
    while (window->getGuiStackSize() > 1)
        delete window->peekGui();
    if (useSelection)
        ViewController::getInstance()->launchGameWithSelection(game, selection);
    else
        ViewController::getInstance()->launchGameWithPreset(game, label);
}

void GuiLaunchPresets::configurePreset(const LaunchPresets::PickerPreset& preset)
{
    const auto alive {mAlive};
    const std::function<void()> onPresetSaved {[this, alive] {
        if (alive == nullptr || !*alive)
            return;
        mWindow->defer([this, alive] {
            if (alive != nullptr && *alive)
                refreshAfterPresetSaved();
        });
    }};
    std::string error;
    const bool opened {preset.adHocDefault ?
                           OptionEditor::openAdHoc(mGame, preset.uuid, preset.launcherLabel,
                                                   preset.optionSetJson, error, nullptr,
                                                   onPresetSaved) :
                           OptionEditor::open(mGame, preset.uuid, error, nullptr, onPresetSaved)};
    if (!opened && !error.empty()) {
        LOG(LogWarning) << "Could not open the option editor: " << error;
    }
}

bool GuiLaunchPresets::mutatePreset(const LaunchPresets::PickerActionKind kind,
                                    const LaunchPresets::PickerPreset& preset,
                                    std::string& error)
{
    switch (kind) {
        case LaunchPresets::PickerActionKind::SetGameDefault:
            return mPicker.setGameDefault(*mStore, preset, error);
        case LaunchPresets::PickerActionKind::UnsetGameDefault:
            return mPicker.unsetGameDefault(*mStore, error);
        case LaunchPresets::PickerActionKind::SetSystemDefault:
            return mPicker.setSystemDefault(*mStore, preset, error);
        case LaunchPresets::PickerActionKind::UnsetSystemDefault:
            return mPicker.unsetSystemDefault(*mStore, error);
        case LaunchPresets::PickerActionKind::Launch:
        case LaunchPresets::PickerActionKind::Configure:
        case LaunchPresets::PickerActionKind::Delete:
        case LaunchPresets::PickerActionKind::Back:
            return false;
    }
    return false;
}

void GuiLaunchPresets::confirmDeletePreset(const LaunchPresets::PickerPreset& preset)
{
    const std::string prompt {
        std::string {_("DELETE PRESET?")} + "\n\n" + preset.name + "\n\n" +
        _("THIS ALSO CLEARS ANY GAME OR SYSTEM DEFAULT THAT USES THE PRESET.")};
    auto* box = new GuiMsgBox(
        prompt, _("DELETE"),
        [this, alive = mAlive, preset] {
            if (alive == nullptr || !*alive || !canManagePresets())
                return;
            queueAction([this, preset] { deletePreset(preset); });
        },
        _("CANCEL"));
    box->setButtonDestructive(0);
    mWindow->pushGui(box);
}

void GuiLaunchPresets::deletePreset(const LaunchPresets::PickerPreset& preset)
{
    if (mStore == nullptr) {
        showMessage(_("THE PROFILE PRESET STORE IS NOT AVAILABLE"));
        return;
    }
    std::string error;
    if (!mPicker.deleteUserPreset(*mStore, preset, error)) {
        LOG(LogWarning) << "Could not delete the user preset: " << error;
        showMessage(_("THE PRESET COULD NOT BE DELETED"));
        return;
    }
    refreshGamelist();
    if (!reloadModel()) {
        LOG(LogWarning) << "Could not reload launch presets: " << mModelError;
        showMessage(_("THE LAUNCH PRESETS COULD NOT BE RELOADED"), mModelError);
        return;
    }
    mScreen = Screen::Presets;
    mSelectedUuid.clear();
    rebuildRows();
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
            close();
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
        launchPreset(selected);
        return;
    }
    if (kind == LaunchPresets::PickerActionKind::Configure) {
        configurePreset(selected);
        return;
    }
    if (!canManagePresets())
        return;
    if (kind == LaunchPresets::PickerActionKind::Delete) {
        confirmDeletePreset(selected);
        return;
    }
    if (mStore == nullptr) {
        showMessage(_("THE PROFILE PRESET STORE IS NOT AVAILABLE"));
        return;
    }

    std::string error;
    if (!mutatePreset(kind, selected, error)) {
        LOG(LogWarning) << "Could not update the launch preset default: " << error;
        if (kind == LaunchPresets::PickerActionKind::SetGameDefault)
            showMessage(_("THE GAME DEFAULT COULD NOT BE SET"));
        else if (kind == LaunchPresets::PickerActionKind::UnsetGameDefault)
            showMessage(_("THE GAME DEFAULT COULD NOT BE UNSET"));
        else if (kind == LaunchPresets::PickerActionKind::SetSystemDefault)
            showMessage(_("THE SYSTEM DEFAULT COULD NOT BE SET"));
        else if (kind == LaunchPresets::PickerActionKind::UnsetSystemDefault)
            showMessage(_("THE SYSTEM DEFAULT COULD NOT BE UNSET"));
        else
            showMessage(_("THE LAUNCH PRESET DEFAULT COULD NOT BE UPDATED"));
        return;
    }
    if (kind == LaunchPresets::PickerActionKind::SetGameDefault ||
        kind == LaunchPresets::PickerActionKind::UnsetGameDefault)
        refreshGamelist();
    if (!reloadModel()) {
        LOG(LogWarning) << "Could not reload launch presets: " << mModelError;
        showMessage(_("THE LAUNCH PRESETS COULD NOT BE RELOADED"), mModelError);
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
            queueAction([this] { showPresets(mSelectedUuid); });
        }
        else {
            close();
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
                 ",kind=" + LaunchPresets::pickerPresetKindName(preset.kind) + ",classification=" +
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
                state +=
                    " action[name=" + std::string {LaunchPresets::pickerActionName(action.kind)} +
                    ",enabled=" + (action.enabled ? "1" : "0") + ",reason=" + action.reason + "]";
            }
        }
    }
    return state;
}
