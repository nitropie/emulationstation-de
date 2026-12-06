//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileMenu.h
//
//  The PROFILE menu of a live permanent profile: name and avatar editing, the
//  passcode and security screen, kiosk entry, configuration history, a settings
//  reset and profile deletion. Profile mode only.
//

#ifndef ES_APP_GUIS_GUI_PROFILE_MENU_H
#define ES_APP_GUIS_GUI_PROFILE_MENU_H

#include "guis/GuiSettings.h"

class Window;

class GuiProfileMenu : public GuiSettings
{
public:
    GuiProfileMenu();

private:
    void enterKiosk();
    void resetToSeed();
    void resetToSeedConfirmed();
    void requestDelete();
    void submitDelete(const std::string& passcode);

    Window* mWindow;
};

#endif // ES_APP_GUIS_GUI_PROFILE_MENU_H
