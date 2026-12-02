//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileSecurity.h
//
//  The self-only passcode and security screen of a live permanent profile.
//  Every change is published as a set-passcode request and decided by the
//  supervisor; the frontend never writes the profile database.
//

#ifndef ES_APP_GUIS_GUI_PROFILE_SECURITY_H
#define ES_APP_GUIS_GUI_PROFILE_SECURITY_H

#include "guis/GuiSettings.h"

class Window;

class GuiProfileSecurity : public GuiSettings
{
public:
    GuiProfileSecurity();

private:
    void changePasscode();
    void requestClear();
    void submitClear();
    void toggleLogin();
    void toggleKiosk();
    void submit(bool clearPasscode,
                bool requireForLogin,
                bool hasRequireForLogin,
                bool requireForKiosk,
                bool hasRequireForKiosk,
                const std::string& passcode);

    Window* mWindow;
    bool mAdmin {false};
    bool mHasPasscode {false};
    bool mRequireForLogin {false};
    bool mRequireForKiosk {false};
};

#endif // ES_APP_GUIS_GUI_PROFILE_SECURITY_H
