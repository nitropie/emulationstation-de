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
#include "profiles/HistoryRefresh.h"
#include "profiles/RevisionStore.h"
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
    void buildRows();
    void rebuild();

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

template <typename T> class OptionListComponent;

class GuiUnifiedHistory : public GuiSettings
{
public:
    // `initialScope` is the entry scope: "profile", "defaults" or "global_privileged".
    explicit GuiUnifiedHistory(std::string initialScope = "profile");

    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    enum class Filter { all, ui, profile, systems, games };

    void buildRows();
    void buildProfileRows();
    void rebuild();
    void applyEffects(const ProfileHistory::Effects& effects);
    void applyProfileEffects(const ProfileHistory::Effects& effects,
                             const RevisionRecord& record);
    void restore(const std::string& scope, long long revisionId, const std::string& summary,
                 const std::string& createdAt);
    void publishRestore(const std::string& scope, long long revisionId);
    void openProfileActions(const RevisionRecord& record);
    void restoreProfile(const RevisionRecord& record);
    void labelProfile(const RevisionRecord& record);
    void pinProfile(const RevisionRecord& record, bool pinned);
    std::string profileScopeLabel(const RevisionRecord& record) const;
    std::set<RevisionScopeType> profileFilter() const;

    Window* mWindow;
    std::string mScope;
    std::string mPendingScope;
    bool mScopePending {false};
    Filter mFilter {Filter::all};
    Filter mPendingFilter {Filter::all};
    bool mFilterPending {false};
    bool mFocusFilter {false};
    int mPages {1};
    bool mHasOlder {false};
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
