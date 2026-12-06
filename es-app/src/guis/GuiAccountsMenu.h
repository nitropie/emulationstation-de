//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiAccountsMenu.h
//
//  The admin ACCOUNTS screen: users, Guest signup/passcode controls and the
//  privileged history. The device database is read-only here; every change is
//  a supervisor action.
//

#ifndef ES_APP_GUIS_GUI_ACCOUNTS_MENU_H
#define ES_APP_GUIS_GUI_ACCOUNTS_MENU_H

#include "guis/GuiSettings.h"

class Window;

class GuiAccountsMenu : public GuiSettings
{
public:
    GuiAccountsMenu();

private:
    bool submitBool(const std::string& key, bool value);
    void changeGuestPasscode();
    void resetGuestPasscode();

    Window* mWindow;
};

#endif // ES_APP_GUIS_GUI_ACCOUNTS_MENU_H
