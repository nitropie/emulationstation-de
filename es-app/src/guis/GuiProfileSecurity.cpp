//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileSecurity.cpp
//

#include "guis/GuiProfileSecurity.h"

#include "Log.h"
#include "Window.h"
#include "components/TextComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/SessionAction.h"
#include "utils/LocalizationUtil.h"

#include <functional>
#include <memory>

namespace
{
    constexpr unsigned int sDimTextColor {0x9A9AA8FF};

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

    void addStatusRow(GuiSettings& menu, const std::string& label)
    {
        ComponentListRow row;
        auto text = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                    sDimTextColor);
        text->setSelectable(false);
        row.addElement(text, true);
        menu.addRow(row);
    }
} // namespace

GuiProfileSecurity::GuiProfileSecurity()
    : GuiSettings(_("PASSCODE AND SECURITY"))
    , mWindow {Window::getInstance()}
{
    const ProfileSession::CatalogEntry& entry {ProfileMode::session().entry()};
    mAdmin = ProfileRbac::permanentRole() == ProfileRbac::Role::Admin;
    mHasPasscode = entry.hasPasscode;
    mRequireForLogin = entry.requireForLogin;
    mRequireForKiosk = entry.requireForKiosk;

    addActionRow(*this, mHasPasscode ? _("CHANGE PASSCODE") : _("SET PASSCODE"),
                 [this] { changePasscode(); }, mMenuColorPrimary);

    if (!mAdmin && mHasPasscode) {
        addActionRow(*this, _("REMOVE PASSCODE"), [this] { requestClear(); }, mMenuColorPrimary);
    }

    if (mAdmin) {
        // An admin always keeps the login requirement; there is no control to
        // weaken it.
        addStatusRow(*this, std::string {_("LOGIN PASSCODE")} + ": " + _("REQUIRED"));
    }
    else {
        addActionRow(*this,
                     std::string {_("LOGIN PASSCODE")} + ": " +
                         (mRequireForLogin ? _("ON") : _("OFF")),
                     [this] { toggleLogin(); }, mMenuColorPrimary);
    }

    addActionRow(*this,
                 std::string {_("KIOSK EXIT PASSCODE")} + ": " +
                     (mRequireForKiosk ? _("ON") : _("OFF")),
                 [this] { toggleKiosk(); }, mMenuColorPrimary);
}

void GuiProfileSecurity::changePasscode()
{
    mWindow->pushGui(new GuiPasscodePrompt(
        GuiPasscodePrompt::Mode::CollectNew,
        [this](const std::string& passcode) { submit(false, false, false, false, false, passcode); },
        [] {}, true));
}

void GuiProfileSecurity::requestClear()
{
    mWindow->pushGui(new GuiMsgBox(
        _("REMOVE THE PASSCODE? THE LOGIN AND KIOSK REQUIREMENTS ARE TURNED OFF"), _("YES"),
        [this] { submitClear(); }, _("NO"), nullptr));
}

void GuiProfileSecurity::submitClear()
{
    submit(true, false, false, false, false, std::string());
}

void GuiProfileSecurity::toggleLogin()
{
    if (!mRequireForLogin && !mHasPasscode) {
        mWindow->pushGui(new GuiMsgBox(_("SET A PASSCODE BEFORE REQUIRING IT AT LOGIN")));
        return;
    }
    submit(false, !mRequireForLogin, true, false, false, std::string());
}

void GuiProfileSecurity::toggleKiosk()
{
    if (!mRequireForKiosk && !mHasPasscode) {
        mWindow->pushGui(new GuiMsgBox(_("SET A PASSCODE BEFORE REQUIRING IT TO EXIT KIOSK")));
        return;
    }
    submit(false, false, false, !mRequireForKiosk, true, std::string());
}

void GuiProfileSecurity::submit(const bool clearPasscode,
                                const bool requireForLogin,
                                const bool hasRequireForLogin,
                                const bool requireForKiosk,
                                const bool hasRequireForKiosk,
                                const std::string& passcode)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::SetPasscode;
    request.passcode = passcode;
    request.clearPasscode = clearPasscode;
    request.hasClearPasscode = clearPasscode;
    request.requireForLogin = requireForLogin;
    request.hasRequireForLogin = hasRequireForLogin;
    request.requireForKiosk = requireForKiosk;
    request.hasRequireForKiosk = hasRequireForKiosk;
    std::string error;
    if (!SessionAction::publish(request, error))
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE PASSCODE WAS NOT CHANGED") : error));
}
