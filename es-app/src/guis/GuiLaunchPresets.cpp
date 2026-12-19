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
#include "Settings.h"
#include "SystemCommand.h"
#include "SystemData.h"
#include "UIModeController.h"
#include "Window.h"
#include "components/BadgedGlyphComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiOptionEditor.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/IntegratedLaunch.h"
#include "profiles/LaunchPresetEditor.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileRecordKey.h"
#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"
#include "views/ViewController.h"

#include <SDL2/SDL_events.h>

#include <algorithm>
#include <sstream>
#include <utility>

namespace
{
    constexpr float sMarkerGap {8.0f};

    struct PolicyGlyph {
        const std::string* glyph;
        const std::string* badge;
    };

    const std::string* sourceGlyph(const LaunchPresets::PickerPreset& preset)
    {
        if (preset.kind == LaunchPresets::PickerPresetKind::AdHoc || preset.adHocDefault)
            return nullptr;
        if (preset.kind == LaunchPresets::PickerPresetKind::Device)
            return &ViewController::SHIELD_CHAR;
        if (preset.kind == LaunchPresets::PickerPresetKind::User)
            return &ViewController::USER_CHAR;
        return nullptr;
    }

    std::vector<PolicyGlyph> policyGlyphs(const LaunchPresets::PickerPreset& preset)
    {
        std::vector<PolicyGlyph> glyphs;
        if (preset.userGameDefault)
            glyphs.push_back({&ViewController::DISC_CHAR, &ViewController::USER_CHAR});
        if (preset.deviceGameDefault)
            glyphs.push_back({&ViewController::DISC_CHAR, &ViewController::SHIELD_CHAR});
        if (preset.userSystemDefault)
            glyphs.push_back({&ViewController::CONTROLLER_CHAR, &ViewController::USER_CHAR});
        if (preset.deviceSystemDefault)
            glyphs.push_back({&ViewController::CONTROLLER_CHAR, &ViewController::SHIELD_CHAR});
        return glyphs;
    }

    std::string glyphCodepoint(const std::string& glyph)
    {
        std::size_t cursor {0};
        const unsigned int codepoint {Utils::String::chars2Unicode(glyph, cursor)};
        std::ostringstream stream;
        stream << "U+" << std::uppercase << std::hex << codepoint;
        return stream.str();
    }

    std::string markerState(const LaunchPresets::PickerPreset& preset)
    {
        const std::string* source {sourceGlyph(preset)};
        std::string state {"source="};
        state += (source != nullptr ? glyphCodepoint(*source) : std::string {"none"});
        state += ",policy=";
        const std::vector<PolicyGlyph> policies {policyGlyphs(preset)};
        if (policies.empty()) {
            state += "none";
        }
        else {
            for (std::size_t index {0}; index < policies.size(); ++index) {
                if (index > 0)
                    state += "|";
                state += glyphCodepoint(*policies[index].glyph) + "+" +
                         glyphCodepoint(*policies[index].badge);
            }
        }
        return state;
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
            case LaunchPresets::PickerActionKind::rename:
                return _("RENAME PRESET");
            case LaunchPresets::PickerActionKind::Delete:
                return _("DELETE PRESET");
            case LaunchPresets::PickerActionKind::Back:
                return _("BACK");
        }
        return "";
    }

    const std::string* actionGlyph(const LaunchPresets::PickerActionKind kind,
                                   const LaunchPresets::PickerPresetKind presetKind)
    {
        switch (kind) {
            case LaunchPresets::PickerActionKind::SetGameDefault:
            case LaunchPresets::PickerActionKind::UnsetGameDefault:
                return &ViewController::DISC_CHAR;
            case LaunchPresets::PickerActionKind::SetSystemDefault:
            case LaunchPresets::PickerActionKind::UnsetSystemDefault:
                return &ViewController::CONTROLLER_CHAR;
            case LaunchPresets::PickerActionKind::Delete:
                return presetKind == LaunchPresets::PickerPresetKind::Device ?
                           &ViewController::SHIELD_CHAR :
                           nullptr;
            case LaunchPresets::PickerActionKind::rename:
            case LaunchPresets::PickerActionKind::Launch:
            case LaunchPresets::PickerActionKind::Configure:
            case LaunchPresets::PickerActionKind::Back:
                return nullptr;
        }
        return nullptr;
    }

    std::string presetDisplayLabel(const LaunchPresets::PickerPreset& preset)
    {
        std::string label {LaunchPresets::gamelistDisplayName(preset.name, preset.adHocEffective)};
        if (preset.classification == Configurator::Classification::Incompatible) {
            label += " [" + std::string {_("INCOMPATIBLE")};
            if (!preset.classificationReason.empty())
                label += ": " + preset.classificationReason;
            label += "]";
        }
        return label;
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
    mRunner = &Configurator::Runner::shared();
    mConsumer = mRunner->createConsumer();
    std::string defaultsError;
    if (!mDevices.loadLaunchDefaultsFile(LaunchPresets::DevicePresets::defaultLaunchDefaultsPath(),
                                         defaultsError)) {
        LOG(LogWarning) << "Cannot load launch defaults: " << defaultsError;
    }
    ViewController::getInstance()->refreshAdHocMarkers();
    startLoad(true);
}

