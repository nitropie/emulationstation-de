//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiGuestMenu.h
//
//  The Start menu of an ephemeral Guest session: audio volume, read-only graphics
//  settings and LOGOUT. LOGOUT verifies the configured Guest passcode (when required),
//  warns that all Guest progress and saves will be wiped, and submits the logout only
//  after the warning is confirmed.
//

#ifndef ES_APP_GUIS_GUI_GUEST_MENU_H
#define ES_APP_GUIS_GUI_GUEST_MENU_H

#include "components/TextComponent.h"
#include "guis/GuiSettings.h"

#include <string>

class GuiGuestMenu : public GuiSettings
{
public:
    GuiGuestMenu();

    std::vector<HelpPrompt> getHelpPrompts() override;
    ~GuiGuestMenu() override;

private:
    TextComponent mVersion;
    void requestLogout();
    void warnAndSubmit(const std::string& passcode);
};

#endif // ES_APP_GUIS_GUI_GUEST_MENU_H
