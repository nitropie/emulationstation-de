//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UIModeController.h
//
//  Handling of the per-profile display mode (full and kid). Kid mode is a
//  reversible gamelist filter; kiosk is a ProfileRbac session override.
//

#ifndef ES_APP_UI_MODE_CONTROLLER_H
#define ES_APP_UI_MODE_CONTROLLER_H

#include <string>
#include <vector>

class FileData;
class InputConfig;
class ViewController;

struct Input;

class UIModeController
{
public:
    static UIModeController* getInstance();

    // Check for change in UI mode.
    void monitorUIMode();

    // The menu surface is no longer reduced by the Kid display filter; Kid mode
    // only filters the gamelists by the kidgame metadata.
    bool isUIModeFull();
    bool isUIModeKid();

    void setCurrentUIMode(const std::string& mode) { mCurrentUIMode = mode; }

private:
    UIModeController() noexcept;

    std::string mCurrentUIMode;
};

#endif // ES_APP_UI_MODE_CONTROLLER_H