GuiLaunchPresets::~GuiLaunchPresets()
{
    if (mAlive != nullptr)
        *mAlive = false;
    cancelPending();
    if (mRunner != nullptr && mConsumer != 0) {
        mRunner->releaseConsumer(mConsumer);
        mConsumer = 0;
    }
}

void GuiLaunchPresets::cancelPending()
{
    if (mRunner != nullptr && mConsumer != 0)
        mRunner->cancel(mConsumer);
    mTicket = Configurator::Runner::Ticket {};
    mPendingValidations = 0;
    mOutcomes.clear();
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
    if (mSystem.empty() || mGameKey.empty()) {
        mModelError = "the game system or game key is not available";
        return false;
    }
    startLoad(false);
    return true;
}

void GuiLaunchPresets::startLoad(const bool loadDevicePresets)
{
    if (mRunner == nullptr || mConsumer == 0) {
        mLoading = false;
        return;
    }
    mLoading = true;
    mLoadStarted = false;
    mLoadDevicePresets = loadDevicePresets;
    mLoadDelayFrames = 1;
    mPendingValidations = 0;
    mOutcomes.clear();
    mModelError.clear();
    mTicket = mRunner->begin(mConsumer);
    rebuildRows();
}

void GuiLaunchPresets::beginLoadRequest()
{
    mLoadStarted = true;
    if (!mTicket || mSystem.empty() || mGameKey.empty()) {
        failLoad(_("THE LAUNCH PRESETS COULD NOT BE LOADED"),
                 mSystem.empty() || mGameKey.empty() ?
                     "the game system or game key is not available" :
                     "the configurator runner is not available");
        return;
    }
    const LaunchCommand* integrated {SystemCommands::findIntegratedCommand(mCommands, mSystem, "")};
    if (!mLoadDevicePresets || integrated == nullptr) {
        afterDevicePresets();
        return;
    }
    Configurator::CallRequest request;
    request.kind = Configurator::CallKind::Presets;
    request.launcherPrefix = integrated->command;
    request.system = mSystem;
    const auto alive {mAlive};
    const Configurator::Runner::Ticket ticket {mTicket};
    const bool submitted {mRunner->submit(
        ticket, std::move(request), [this, alive, ticket](const Configurator::CallResult& result) {
            if (alive == nullptr || !*alive || mTicket.epoch != ticket.epoch)
                return;
            handlePresetsResult(result);
        })};
    if (!submitted)
        failLoad(_("THE LAUNCH PRESETS COULD NOT BE LOADED"),
                 "the configurator runner could not start the presets call");
}

void GuiLaunchPresets::handlePresetsResult(const Configurator::CallResult& result)
{
    if (result.kind == Configurator::CallKind::Presets && result.ok && result.presets.has_value()) {
        std::string deviceError;
        if (!mDevices.setDocument(*result.presets, deviceError))
            LOG(LogWarning) << "Cannot load device presets: " << deviceError;
    }
    else {
        LOG(LogWarning) << "Cannot load device presets: " << result.error.describe();
    }
    afterDevicePresets();
}

void GuiLaunchPresets::afterDevicePresets()
{
    if (!loadStructure()) {
        failLoad(_("THE LAUNCH PRESETS COULD NOT BE LOADED"), mModelError);
        return;
    }
    startValidation();
}

