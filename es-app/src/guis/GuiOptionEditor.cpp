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
#include "guis/GuiMsgBox.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"
#include "profiles/LaunchExecution.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/ProfileRecordKey.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"

#include <algorithm>
#include <utility>

namespace
{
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

    struct EditorTarget {
        SystemData* gameSystem {nullptr};
        SystemEnvironmentData* envData {nullptr};
        std::string system;
        std::string launcherPrefix;
        std::string resolvedLauncherLabel;
        std::string gameKey;
    };

    bool resolveEditorTarget(FileData* game,
                             const std::string& launcherLabel,
                             EditorTarget& target,
                             std::string& error)
    {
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
        SystemEnvironmentData* envData {gameSystem->getSystemEnvData()};
        const LaunchCommand* integrated {
            SystemCommands::findIntegratedCommand(envData->mLaunchCommands, system, launcherLabel)};
        if (integrated == nullptr) {
            error = "system \"" + system + "\" has no integrated launcher";
            showMessage(_("OPTION EDITOR"),
                        _("NO INTEGRATED LAUNCHER IS CONFIGURED FOR THIS SYSTEM"));
            return false;
        }
        target.gameSystem = gameSystem;
        target.envData = envData;
        target.system = system;
        target.launcherPrefix = integrated->command;
        target.resolvedLauncherLabel = launcherLabel.empty() ? integrated->label : launcherLabel;
        if (const auto key {game->profileRecordKey()})
            target.gameKey = key->path();
        return true;
    }
} // namespace

GuiOptionEditor::GuiOptionEditor(LoadRequest request,
                                 ProfilePresets::Store* store,
                                 std::function<void(const std::string&)> onLaunch,
                                 std::function<void()> onPresetSaved)
    : mMenu {_("OPENING OPTION EDITOR")}
    , mRows {mMenu}
    , mStore {store}
    , mOnLaunch {std::move(onLaunch)}
    , mOnPresetSaved {std::move(onPresetSaved)}
    , mAlive {std::make_shared<bool>(true)}
    , mLoading {true}
    , mRepairMode {request.repairMode}
    , mAdHocSource {request.adHocSource}
    , mGameKey {std::move(request.gameKey)}
    , mGame {request.game}
    , mSystem {std::move(request.system)}
    , mLauncherPrefix {std::move(request.launcherPrefix)}
    , mResolvedLauncherLabel {std::move(request.resolvedLauncherLabel)}
    , mSourceUuid {std::move(request.sourceUuid)}
    , mSourceName {std::move(request.sourceName)}
    , mLauncherLabel {std::move(request.launcherLabel)}
    , mOptionSetJson {std::move(request.optionSetJson)}
    , mPresetIdentifier {std::move(request.presetIdentifier)}
    , mLookupDevicePreset {request.lookupDevicePreset}
    , mLookupSourceName {request.lookupSourceName}
    , mRunner {&Configurator::Runner::shared()}
    , mConsumer {mRunner->createConsumer()}
{
    addChild(&mMenu);
    syncFooterButtons();
    mTicket = mRunner->begin(mConsumer);
    if (!mTicket) {
        finishLoadError(_("OPTION EDITOR"), "the configurator runner is not available");
        return;
    }
    startLoad();
    rebuildRows("");
}

GuiOptionEditor::~GuiOptionEditor()
{
    if (mAlive != nullptr)
        *mAlive = false;
    cancelPending();
    if (mRunner != nullptr && mConsumer != 0) {
        mRunner->releaseConsumer(mConsumer);
        mConsumer = 0;
    }
}

void GuiOptionEditor::cancelPending()
{
    if (mRunner != nullptr && mConsumer != 0)
        mRunner->cancel(mConsumer);
    mTicket = Configurator::Runner::Ticket {};
}

