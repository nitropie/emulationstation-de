//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiDisplayConfirmation.h
//
//  Modal confirmation dialog for a pending display mode change. KEEP confirms the change,
//  REVERT or back restores the previous mode, and the timer reverts when the window expires.
//

#ifndef ES_APP_GUIS_GUI_DISPLAY_CONFIRMATION_H
#define ES_APP_GUIS_GUI_DISPLAY_CONFIRMATION_H

#include "guis/GuiMsgBox.h"
#include "profiles/DisplaySettingsModel.h"

#include <functional>
#include <vector>

class GuiDisplayConfirmation : public GuiMsgBox
{
public:
    explicit GuiDisplayConfirmation(std::function<void()> onClosed = nullptr);

    bool input(InputConfig* config, Input input) override;
    void update(int deltaTime) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    void handleKeep();
    void handleRevert();
    void handleBack();
    void closeLater();

    DisplayModeConfirmation mModel;
    std::function<void()> mOnClosed;
    int mShownSeconds {10};
    bool mClosing {false};
};

#endif // ES_APP_GUIS_GUI_DISPLAY_CONFIRMATION_H
