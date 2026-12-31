//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiGraphicsSettings.h
//
//  Graphics settings screen: output and mode selectors fed by DisplayManager, admin-only editing
//  and the timed confirmation dialog for a display mode change.
//

#ifndef ES_APP_GUIS_GUI_GRAPHICS_SETTINGS_H
#define ES_APP_GUIS_GUI_GRAPHICS_SETTINGS_H

#include "guis/GuiSettings.h"
#include "profiles/DisplaySettingsModel.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

template <typename T> class OptionListComponent;

class GuiGraphicsSettings : public GuiSettings
{
public:
    GuiGraphicsSettings();

    void update(int deltaTime) override;

private:
    void rebuild();
    void addMessageRow(const std::string& text);
    bool prepareSnapshot(const DisplaySnapshot* snapshot);
    void applySelection();
    void fillModeSelector(OptionListComponent<std::string>& selector,
                          const DisplaySettings::OutputOption& output,
                          const std::string& selectedMode);

    std::uint64_t mSequence {0};
    std::uint64_t mErrorSequence {0};
    std::string mLastError;
    std::vector<DisplaySettings::OutputOption> mOutputs;
    std::string mSelectedOutput;
    std::string mSelectedMode;
    std::shared_ptr<OptionListComponent<std::string>> mModeSelector;
    bool mRebuilding {false};
    bool mResyncSelection {false};
};

#endif // ES_APP_GUIS_GUI_GRAPHICS_SETTINGS_H