void GuiOptionEditor::startLoad()
{
    if (mLookupDevicePreset || mLookupSourceName) {
        Configurator::CallRequest request;
        request.kind = Configurator::CallKind::Presets;
        request.launcherPrefix = mLauncherPrefix;
        request.system = mSystem;
        const auto alive {mAlive};
        const Configurator::Runner::Ticket ticket {mTicket};
        const bool submitted {
            mRunner->submit(ticket, std::move(request),
                            [this, alive, ticket](const Configurator::CallResult& result) {
                                if (alive == nullptr || !*alive || mTicket.epoch != ticket.epoch)
                                    return;
                                handlePresetsResult(result);
                            })};
        if (!submitted)
            finishLoadError(_("OPTION EDITOR"),
                            "the configurator runner could not start the presets call");
        return;
    }
    startOptionsRequest();
}

void GuiOptionEditor::handlePresetsResult(const Configurator::CallResult& result)
{
    if (mLookupSourceName) {
        if (result.kind == Configurator::CallKind::Presets && result.ok &&
            result.presets.has_value()) {
            LaunchPresets::DevicePresets devices;
            std::string deviceError;
            if (devices.setDocument(*result.presets, deviceError)) {
                if (const Configurator::Preset* source {
                        devices.findPreset(mSystem, mPresetIdentifier)}) {
                    mSourceName = source->name;
                }
            }
            else {
                LOG(LogWarning) << "Cannot load device presets: " << deviceError;
            }
        }
        else {
            LOG(LogWarning) << "Cannot load device presets: " << result.error.describe();
        }
        startOptionsRequest();
        return;
    }
    if (result.kind != Configurator::CallKind::Presets || !result.ok ||
        !result.presets.has_value()) {
        finishLoadError(_("OPTION EDITOR"), withDetail(_("THE LAUNCH PRESETS COULD NOT BE LOADED"),
                                                       result.error.describe()));
        return;
    }
    LaunchPresets::DevicePresets devices;
    std::string deviceError;
    if (!devices.setDocument(*result.presets, deviceError)) {
        finishLoadError(_("OPTION EDITOR"),
                        withDetail(_("THE LAUNCH PRESETS COULD NOT BE LOADED"), deviceError));
        return;
    }
    const Configurator::Preset* devicePreset {devices.findPreset(mSystem, mPresetIdentifier)};
    if (devicePreset == nullptr)
        devicePreset = devices.resolveLaunchDefaultLabel(mSystem, mPresetIdentifier);
    if (devicePreset == nullptr) {
        finishLoadError(_("OPTION EDITOR"), _("THE LAUNCH PRESET WAS NOT FOUND"));
        return;
    }
    mSourceUuid = devicePreset->uuid;
    mSourceName = devicePreset->name;
    mLauncherLabel.clear();
    mOptionSetJson = Configurator::serializePreset(*devicePreset);
    startOptionsRequest();
}

void GuiOptionEditor::startOptionsRequest()
{
    if (mLauncherPrefix.empty() || mSystem.empty()) {
        finishLoadError(_("OPTION EDITOR"),
                        "the game system is not available for the option editor");
        return;
    }
    if (mRepairMode) {
        startRepairValidation();
        return;
    }
    submitOptions(true);
}

void GuiOptionEditor::startRepairValidation()
{
    mTicket = mRunner->begin(mConsumer);
    if (!mTicket) {
        finishLoadError(_("OPTION EDITOR"), "the configurator runner is not available");
        return;
    }
    Configurator::CallRequest request;
    request.kind = Configurator::CallKind::Validate;
    request.launcherPrefix = mLauncherPrefix;
    request.system = mSystem;
    request.configJson = mOptionSetJson;
    const auto alive {mAlive};
    const Configurator::Runner::Ticket ticket {mTicket};
    const bool submitted {mRunner->submit(
        ticket, std::move(request), [this, alive, ticket](const Configurator::CallResult& result) {
            if (alive == nullptr || !*alive || mTicket.epoch != ticket.epoch)
                return;
            handleRepairValidationResult(result);
        })};
    if (!submitted)
        finishLoadError(_("OPTION EDITOR"),
                        "the configurator runner could not start the validate call");
}

