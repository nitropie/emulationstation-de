//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOptionEditor.h
//
//  Option editor rendered from a configurator option descriptor. It edits an ad-hoc copy of a
//  chosen preset, refreshes visibleWhen rows dynamically, disables unavailable options with their
//  reason, and offers Launch and Save as preset. Kid, kiosk and Guest sessions cannot open it.
//

#ifndef ES_APP_GUIS_GUI_OPTION_EDITOR_H
#define ES_APP_GUIS_GUI_OPTION_EDITOR_H

#include "GuiComponent.h"
#include "components/MenuComponent.h"
#include "guis/LaunchMenuLayout.h"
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
    GuiOptionEditor(LaunchPresets::PresetEditor editor,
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
