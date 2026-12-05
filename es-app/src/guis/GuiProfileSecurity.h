//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileSecurity.h
//
//  SECURITY: native toggles and passcode changes, all committed over the
//  session socket and applied live without a relogin.
//

#ifndef ES_APP_GUIS_GUI_PROFILE_SECURITY_H
#define ES_APP_GUIS_GUI_PROFILE_SECURITY_H

#include "guis/GuiSettings.h"
#include "profiles/SessionAction.h"

#include <memory>

class SwitchComponent;
class Window;

class GuiProfileSecurity : public GuiSettings
{
public:
    GuiProfileSecurity();

    // The UI test driver asserts the live toggle and gate state as text.
    std::string sceneState() const;

private:
    void changePasscode();
    void requestClear();
    void submitClear();
    void submit(bool clearPasscode,
                bool requireForLogin,
                bool hasRequireForLogin,
                bool requireForKiosk,
                bool hasRequireForKiosk,
                const std::string& passcode);
    void applyResult(const SessionAction::Result& result, bool clearPasscode,
                     bool hasRequireForLogin, bool requireForLogin,
                     bool hasRequireForKiosk, bool requireForKiosk);
    void refreshToggles();
    void buildRows();
    void rebuildRows();

    Window* mWindow;
    bool mAdmin {false};
    bool mHasPasscode {false};
    bool mRequireForLogin {false};
    bool mRequireForKiosk {false};
    std::shared_ptr<SwitchComponent> mLoginToggle;
    std::shared_ptr<SwitchComponent> mKioskToggle;
};

#endif // ES_APP_GUIS_GUI_PROFILE_SECURITY_H
