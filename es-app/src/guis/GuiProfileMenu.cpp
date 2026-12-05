//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileMenu.cpp
//

#include "guis/GuiProfileMenu.h"

#include "Log.h"
#include "Settings.h"
#include "Window.h"
#include "components/TextComponent.h"
#include "guis/GuiCardDialog.h"
#include "guis/GuiDeviceSettings.h"
#include "guis/GuiHistory.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "guis/GuiProfile.h"
#include "guis/GuiProfileSecurity.h"
#include "profiles/HistoryRefresh.h"
#include "profiles/HistoryRefreshApply.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/SessionAction.h"
#include "utils/LocalizationUtil.h"
#include "ThemeData.h"
#include "UIModeController.h"
#include "views/ViewController.h"

#include <functional>
#include <memory>

namespace
{
    constexpr unsigned int sDimTextColor {0x8A8A8AFF};
    constexpr const char* sLock {"\uf023"};

    int adminCount()
    {
        int admins {0};
        for (const ProfileSession::CatalogEntry& entry : ProfileMode::session().catalog().profiles)
            if (entry.role == "admin")
                ++admins;
        return admins;
    }

    void addActionRow(GuiSettings& menu,
                      const std::string& label,
                      std::function<void()> action,
                      const unsigned int color)
    {
        ComponentListRow row;
        row.makeAcceptInputHandler(std::move(action));
        auto text = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM), color);
        text->setSelectable(true);
        row.addElement(text, true);
        menu.addRow(row);
    }
} // namespace

GuiProfileMenu::GuiProfileMenu()
    : GuiSettings(_("PROFILE"))
    , mWindow {Window::getInstance()}
{
    // GuiSettings::save() applies carried needs-flags only when at least one save function is
    // registered. This menu writes nothing itself, so the reset's reload has to reach the close
    // handler through a no-op; the same mechanic GuiHistory uses.
    addSaveFunc([] {});

    const ProfileRbac::State rbac {ProfileRbac::current()};

    addActionRow(*this, _("PROFILE INFO"), [this] { mWindow->pushGui(new GuiProfile()); },
                 mMenuColorPrimary);

    if (SessionAction::isAvailable()) {
        addActionRow(*this, _("SECURITY"),
                     [this] {
                         auto* security = new GuiProfileSecurity();
                         security->centerMenu(560.0f);
                         mWindow->pushGui(security);
                     },
                     mMenuColorPrimary);
    }

    // Kiosk is a temporary session override and its entry belongs to PROFILE.
    if (ProfileRbac::canEnterKiosk(rbac)) {
        addActionRow(*this, _("ENTER KIOSK"), [this] { enterKiosk(); }, mMenuColorPrimary);
    }

    if (GuiHistory::visible()) {
        // One HISTORY screen with an inline SCOPE selector. The profile scope is the entry
        // default; the admin scopes live in the same list instead of in a submenu chooser.
        addActionRow(*this, _("HISTORY"),
                     [this] { mWindow->pushGui(new GuiUnifiedHistory("profile")); },
                     mMenuColorPrimary);
    }

    if (ProfileRbac::canResetProfileSettings(rbac)) {
        addActionRow(*this, _("RESET PROFILE SETTINGS"), [this] { resetToSeed(); },
                     mMenuColorPrimary);
    }

    if (ProfileRbac::canDeleteOwnProfile(rbac) && SessionAction::isAvailable()) {
        const bool lastAdmin {ProfileRbac::permanentRole() == ProfileRbac::Role::Admin &&
                              adminCount() <= 1};
        if (!lastAdmin) {
            addActionRow(*this, _("DELETE PROFILE"), [this] { requestDelete(); },
                         mMenuColorPrimary);
        }
        else {
            // The guard answers with CANNOT DELETE PROFILE; the lock makes that visible first.
            ComponentListRow row;
            row.makeAcceptInputHandler([this] { requestDelete(); });
            auto label = std::make_shared<TextComponent>(_("DELETE PROFILE"),
                                                         Font::get(FONT_SIZE_MEDIUM),
                                                         sDimTextColor);
            label->setSelectable(true);
            row.addElement(label, true);
            auto lock = std::make_shared<TextComponent>(sLock, Font::get(FONT_SIZE_MEDIUM),
                                                        sDimTextColor);
            lock->setSelectable(false);
            row.addElement(lock, false);
            addRow(row);
        }
    }
    centerMenu(420.0f);
}