void GuiOptionEditor::handleRepairValidationResult(const Configurator::CallResult& result)
{
    if (result.kind != Configurator::CallKind::Validate || !result.ok ||
        !result.validation.has_value()) {
        finishLoadError(_("OPTION EDITOR"), withDetail(_("THE PRESET COULD NOT BE VALIDATED"),
                                                       result.error.describe()));
        return;
    }
    if (!Configurator::validationCanRepair(*result.validation)) {
        finishLoadError(_("OPTION EDITOR"), _("THIS PRESET CANNOT BE REPAIRED"));
        return;
    }
    mRepairProblems = result.validation->problems;
    mApplyRepairProblems = true;
    submitOptions(true);
}

bool GuiOptionEditor::submitOptions(const bool initial)
{
    if (mLauncherPrefix.empty() || mSystem.empty()) {
        const std::string detail {"the game system is not available for the option editor"};
        if (initial) {
            finishLoadError(_("OPTION EDITOR"), detail);
        }
        else {
            LOG(LogWarning) << "Could not refresh the option editor: " << detail;
            deferMessage(_("OPTION EDITOR"),
                         withDetail(_("THE OPTION DESCRIPTOR COULD NOT BE LOADED"), detail));
        }
        return false;
    }
    mTicket = mRunner->begin(mConsumer);
    if (!mTicket) {
        const std::string detail {"the configurator runner is not available"};
        if (initial) {
            finishLoadError(_("OPTION EDITOR"), detail);
        }
        else {
            LOG(LogWarning) << "Could not refresh the option editor: " << detail;
            deferMessage(_("OPTION EDITOR"),
                         withDetail(_("THE OPTION DESCRIPTOR COULD NOT BE LOADED"), detail));
        }
        return false;
    }
    Configurator::CallRequest request;
    request.kind = Configurator::CallKind::Options;
    request.launcherPrefix = mLauncherPrefix;
    request.system = mSystem;
    request.configJson = initial ? mOptionSetJson : mEditor.optionSetJson();
    const auto alive {mAlive};
    const Configurator::Runner::Ticket ticket {mTicket};
    const bool submitted {
        mRunner->submit(ticket, std::move(request),
                        [this, alive, ticket, initial](const Configurator::CallResult& result) {
                            if (alive == nullptr || !*alive || mTicket.epoch != ticket.epoch)
                                return;
                            handleOptionsResult(result, initial);
                        })};
    if (!submitted) {
        const std::string detail {"the configurator runner could not start the options call"};
        if (initial) {
            finishLoadError(_("OPTION EDITOR"), detail);
        }
        else {
            LOG(LogWarning) << "Could not refresh the option editor: " << detail;
            deferMessage(_("OPTION EDITOR"),
                         withDetail(_("THE OPTION DESCRIPTOR COULD NOT BE LOADED"), detail));
        }
    }
    return submitted;
}

void GuiOptionEditor::handleOptionsResult(const Configurator::CallResult& result,
                                          const bool initial)
{
    if (result.kind != Configurator::CallKind::Options || !result.ok ||
        !result.options.has_value()) {
        if (initial) {
            finishLoadError(_("OPTION EDITOR"),
                            withDetail(_("THE OPTION DESCRIPTOR COULD NOT BE LOADED"),
                                       result.error.describe()));
            return;
        }
        LOG(LogWarning) << "Could not refresh the option editor: " << result.error.describe();
        mRefreshing = false;
        mTemplateSwitching = false;
        mRepairAwaitingOptions = false;
        mRepairBusy = false;
        deferMessage(_("OPTION EDITOR"), withDetail(_("THE OPTION DESCRIPTOR COULD NOT BE LOADED"),
                                                    result.error.describe()));
        rebuildRows("");
        return;
    }

    if (initial) {
        LaunchPresets::PresetEditor editor;
        std::string loadError;
        if (!editor.load(*result.options, mSystem, mSourceUuid, mSourceName, mResolvedLauncherLabel,
                         mOptionSetJson, loadError)) {
            finishLoadError(_("OPTION EDITOR"),
                            withDetail(_("THE OPTION SET COULD NOT BE OPENED"), loadError));
            return;
        }
        if (mRepairMode && mApplyRepairProblems) {
            editor.applyValidationProblems(mRepairProblems);
            mApplyRepairProblems = false;
            mRepairProblems.clear();
        }
        mEditor = std::move(editor);
        mLoading = false;
        mRefreshing = false;
        mTemplateSwitching = false;
        mRepairBusy = false;
        rebuildRows("");
        return;
    }

    const bool finishRepair {mRepairAwaitingOptions};
    mRepairAwaitingOptions = false;
    std::string applyError;
    if (!mEditor.applyOptions(*result.options, applyError)) {
        LOG(LogWarning) << "Could not apply the option rows: " << applyError;
        mRefreshing = false;
        mTemplateSwitching = false;
        if (finishRepair)
            mRepairBusy = false;
        deferMessage(_("OPTION EDITOR"),
                     withDetail(_("THE OPTION DESCRIPTOR COULD NOT BE LOADED"), applyError));
        rebuildRows("");
        return;
    }
    mRefreshing = false;
    mTemplateSwitching = false;
    if (finishRepair) {
        mRepairBusy = false;
        mRepairFixed = true;
    }
    rebuildRows("");
}

