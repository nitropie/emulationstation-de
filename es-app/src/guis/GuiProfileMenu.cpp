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

    addActionRow(*this, _("NAME AND AVATAR"), [this] { mWindow->pushGui(new GuiProfile()); },
                 mMenuColorPrimary);

    if (SessionAction::isAvailable()) {
        addActionRow(*this, _("PASSCODE AND SECURITY"),
                     [this] { mWindow->pushGui(new GuiProfileSecurity()); }, mMenuColorPrimary);
    }

    // Kiosk is a temporary session override and its entry belongs to PROFILE.
    if (ProfileRbac::canEnterKiosk(rbac)) {
        addActionRow(*this, _("ENTER KIOSK"), [this] { enterKiosk(); }, mMenuColorPrimary);
    }

    if (GuiHistory::visible()) {
        addActionRow(*this, _("CONFIGURATION HISTORY"),
                     [this] { mWindow->pushGui(new GuiConfigurationHistory()); },
                     mMenuColorPrimary);
    }

    if (ProfileRbac::canResetProfileSettings(rbac)) {
        addActionRow(*this, _("RESET PROFILE SETTINGS"), [this] { resetToSeed(); },
                     mMenuColorPrimary);
    }

    if (ProfileRbac::canDeleteOwnProfile(rbac) && SessionAction::isAvailable()) {
        addActionRow(*this, _("DELETE PROFILE"), [this] { requestDelete(); }, mMenuColorPrimary);
    }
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
    mWindow->pushGui(new GuiMsgBox(
        _("RESET EVERY UI SETTING TO THE DEVICE DEFAULTS? SAVES AND PROFILE DETAILS ARE KEPT"),
        _("YES"), [this] { resetToSeedConfirmed(); }, _("NO"), nullptr));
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
