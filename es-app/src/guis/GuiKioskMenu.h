//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiKioskMenu.h
//
//  The minimal menu shown by Start while a kiosk override is active.
//

#ifndef ES_APP_GUIS_GUI_KIOSK_MENU_H
#define ES_APP_GUIS_GUI_KIOSK_MENU_H

#include "guis/GuiSettings.h"
#include "components/TextComponent.h"

class GuiKioskMenu : public GuiSettings
{
public:
    GuiKioskMenu();

    std::vector<HelpPrompt> getHelpPrompts() override;
    ~GuiKioskMenu() override;

private:
    TextComponent mVersion;
    void requestExit();
};

#endif // ES_APP_GUIS_GUI_KIOSK_MENU_H