void GuiProfileMenu::enterKiosk()
{
    if (!ProfileRbac::enterKiosk())
        return;
    Window* window {mWindow};
    window->defer([window] {
        while (window->peekGui() != ViewController::getInstance())
            delete window->peekGui();
    });
}

void GuiProfileMenu::resetToSeed()
{
    mWindow->pushGui(new GuiCardDialog(
        _("RESET PROFILE SETTINGS?"),
        {_("Clear custom overrides and inherit device defaults"),
         _("for all settings?")},
        {{_("RESET"), [this] { resetToSeedConfirmed(); }}, {_("CANCEL"), nullptr}}));
}

void GuiProfileMenu::resetToSeedConfirmed()
{
    std::string error;
    if (!ProfileMode::flushForHistory(error)) {
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE PROFILE IS NOT USABLE") : error));
        return;
    }
    ProfileSettings::Store* store {ProfileMode::settingsStore()};
    if (store == nullptr) {
        mWindow->pushGui(new GuiMsgBox(_("THE PROFILE IS NOT USABLE")));
        return;
    }
    ProfileHistory::Effects effects;
    const CommitResult result {store->resetToSeed(&effects)};
    if (result.status == CommitStatus::failure) {
        mWindow->pushGui(new GuiMsgBox(
            result.error.empty() ? _("THE DEFAULTS COULD NOT BE RESTORED") : result.error));
        return;
    }
    if (result.status == CommitStatus::noOp) {
        mWindow->pushGui(new GuiMsgBox(_("THE DEFAULTS ARE ALREADY ACTIVE")));
        return;
    }

    ProfileHistory::UiSettingsRefresh refresh;
    refresh.locale = []() { Utils::Localization::setLocale(); };
    refresh.uiMode = []() {
        UIModeController::getInstance()->setCurrentUIMode(
            Settings::getInstance()->getString("UIMode"));
    };
    refresh.themeTransitions = []() { ThemeData::setThemeTransitions(); };
    refresh.menuColors = []() { ViewController::getInstance()->setMenuColors(); };
    refresh.reloadAll = []() { ViewController::getInstance()->reloadAll(); };
    refresh.invalidateBackground = []() { Window::getInstance()->invalidateCachedBackground(); };
    ProfileHistory::applyDirectEffects(refresh, effects);
    // The direct effects cover the theme transitions, menu colours and the reload; the flags
    // cover the theme's reload/navigation bits, which would otherwise be dropped and leave the
    // old theme on screen until the settings menu is reopened.
    ProfileHistory::applyScreenFlags(*this, effects);

    mWindow->pushGui(new GuiMsgBox(_("RESET TO DEVICE DEFAULTS")));
}

void GuiProfileMenu::requestDelete()
{
    const bool admin {ProfileRbac::permanentRole() == ProfileRbac::Role::Admin};
    if (admin) {
        if (adminCount() <= 1) {
            mWindow->pushGui(new GuiCardDialog(
                _("CANNOT DELETE PROFILE"),
                {_("This is the only admin profile."), _("Promote another user to admin first.")},
                {{_("OK"), nullptr}}));
            return;
        }
    }
    mWindow->pushGui(new GuiMsgBox(
        _("DELETE THIS PROFILE? ITS SETTINGS AND SAVES WILL BE REMOVED"), _("YES"),
        [this, admin] {
            if (!admin) {
                submitDelete(std::string());
                return;
            }
            // The supervisor verifies the admin passcode before any delete; the
            // digits are held only until the request is written.
            mWindow->pushGui(new GuiPasscodePrompt(
                GuiPasscodePrompt::Mode::Collect,
                [this](const std::string& digits) { submitDelete(digits); }, [] {}, true));
        },
        _("NO"), nullptr));
}

void GuiProfileMenu::submitDelete(const std::string& passcode)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::DeleteUser;
    request.targetUserId = ProfileMode::session().profileId();
    request.passcode = passcode;
    std::string error;
    if (!SessionAction::publish(request, error))
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE PROFILE WAS NOT DELETED") : error));
}
