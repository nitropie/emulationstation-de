//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSettingScopeDialog.h
//
//  Pattern B: the per-setting scope modal reached with Y. A profile override can
//  be removed (inherit the device default); an admin edits the device default
//  with the same native control the setting uses, or copies/resets it.
//

#ifndef ES_APP_GUIS_GUI_SETTING_SCOPE_DIALOG_H
#define ES_APP_GUIS_GUI_SETTING_SCOPE_DIALOG_H

#include "guis/GuiSettings.h"

#include <optional>

class Window;
class SwitchComponent;

class GuiSettingScopeDialog : public GuiSettings
{
public:
    GuiSettingScopeDialog(std::string key,
                         std::shared_ptr<GuiComponent> control,
                         GuiSettings* parent = nullptr);
    // Publishes the edited device default from the destructor body: the save
    // functions of the base class run after this object's members are destroyed.
    ~GuiSettingScopeDialog() override;
    std::string sceneState() const;

private:
    bool publishDefault(const std::optional<std::string>& value, const std::string& summary);

    Window* mWindow;
    GuiSettings* mParent;
    std::string mKey;
    std::shared_ptr<GuiComponent> mParentControl;
    std::shared_ptr<GuiComponent> mDeviceControl;
    std::shared_ptr<SwitchComponent> mEnforcement;
    std::string mDeviceInitial;
    std::string mFactoryValue;
    bool mEnforced {false};
    Settings::Type mType {Settings::Type::Bool};
    bool mApplyDevice {false};
};

#endif // ES_APP_GUIS_GUI_SETTING_SCOPE_DIALOG_H
