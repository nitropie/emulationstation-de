//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOptionEditor.h
//
//  Server-driven option editor for the protocol v2 options document. Every edit refreshes the
//  rows through Configurator::Runner with the current sparse selection; labels, widgets, value
//  names, availability and row problems come from the returned rows. It offers per-row Reset,
//  template switching, Launch and Save as preset. Repair mode opens incompatible presets,
//  validates them through the runner, fixes them with the repair subcommand and saves only on
//  explicit confirmation. Kid, kiosk and Guest sessions cannot open it.
//

#ifndef ES_APP_GUIS_GUI_OPTION_EDITOR_H
#define ES_APP_GUIS_GUI_OPTION_EDITOR_H

#include "GuiComponent.h"
#include "components/MenuComponent.h"
#include "guis/LaunchMenuLayout.h"
#include "profiles/ConfiguratorRunner.h"
#include "profiles/LaunchPresetEditor.h"
#include "profiles/OptionEditorMenu.h"
#include "profiles/ProfileRbac.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class FileData;

namespace ProfilePresets
{
    class Store;
}

class GuiOptionEditor : public GuiComponent
{
public:
    struct LoadRequest {
        FileData* game {nullptr};
        std::string system;
        std::string launcherPrefix;
        std::string resolvedLauncherLabel;
        std::string sourceUuid;
        std::string sourceName;
        std::string launcherLabel;
        std::string optionSetJson;
        std::string presetIdentifier;
        bool lookupDevicePreset {false};
        bool lookupSourceName {false};
        bool repairMode {false};
        bool adHocSource {false};
        std::string gameKey;
    };

    GuiOptionEditor(LoadRequest request,
                    ProfilePresets::Store* store,
                    std::function<void(const std::string&)> onLaunch = nullptr,
                    std::function<void()> onPresetSaved = nullptr);
    ~GuiOptionEditor() override;

    // Textual state for the UI test driver; the same visibility, availability and values the
    // rendered rows use.
    std::string sceneState() const;

    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    void startLoad();
    void startOptionsRequest();
    void handlePresetsResult(const Configurator::CallResult& result);
    void startRepairValidation();
    void handleRepairValidationResult(const Configurator::CallResult& result);
    bool submitOptions(bool initial);
    void handleOptionsResult(const Configurator::CallResult& result, bool initial);
    bool submitRepair();
    void handleRepairResult(const Configurator::CallResult& result);
    void fixAutomatically();
    void confirmSaveRepaired();
    void saveRepairedPreset();
    void applyEdit(const std::function<bool(std::string&)>& mutate);
    void resetOption(const std::string& optionId);
    void changeTemplate(const std::string& templateId);
    void finishLoadError(const std::string& title, const std::string& detail);
    void deferMessage(const std::string& title, const std::string& detail);
    void cancelPending();
    void syncFooterButtons();
    void stepBack();
    void addStatusRow(const std::string& text, const std::string& key);
    void addTemplateRow();
    void addOptionRow(const LaunchPresets::EditorOption& option);
    void addOptionRows(const std::vector<std::size_t>& optionIndices);
    void addSubmenuRow(const LaunchPresets::MenuNode& submenu);
    void addUnmatchedProblemRows();
    void rebuildRows(const std::string& focusKey);
    void queueAction(std::function<void()> action);
    void close();
    void saveAsPreset();
    void launch();

    MenuComponent mMenu;
    LaunchMenuLayout::RowCursor mRows;
    LaunchPresets::PresetEditor mEditor;
    ProfilePresets::Store* mStore;
    std::function<void(const std::string&)> mOnLaunch;
    std::function<void()> mOnPresetSaved;
    std::shared_ptr<bool> mAlive;
    bool mActionQueued {false};
    bool mLoading {true};
    bool mRefreshing {false};
    bool mTemplateSwitching {false};
    bool mRepairMode {false};
    bool mAdHocSource {false};
    bool mRepairFixed {false};
    bool mRepairBusy {false};
    bool mRepairAwaitingOptions {false};
    bool mApplyRepairProblems {false};
    std::vector<Configurator::Problem> mRepairProblems;
    std::vector<std::string> mActiveGroupPath;
    std::vector<std::string> mReturnFocusKeys;
    std::optional<LaunchPresets::FooterMode> mFooterMode;
    std::string mGameKey;
    FileData* mGame {nullptr};
    std::string mSystem;
    std::string mLauncherPrefix;
    std::string mResolvedLauncherLabel;
    std::string mSourceUuid;
    std::string mSourceName;
    std::string mLauncherLabel;
    std::string mOptionSetJson;
    std::string mPresetIdentifier;
    bool mLookupDevicePreset {false};
    bool mLookupSourceName {false};
    Configurator::Runner* mRunner {nullptr};
    Configurator::Runner::Consumer mConsumer {0};
    Configurator::Runner::Ticket mTicket;
};

namespace OptionEditor
{
    // Pure permission matrix: kid mode, kiosk and Guest sessions may only launch existing presets.
    bool editingAllowed(bool kidMode, const ProfileRbac::State& state);
    bool editingAllowed();

    // Production entry hook used by the picker and the UI test verb. Opens the editor for `game`
    // on source preset `presetIdentifier` (UUID, name or alias).
    bool open(FileData* game,
              const std::string& presetIdentifier,
              std::string& error,
              std::function<void(const std::string&)> onLaunch = nullptr,
              std::function<void()> onPresetSaved = nullptr);

    // Opens the editor for a source preset already resolved by the picker or caller.
    bool openPreset(FileData* game,
                    const std::string& sourcePresetUuid,
                    const std::string& sourcePresetName,
                    const std::string& launcherLabel,
                    const std::string& optionSetJson,
                    std::string& error,
                    std::function<void(const std::string&)> onLaunch = nullptr,
                    std::function<void()> onPresetSaved = nullptr,
                    bool repairMode = false);

    // Reopens the editor with the ad-hoc values kept after a failed ad-hoc launch.
    bool openAdHoc(FileData* game,
                   const std::string& sourcePresetUuid,
                   const std::string& launcherLabel,
                   const std::string& optionSetJson,
                   std::string& error,
                   std::function<void(const std::string&)> onLaunch = nullptr,
                   std::function<void()> onPresetSaved = nullptr,
                   bool repairMode = false);
} // namespace OptionEditor

#endif // ES_APP_GUIS_GUI_OPTION_EDITOR_H