void GuiLaunchPresets::startValidation()
{
    std::vector<LaunchPresets::PickerValidationRequest> requests;
    std::string error;
    if (!mPicker.validationRequests(mCommands, mDevices, mStore, requests, error)) {
        failLoad(_("THE LAUNCH PRESETS COULD NOT BE CLASSIFIED"), error);
        return;
    }
    if (requests.empty()) {
        finishValidation();
        return;
    }
    mOutcomes.clear();
    mPendingValidations = static_cast<int>(requests.size());
    const auto alive {mAlive};
    const Configurator::Runner::Ticket ticket {mTicket};
    for (const LaunchPresets::PickerValidationRequest& pendingRequest : requests) {
        Configurator::CallRequest request;
        request.kind = Configurator::CallKind::Validate;
        request.launcherPrefix = pendingRequest.launcherPrefix;
        request.system = pendingRequest.system;
        request.configJson = pendingRequest.presetJson;
        const LaunchPresets::ValidationKey key {pendingRequest.launcherPrefix,
                                                pendingRequest.presetJson};
        const bool submitted {mRunner->submit(
            ticket, std::move(request),
            [this, alive, ticket, key](const Configurator::CallResult& result) {
                if (alive == nullptr || !*alive || mTicket.epoch != ticket.epoch)
                    return;
                const Configurator::ValidationResult* validation {
                    result.kind == Configurator::CallKind::Validate &&
                            result.validation.has_value() ?
                        &*result.validation :
                        nullptr};
                mOutcomes[key] = LaunchPresets::interpretValidationResult(validation, result.error);
                if (mPendingValidations > 0)
                    --mPendingValidations;
                if (mPendingValidations == 0)
                    finishValidation();
            })};
        if (!submitted) {
            cancelPending();
            failLoad(_("THE LAUNCH PRESETS COULD NOT BE CLASSIFIED"),
                     "the configurator runner could not start a validation call");
            return;
        }
    }
}

void GuiLaunchPresets::finishValidation()
{
    if (!mLoading)
        return;
    std::string error;
    if (!mPicker.applyValidationResults(mCommands, mDevices, mStore, mOutcomes, error)) {
        failLoad(_("THE LAUNCH PRESETS COULD NOT BE CLASSIFIED"), error);
        return;
    }
    mModelError.clear();
    mLoading = false;
    rebuildRows();
}

void GuiLaunchPresets::failLoad(const std::string& title, const std::string& detail)
{
    LOG(LogWarning) << title << ": " << detail;
    mModelError = detail;
    mLoading = false;
    deferMessage(title, detail);
    rebuildRows();
}

