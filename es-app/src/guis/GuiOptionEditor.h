//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOptionEditor.h
//
//  Option editor rendered from a configurator option descriptor. It edits an ad-hoc copy of a
//  chosen preset, refreshes visibleWhen rows dynamically, disables unavailable options with their
//  reason, and offers Launch and Save as preset. Kid mode and kiosk sessions cannot open it.
//

#ifndef ES_APP_GUIS_GUI_OPTION_EDITOR_H
#define ES_APP_GUIS_GUI_OPTION_EDITOR_H

#include "GuiComponent.h"
#include "components/MenuComponent.h"
#include "profiles/LaunchPresetEditor.h"
#include "profiles/ProfileRbac.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class FileData;
class Window;

namespace ProfilePresets
{
    class Store;
}

class GuiOptionEditor : public GuiComponent
{
public:
    GuiOptionEditor(FileData* game,
                    LaunchPresets::PresetEditor editor,
                    ProfilePresets::Store* store,
                    std::function<void(const std::string&)> onLaunch = nullptr);
    ~GuiOptionEditor() override;

    // Textual state for the UI test driver; the same visibility, availability and values the
    // rendered rows use.
    std::string sceneState() const;

private:
    void rebuildRows(const std::string& focusKey);
    void refreshLayout();
    void saveAsPreset();
    void launch();

    Window* mWindow;
    MenuComponent mMenu;
    FileData* mGame;
    LaunchPresets::PresetEditor mEditor;
    ProfilePresets::Store* mStore;
    std::function<void(const std::string&)> mOnLaunch;
    std::shared_ptr<bool> mAlive;
    std::vector<std::string> mRowKeys;
};

namespace OptionEditor
{
    // Pure permission matrix: kid mode and kiosk sessions may only launch existing presets.
    bool editingAllowed(bool kidMode, const ProfileRbac::State& state);
    bool editingAllowed();

    // Production entry hook used by the picker once it exists and by the UI test verb now.
    // Opens the editor for `game` on source preset `presetIdentifier` (UUID, name or alias).
    bool open(FileData* game,
              const std::string& presetIdentifier,
              std::string& error,
              std::function<void(const std::string&)> onLaunch = nullptr);

    // Reopens the editor with the ad-hoc values kept after a failed ad-hoc launch.
    bool openAdHoc(FileData* game,
                   const std::string& sourcePresetUuid,
                   const std::string& launcherLabel,
                   const std::string& optionSetJson,
                   std::string& error);
} // namespace OptionEditor

#endif // ES_APP_GUIS_GUI_OPTION_EDITOR_H
