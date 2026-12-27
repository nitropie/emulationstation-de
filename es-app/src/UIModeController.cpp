//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UIModeController.cpp
//
//  Handling of the per-profile display mode (full and kid). Kid mode is a
//  reversible gamelist filter; kiosk is a ProfileRbac session override.
//

#include "UIModeController.h"

#include "FileFilterIndex.h"
#include "Log.h"
#include "SystemData.h"
#include "Window.h"
#include "utils/StringUtil.h"
#include "views/ViewController.h"

UIModeController::UIModeController() noexcept
{
    mCurrentUIMode = Settings::getInstance()->getString("UIMode");
    // FULL and KID are the only display modes. A legacy "kiosk" value is no
    // longer a UI mode; kiosk is a session override owned by ProfileRbac.
    if (mCurrentUIMode != "full" && mCurrentUIMode != "kid") {
        mCurrentUIMode = "full";
        Settings::getInstance()->setString("UIMode", mCurrentUIMode);
        Settings::getInstance()->saveFile();
    }
}

UIModeController* UIModeController::getInstance()
{
    static UIModeController instance;
    return &instance;
}

void UIModeController::monitorUIMode()
{
    std::string uimode = Settings::getInstance()->getString("UIMode");
    // UI mode was changed.
    if (uimode != mCurrentUIMode && !ViewController::getInstance()->isCameraMoving()) {
        mCurrentUIMode = uimode;
        // Reset filters and sort gamelists (which will update the game counter).
        for (SystemData* system : SystemData::sHiddenGameSystems) {
            system->sortSystem(false);
            system->getIndex()->resetFilters();
        }
        for (auto it = SystemData::sSystemVector.cbegin(); // Line break.
             it != SystemData::sSystemVector.cend(); ++it) {
            (*it)->sortSystem(true);
            (*it)->getIndex()->resetFilters();
            if ((*it)->getThemeFolder() == "custom-collections") {
                for (FileData* customSystem : (*it)->getRootFolder()->getChildrenListToDisplay())
                    customSystem->getSystem()->getIndex()->resetFilters();
            }
        }
        ViewController::getInstance()->ReloadAndGoToStart();
    }
}

bool UIModeController::isUIModeFull()
{
    // The full menu surface is available in both display modes. Kid mode is a
    // per-profile gamelist filter (kidgame) and never blocks the menus, so the
    // user can always switch back to FULL.
    return mCurrentUIMode == "full" || mCurrentUIMode == "kid";
}

bool UIModeController::isUIModeKid()
{
    return mCurrentUIMode == "kid";
}
