//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiLaunchPresets.h
//
//  Launch preset picker. Lists the device, user and naked-command presets for the game's
//  system, marks the effective preset and its source level, greys incompatible presets, and
//  offers the per-preset actions (launch, configure, set/unset game or system default, delete
//  a user preset). Kid and kiosk sessions offer launch only.
//

#ifndef ES_APP_GUIS_GUI_LAUNCH_PRESETS_H
#define ES_APP_GUIS_GUI_LAUNCH_PRESETS_H

#include "GuiComponent.h"
#include "components/MenuComponent.h"
#include "guis/LaunchMenuLayout.h"
#include "profiles/ConfiguratorRunner.h"
#include "profiles/DevicePresets.h"
#include "profiles/LaunchPresetPicker.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class FileData;

namespace ProfilePresets
{
    class Store;
}

class GuiLaunchPresets : public GuiComponent
{
public:
    explicit GuiLaunchPresets(FileData* game);
    ~GuiLaunchPresets() override;

    // Textual state for the UI test driver: the same presets, classifications, effective marker
    // and actions the rendered menu uses.
    std::string sceneState() const;

    void update(int deltaTime) override;
    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    enum class Screen {
        Presets,
        Actions
    };

    bool loadStructure();
    bool reloadModel();
    void startLoad(bool loadDevicePresets);
    void beginLoadRequest();
    void handlePresetsResult(const Configurator::CallResult& result);
    void afterDevicePresets();
    void startValidation();
    void finishValidation();
    void failLoad(const std::string& title, const std::string& detail);
    void cancelPending();
    void rebuildRows(const std::string& focusKey = "");
    void addTextRow(const std::string& label,
                    bool enabled,
                    const std::string& key,
                    const std::function<void()>& action);
    void showActions(const std::string& presetUuid);
    void showPresets(const std::string& focusPresetUuid = "");
    void executeAction(LaunchPresets::PickerActionKind kind, const std::string& presetUuid);
    void launchPreset(const LaunchPresets::PickerPreset& preset);
    void configurePreset(const LaunchPresets::PickerPreset& preset);
    bool mutatePreset(LaunchPresets::PickerActionKind kind,
                      const LaunchPresets::PickerPreset& preset,
                      std::string& error);
    void promptRenamePreset(const LaunchPresets::PickerPreset& preset);
    void renamePreset(const std::string& presetUuid, const std::string& name);
    void confirmDeletePreset(const LaunchPresets::PickerPreset& preset);
    void deletePreset(const LaunchPresets::PickerPreset& preset);
    void refreshGamelist();
    void refreshAfterPresetSaved();
    void close();
    void queueAction(std::function<void()> action);
    bool canManagePresets() const;
    void showMessage(const std::string& title, const std::string& detail = std::string {});
    void deferMessage(const std::string& title, const std::string& detail = std::string {});

    MenuComponent mMenu;
    LaunchMenuLayout::RowCursor mRows;
    FileData* mGame;
    Configurator::Runner* mRunner {nullptr};
    Configurator::Runner::Consumer mConsumer {0};
    Configurator::Runner::Ticket mTicket;
    LaunchPresets::DevicePresets mDevices;
    ProfilePresets::Store* mStore {nullptr};
    LaunchPresets::Picker mPicker;
    std::vector<LaunchCommand> mCommands;
    std::string mSystem;
    std::string mGameKey;
    Screen mScreen {Screen::Presets};
    std::string mSelectedUuid;
    bool mLaunchOnly {false};
    bool mLoading {false};
    bool mLoadStarted {false};
    bool mLoadDevicePresets {false};
    int mLoadDelayFrames {0};
    int mPendingValidations {0};
    LaunchPresets::ValidationOutcomes mOutcomes;
    std::string mModelError;
    std::shared_ptr<bool> mAlive;
    bool mActionQueued {false};
};

#endif // ES_APP_GUIS_GUI_LAUNCH_PRESETS_H
