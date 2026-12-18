//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOptionEditor.h
//
//  Option editor driven by the protocol v2 options document. It loads the document and its
//  preset lookup asynchronously through Configurator::Runner, edits an ad-hoc copy of a chosen
//  preset, disables unavailable options with their reason, and offers Launch and Save as preset.
//  Kid, kiosk and Guest sessions cannot open it.
//

#ifndef ES_APP_GUIS_GUI_OPTION_EDITOR_H
#define ES_APP_GUIS_GUI_OPTION_EDITOR_H

#include "GuiComponent.h"
#include "components/MenuComponent.h"
#include "guis/LaunchMenuLayout.h"
#include "profiles/ConfiguratorRunner.h"
#include "profiles/LaunchPresetEditor.h"
#include "profiles/ProfileRbac.h"

#include <functional>
#include <memory>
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
    void handleOptionsResult(const Configurator::CallResult& result);
    void finishLoadError(const std::string& title, const std::string& detail);
    void cancelPending();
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
                    std::function<void()> onPresetSaved = nullptr);

    // Reopens the editor with the ad-hoc values kept after a failed ad-hoc launch.
    bool openAdHoc(FileData* game,
                   const std::string& sourcePresetUuid,
                   const std::string& launcherLabel,
                   const std::string& optionSetJson,
                   std::string& error,
                   std::function<void(const std::string&)> onLaunch = nullptr,
                   std::function<void()> onPresetSaved = nullptr);
} // namespace OptionEditor

#endif // ES_APP_GUIS_GUI_OPTION_EDITOR_H