void GuiOptionEditor::applyEdit(const std::function<bool(std::string&)>& mutate)
{
    if (mLoading)
        return;
    std::string error;
    if (!mutate(error)) {
        LOG(LogWarning) << "Could not change the option: " << error;
        deferMessage(_("OPTION EDITOR"), withDetail(_("THE OPTION COULD NOT BE CHANGED"), error));
        return;
    }
    mRefreshing = true;
    if (!submitOptions(false)) {
        mRefreshing = false;
        mTemplateSwitching = false;
        rebuildRows("");
        return;
    }
    const auto alive {mAlive};
    mWindow->defer([this, alive] {
        if (alive == nullptr || !*alive)
            return;
        rebuildRows("");
    });
}

void GuiOptionEditor::resetOption(const std::string& optionId)
{
    const LaunchPresets::EditorOption* option {mEditor.findOption(optionId)};
    if (option == nullptr || !option->explicitValue)
        return;
    applyEdit([this, optionId](std::string& error) { return mEditor.resetValue(optionId, error); });
}

void GuiOptionEditor::changeTemplate(const std::string& templateId)
{
    if (templateId == mEditor.templateId())
        return;
    mTemplateSwitching = true;
    applyEdit(
        [this, templateId](std::string& error) { return mEditor.setTemplate(templateId, error); });
    if (!mRefreshing)
        mTemplateSwitching = false;
}

bool GuiOptionEditor::submitRepair()
{
    if (mLauncherPrefix.empty() || mSystem.empty()) {
        LOG(LogWarning) << "Could not repair the preset: the game system is not available";
        deferMessage(_("OPTION EDITOR"), _("THE PRESET COULD NOT BE REPAIRED"));
        return false;
    }
    mTicket = mRunner->begin(mConsumer);
    if (!mTicket) {
        LOG(LogWarning) << "Could not repair the preset: the configurator runner is not available";
        deferMessage(_("OPTION EDITOR"), _("THE PRESET COULD NOT BE REPAIRED"));
        return false;
    }
    Configurator::CallRequest request;
    request.kind = Configurator::CallKind::Repair;
    request.launcherPrefix = mLauncherPrefix;
    request.system = mSystem;
    request.configJson = mEditor.optionSetJson();
    const auto alive {mAlive};
    const Configurator::Runner::Ticket ticket {mTicket};
    const bool submitted {mRunner->submit(
        ticket, std::move(request), [this, alive, ticket](const Configurator::CallResult& result) {
            if (alive == nullptr || !*alive || mTicket.epoch != ticket.epoch)
                return;
            handleRepairResult(result);
        })};
    if (!submitted) {
        LOG(LogWarning) << "Could not repair the preset: the configurator runner could not start "
                           "the repair call";
        deferMessage(_("OPTION EDITOR"), _("THE PRESET COULD NOT BE REPAIRED"));
    }
    return submitted;
}

