//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileSwitch.h
//
//  The SWITCH PROFILE dialog: one row per declared profile in catalog order, the active profile
//  tagged, focus on the first other profile. Choosing a row closes the dialog and the invoking
//  menu before ProfileSwitch::requestSwitch runs, so the request never sees its own menus on the
//  GUI stack.
//

#ifndef ES_APP_GUIS_GUI_PROFILE_SWITCH_H
#define ES_APP_GUIS_GUI_PROFILE_SWITCH_H

#include "guis/GuiSettings.h"
#include "profiles/ProfileChooserModel.h"

#include <string>

class GuiMenu;

class GuiProfileSwitch : public GuiSettings
{
public:
    GuiProfileSwitch(GuiMenu* parentMenu, ProfileChooser::Model model);

private:
    void choose(const std::string& targetId);

    GuiMenu* mParentMenu;
    ProfileChooser::Model mModel;
    std::string mActiveId;
};

#endif // ES_APP_GUIS_GUI_PROFILE_SWITCH_H