void GuiLaunchPresets::update(int deltaTime)
{
    if (mLoading && !mLoadStarted) {
        if (mLoadDelayFrames > 0)
            --mLoadDelayFrames;
        else
            beginLoadRequest();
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
    if (mLoading) {
        mMenu.setTitle(_("OPENING LAUNCH PRESETS"), titleFont);
        addTextRow(_("LOADING..."), false, "loading", nullptr);
        mRows.finishRebuild(*this);
        return;
    }
    if (mScreen == Screen::Presets) {
        mMenu.setTitle(_("LAUNCH PRESETS"), titleFont);
        if (mPicker.presets().empty()) {
            addTextRow(ViewController::EXCLAMATION_CHAR + " " +
                           std::string {_("NO LAUNCH PRESETS DEFINED")},
                       false, "empty", nullptr);
        }
        const std::shared_ptr<Font> rowFont {Font::get(FONT_SIZE_MEDIUM)};
        for (const LaunchPresets::PickerPreset& preset : mPicker.presets()) {
            const std::string uuid {preset.uuid};
            const bool incompatible {preset.classification ==
                                     Configurator::Classification::Incompatible};
            ComponentListRow row;
            const auto addMarkerGap = [&row] {
                auto gap {std::make_shared<GuiComponent>()};
                gap->setSize(sMarkerGap, 0.0f);
                row.addElement(gap, false, false);
            };
            if (const std::string* source {sourceGlyph(preset)}) {
                auto sourceText {std::make_shared<TextComponent>(*source, rowFont,
                                                                 mMenuColorPrimary, ALIGN_LEFT,
                                                                 ALIGN_CENTER, glm::ivec2 {1, 0})};
                sourceText->setSelectable(false);
                if (incompatible)
                    sourceText->setOpacity(DISABLED_OPACITY);
                row.addElement(sourceText, false, true, glm::ivec2 {1, 0});
                addMarkerGap();
            }
            for (const PolicyGlyph& policy : policyGlyphs(preset)) {
                auto marker {std::make_shared<BadgedGlyphComponent>(*policy.glyph, *policy.badge,
                                                                    rowFont, mMenuColorPrimary)};
                if (incompatible)
                    marker->setOpacity(DISABLED_OPACITY);
                row.addElement(marker, false, true);
                addMarkerGap();
            }
            auto labelText {std::make_shared<TextComponent>(presetDisplayLabel(preset), rowFont,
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
            if (const std::string* glyph {actionGlyph(action.kind, selected->kind)}) {
                label += " ";
                label += *glyph;
            }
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
    cancelPending();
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
    const bool adHocDefault {preset.adHocDefault};
    const std::function<void()> onPresetSaved {[this, alive, adHocDefault] {
        if (alive == nullptr || !*alive)
            return;
        mWindow->defer([this, alive, adHocDefault] {
            if (alive == nullptr || !*alive)
                return;
            if (adHocDefault)
                refreshGamelist();
            refreshAfterPresetSaved();
        });
    }};
    std::string error;
    const bool repairMode {preset.classification == Configurator::Classification::Incompatible};
    const bool opened {adHocDefault ?
                           OptionEditor::openAdHoc(mGame, preset.uuid, preset.launcherLabel,
                                                   preset.optionSetJson, error, nullptr,
                                                   onPresetSaved, repairMode) :
                           OptionEditor::openPreset(mGame, preset.uuid, preset.name,
                                                    preset.launcherLabel, preset.optionSetJson,
                                                    error, nullptr, onPresetSaved, repairMode)};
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
        case LaunchPresets::PickerActionKind::rename:
        case LaunchPresets::PickerActionKind::Delete:
        case LaunchPresets::PickerActionKind::Back:
            return false;
    }
    return false;
}

void GuiLaunchPresets::promptRenamePreset(const LaunchPresets::PickerPreset& preset)
{
    const auto alive {mAlive};
    const std::string presetUuid {preset.uuid};
    const std::string currentName {preset.name};
    const auto renameWithName = [this, alive, presetUuid](const std::string& value) {
        if (alive == nullptr || !*alive)
            return;
        std::string name;
        std::string nameError;
        if (!LaunchPresets::normalizePresetName(value, name, nameError)) {
            showMessage(_("A PRESET NAME IS REQUIRED"));
            return;
        }
        queueAction([this, presetUuid, name] { renamePreset(presetUuid, name); });
    };
    if (Settings::getInstance()->getBool("VirtualKeyboard"))
        mWindow->pushGui(new GuiTextEditKeyboardPopup(0.0f, _("RENAME PRESET"), currentName,
                                                      renameWithName, false, _("RENAME"),
                                                      _("SAVE CHANGES?")));
    else
        mWindow->pushGui(new GuiTextEditPopup(_("RENAME PRESET"), currentName, renameWithName,
                                              false, _("RENAME"), _("SAVE CHANGES?")));
}

void GuiLaunchPresets::renamePreset(const std::string& presetUuid, const std::string& name)
{
    if (!canManagePresets())
        return;
    if (mStore == nullptr) {
        showMessage(_("THE PROFILE PRESET STORE IS NOT AVAILABLE"));
        return;
    }
    const LaunchPresets::PickerPreset* preset {mPicker.findPreset(presetUuid)};
    if (preset == nullptr)
        return;
    const LaunchPresets::PickerPreset selected {*preset};
    std::string error;
    bool changed {false};
    if (!mPicker.renameUserPreset(*mStore, selected, name, error, &changed)) {
        LOG(LogWarning) << "Could not rename the user preset: " << error;
        showMessage(_("THE PRESET COULD NOT BE RENAMED"), error);
        return;
    }
    if (!changed)
        return;
    if (!reloadModel()) {
        LOG(LogWarning) << "Could not reload launch presets: " << mModelError;
        showMessage(_("THE LAUNCH PRESETS COULD NOT BE RELOADED"), mModelError);
        return;
    }
    rebuildRows();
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
    if (kind == LaunchPresets::PickerActionKind::rename) {
        if (mStore == nullptr) {
            showMessage(_("THE PROFILE PRESET STORE IS NOT AVAILABLE"));
            return;
        }
        promptRenamePreset(selected);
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
    if (mLoading) {
        if (input.value != 0 && config->isMappedTo("b", input))
            close();
        return true;
    }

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
    if (!mLoading) {
        const std::vector<LaunchPresets::PickerPreset>& presets {mPicker.presets()};
        state += " order=";
        for (std::size_t index {0}; index < presets.size(); ++index) {
            if (index > 0)
                state += ">";
            state += presets[index].name;
        }
        for (const LaunchPresets::PickerPreset& preset : presets) {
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
        for (std::size_t index {0}; index < presets.size(); ++index) {
            state += " marker[" + std::to_string(index) + "=" + presets[index].name + "," +
                     markerState(presets[index]) + "]";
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
    }
    return state;
}