void GuiOptionEditor::handleRepairResult(const Configurator::CallResult& result)
{
    if (result.kind != Configurator::CallKind::Repair || !result.ok || !result.preset.has_value()) {
        LOG(LogWarning) << "Could not repair the preset: " << result.error.describe();
        mRepairBusy = false;
        deferMessage(_("OPTION EDITOR"),
                     withDetail(_("THE PRESET COULD NOT BE REPAIRED"), result.error.describe()));
        rebuildRows("");
        return;
    }
    std::string applyError;
    if (!mEditor.applyRepairedPreset(*result.preset, applyError)) {
        LOG(LogWarning) << "Could not apply the repaired preset: " << applyError;
        mRepairBusy = false;
        deferMessage(_("OPTION EDITOR"),
                     withDetail(_("THE PRESET COULD NOT BE REPAIRED"), applyError));
        rebuildRows("");
        return;
    }
    mRepairAwaitingOptions = true;
    mRefreshing = true;
    if (!submitOptions(false)) {
        mRepairAwaitingOptions = false;
        mRefreshing = false;
        mRepairBusy = false;
        rebuildRows("");
    }
}

void GuiOptionEditor::fixAutomatically()
{
    if (mLoading || mRepairBusy)
        return;
    if (!OptionEditor::editingAllowed()) {
        std::string unavailable;
        refuseUnavailableEditor(unavailable);
        LOG(LogWarning) << "Cannot repair the preset: " << unavailable;
        return;
    }
    mRepairFixed = false;
    mRepairBusy = true;
    if (!submitRepair()) {
        mRepairBusy = false;
        rebuildRows("");
        return;
    }
    rebuildRows("");
}

void GuiOptionEditor::confirmSaveRepaired()
{
    const std::string prompt {mAdHocSource ? _("SAVE REPAIRED CONFIGURATION?") :
                                             _("SAVE REPAIRED PRESET?")};
    auto* box = new GuiMsgBox(
        prompt, _("SAVE"),
        [this, alive = mAlive] {
            if (alive == nullptr || !*alive)
                return;
            queueAction([this, alive] {
                if (alive == nullptr || !*alive || !mRepairFixed)
                    return;
                saveRepairedPreset();
            });
        },
        _("CANCEL"));
    mWindow->pushGui(box);
}

void GuiOptionEditor::saveRepairedPreset()
{
    if (!OptionEditor::editingAllowed()) {
        std::string unavailable;
        refuseUnavailableEditor(unavailable);
        LOG(LogWarning) << "Cannot save the repaired preset: " << unavailable;
        return;
    }
    if (mStore == nullptr) {
        LOG(LogWarning) << "Could not save the repaired preset: the profile preset store is not "
                           "available";
        showMessage(_("OPTION EDITOR"), _("THE PRESET COULD NOT BE SAVED"));
        return;
    }
    std::string error;
    bool saved {false};
    if (mAdHocSource) {
        if (mGameKey.empty()) {
            error = "the game key is not available";
        }
        else {
            saved = mStore->setAdHocConfiguration(
                {mSystem, mGameKey, mEditor.optionSetJson(), mSourceUuid}, error);
        }
    }
    else {
        saved = mEditor.updateUserPreset(*mStore, error);
    }
    if (!saved) {
        LOG(LogWarning) << "Could not save the repaired preset: " << error;
        showMessage(_("OPTION EDITOR"), withDetail(_("THE PRESET COULD NOT BE SAVED"), error));
        return;
    }
    if (mOnPresetSaved)
        mOnPresetSaved();
    showMessage(_("PRESET SAVED"));
}

void GuiOptionEditor::deferMessage(const std::string& title, const std::string& detail)
{
    const auto alive {mAlive};
    mWindow->defer([this, alive, title, detail] {
        if (alive == nullptr || !*alive)
            return;
        showMessage(title, detail);
    });
}

