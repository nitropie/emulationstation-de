//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiDeviceSettings.h
//
//  The DEVICE SETTINGS screens. The device database is read through the
//  read-only DeviceSettingsStore; every write and rollback is a supervisor
//  action. Users see the unprivileged scope; admins also see the privileged
//  scope and the default profile seed.
//

#ifndef ES_APP_GUIS_GUI_DEVICE_SETTINGS_H
#define ES_APP_GUIS_GUI_DEVICE_SETTINGS_H

#include "guis/GuiSettings.h"
#include "profiles/DeviceSettingsStore.h"
#include "profiles/SessionAction.h"

#include <string>
#include <vector>

class Window;

class GuiDeviceSettings : public GuiSettings
{
public:
    GuiDeviceSettings();

private:
    Window* mWindow;
};

class GuiDeviceSettingsScope : public GuiSettings
{
public:
    GuiDeviceSettingsScope(std::string scope, std::string title);

private:
    void submitSetting(const DeviceSettings::Setting& setting);
    void changeGuestPasscode();
    void openValueEditor(const DeviceSettings::Setting& setting);
    void addHistoryRow();
    void publish(SessionAction::Request& request);

    Window* mWindow;
    std::string mScope;
};

class GuiDeviceUsers : public GuiSettings
{
public:
    GuiDeviceUsers();

private:
    Window* mWindow;
};

class GuiFactoryReset : public GuiSettings
{
public:
    GuiFactoryReset();

private:
    void firstConfirm();
    void secondConfirm();
    void requestPasscode();
    void submit(const std::string& passcode);

    Window* mWindow;
};

class GuiDeviceSettingsHistory : public GuiSettings
{
public:
    GuiDeviceSettingsHistory(std::string scope, std::string title);

private:
    void rollback(long long revisionId);
    void publish(long long revisionId);

    Window* mWindow;
    std::string mScope;
};

#endif // ES_APP_GUIS_GUI_DEVICE_SETTINGS_H