void GuiOptionEditor::finishLoadError(const std::string& title, const std::string& detail)
{
    LOG(LogWarning) << "Could not open the option editor: " << detail;
    mLoading = false;
    cancelPending();
    const auto alive {mAlive};
    mWindow->defer([this, alive, title, detail] {
        if (alive == nullptr || !*alive)
            return;
        Window* window {mWindow};
        const std::string message {withDetail(title, detail)};
        if (window->peekGui() == this)
            delete this;
        window->pushGui(new GuiMsgBox(message));
    });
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
    cancelPending();
    queueAction([this] {
        Window* window {mWindow};
        delete this;
        if (window->getGuiStackSize() <= 1)
            ViewController::getInstance()->startViewVideos();
    });
}

void GuiOptionEditor::saveAsPreset()
{
    const auto saveWithName = [this, alive = mAlive](const std::string& value) {
        if (alive == nullptr || !*alive)
            return;
        std::string name;
        std::string nameError;
        if (!LaunchPresets::normalizePresetName(value, name, nameError)) {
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
    const std::string prefill {LaunchPresets::defaultClonePresetName(mEditor.sourcePresetName())};
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(0.0f, _("PRESET NAME"), prefill, saveWithName,
                                                      false, _("SAVE"), _("SAVE CHANGES?")));
    else
        mWindow->pushGui(new GuiTextEditPopup(_("PRESET NAME"), prefill, saveWithName, false,
                                              _("SAVE"), _("SAVE CHANGES?")));
}

void GuiOptionEditor::launch()
{
    const std::string editedJson {mEditor.optionSetJson()};
    const auto callback {mOnLaunch};
    if (callback) {
        queueAction([this, editedJson, callback] {
            Window* window {mWindow};
            // Close the editor and any picker/actions screen below it before the launch
            // hand-off. Nothing from this stack may be alive across the DEINIT_ON_LAUNCH
            // window deinit/init.
            while (window->getGuiStackSize() > 1)
                delete window->peekGui();
            callback(editedJson);
        });
        return;
    }
    const bool edited {mEditor.isEditedFromOpened()};
    const LaunchPresets::EditorLaunchMode mode {
        LaunchPresets::editorLaunchMode(mAdHocSource, edited)};
    const std::string launchedJson {edited ? editedJson : mEditor.sourceOptionSetJson()};
    FileData* game {mGame};
    const std::string sourceUuid {mEditor.sourcePresetUuid()};
    const std::string launcherLabel {mEditor.launcherLabel()};
    queueAction([this, launchedJson, game, sourceUuid, launcherLabel, mode] {
        Window* window {mWindow};
        // Close the editor and any picker/actions screen below it before the launch hand-off.
        // Nothing from this stack may be alive across the DEINIT_ON_LAUNCH window deinit/init.
        while (window->getGuiStackSize() > 1)
            delete window->peekGui();
        FileData::LaunchSelection selection;
        selection.adHoc = mode.adHoc;
        selection.editedAdHoc = mode.editedAdHoc;
        selection.launcherLabel = launcherLabel;
        selection.presetUuid = sourceUuid;
        selection.optionSetJson = launchedJson;
        ViewController::getInstance()->launchGameWithSelection(game, selection);
    });
}

bool GuiOptionEditor::input(InputConfig* config, Input input)
{
    if (mLoading) {
        if (input.value != 0 && config->isMappedTo("b", input))
            close();
        return true;
    }
    if (input.value != 0 && config->isMappedTo("b", input)) {
        stepBack();
        return true;
    }
    return GuiComponent::input(config, input);
}

std::vector<HelpPrompt> GuiOptionEditor::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts {mMenu.getHelpPrompts()};
    prompts.push_back(HelpPrompt("y", _("reset to default")));
    prompts.push_back(HelpPrompt("b", _("back")));
    return prompts;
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

    bool openPreset(FileData* game,
                    const std::string& sourcePresetUuid,
                    const std::string& sourcePresetName,
                    const std::string& launcherLabel,
                    const std::string& optionSetJson,
                    std::string& error,
                    std::function<void(const std::string&)> onLaunch,
                    std::function<void()> onPresetSaved,
                    bool repairMode)
    {
        error.clear();
        if (!editingAllowed())
            return refuseUnavailableEditor(error);
        EditorTarget target;
        if (!resolveEditorTarget(game, launcherLabel, target, error))
            return false;
        GuiOptionEditor::LoadRequest request;
        request.game = game;
        request.system = target.system;
        request.launcherPrefix = target.launcherPrefix;
        request.resolvedLauncherLabel = target.resolvedLauncherLabel;
        request.sourceUuid = sourcePresetUuid;
        request.sourceName = sourcePresetName;
        request.launcherLabel = target.resolvedLauncherLabel;
        request.optionSetJson = optionSetJson;
        request.repairMode = repairMode;
        request.gameKey = target.gameKey;
        Window::getInstance()->pushGui(
            new GuiOptionEditor(std::move(request), ProfileMode::presetStore(), std::move(onLaunch),
                                std::move(onPresetSaved)));
        return true;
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
        ProfilePresets::Store* store {ProfileMode::presetStore()};
        ProfilePresets::UserPreset userPreset;
        bool found {false};
        if (store != nullptr) {
            std::string storeError;
            if (!store->getUserPreset(presetIdentifier, userPreset, found, storeError)) {
                error = "cannot read the user preset: " + storeError;
                LOG(LogWarning) << "Could not read the user preset: " << storeError;
                showMessage(_("OPTION EDITOR"), _("THE USER PRESET COULD NOT BE READ"));
                return false;
            }
        }
        if (found) {
            return openPreset(game, userPreset.uuid, userPreset.name, userPreset.launcherLabel,
                              userPreset.optionSetJson, error, std::move(onLaunch),
                              std::move(onPresetSaved));
        }
        EditorTarget target;
        if (!resolveEditorTarget(game, "", target, error))
            return false;
        GuiOptionEditor::LoadRequest request;
        request.game = game;
        request.system = target.system;
        request.launcherPrefix = target.launcherPrefix;
        request.resolvedLauncherLabel = target.resolvedLauncherLabel;
        request.presetIdentifier = presetIdentifier;
        request.lookupDevicePreset = true;
        Window::getInstance()->pushGui(new GuiOptionEditor(
            std::move(request), store, std::move(onLaunch), std::move(onPresetSaved)));
        return true;
    }

    bool openAdHoc(FileData* game,
                   const std::string& sourcePresetUuid,
                   const std::string& launcherLabel,
                   const std::string& optionSetJson,
                   std::string& error,
                   std::function<void(const std::string&)> onLaunch,
                   std::function<void()> onPresetSaved,
                   bool repairMode)
    {
        error.clear();
        if (!editingAllowed())
            return refuseUnavailableEditor(error);
        EditorTarget target;
        if (!resolveEditorTarget(game, launcherLabel, target, error))
            return false;
        std::string sourceName;
        if (ProfilePresets::Store * store {ProfileMode::presetStore()}) {
            ProfilePresets::UserPreset preset;
            bool found {false};
            std::string storeError;
            if (store->getUserPreset(sourcePresetUuid, preset, found, storeError) && found)
                sourceName = preset.name;
        }
        const bool lookupSourceName {sourceName.empty()};
        GuiOptionEditor::LoadRequest request;
        request.game = game;
        request.system = target.system;
        request.launcherPrefix = target.launcherPrefix;
        request.resolvedLauncherLabel = target.resolvedLauncherLabel;
        request.sourceUuid = sourcePresetUuid;
        request.sourceName = sourceName;
        request.presetIdentifier = sourcePresetUuid;
        request.lookupSourceName = lookupSourceName;
        request.launcherLabel = target.resolvedLauncherLabel;
        request.optionSetJson = optionSetJson;
        request.repairMode = repairMode;
        request.adHocSource = true;
        request.gameKey = target.gameKey;
        Window::getInstance()->pushGui(
            new GuiOptionEditor(std::move(request), ProfileMode::presetStore(), std::move(onLaunch),
                                std::move(onPresetSaved)));
        return true;
    }
} // namespace OptionEditor
