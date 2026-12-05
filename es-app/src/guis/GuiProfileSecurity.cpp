//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileSecurity.cpp
//

#include "guis/GuiProfileSecurity.h"

#include "Log.h"
#include "Window.h"
#include "components/SwitchComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiCardDialog.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiPasscodePrompt.h"
#include "profiles/KioskExit.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/SessionAction.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"

#include <functional>
#include <memory>

namespace
{
    constexpr unsigned int sDimTextColor {0x8A8A8AFF};
    constexpr const char* sLock {"\uf023"};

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

GuiProfileSecurity::GuiProfileSecurity()
    : GuiSettings(_("SECURITY"))
    , mWindow {Window::getInstance()}
{
    const ProfileSession::CatalogEntry& entry {ProfileMode::session().entry()};
    mAdmin = ProfileRbac::permanentRole() == ProfileRbac::Role::Admin;
    mHasPasscode = entry.hasPasscode;
    mRequireForLogin = entry.requireForLogin;
    mRequireForKiosk = entry.requireForKiosk;
    buildRows();
    refreshToggles();
}

void GuiProfileSecurity::buildRows()
{
    addActionRow(*this, mHasPasscode ? _("CHANGE PASSCODE") : _("SET PASSCODE"),
                 [this] { changePasscode(); }, mMenuColorPrimary);
    if (!mAdmin && mHasPasscode)
        addActionRow(*this, _("REMOVE PASSCODE"), [this] { requestClear(); }, mMenuColorPrimary);

    // Require passcode at login: always on for an admin, locked.
    {
        ComponentListRow row;
        auto label = std::make_shared<TextComponent>(_("REQUIRE PASSCODE AT LOGIN"),
                                                     Font::get(FONT_SIZE_MEDIUM),
                                                     mAdmin ? sDimTextColor : mMenuColorPrimary);
        label->setSelectable(!mAdmin);
        row.addElement(label, true);
        if (mAdmin) {
            const float scale {Renderer::getInstance()->getScreenWidth() / 1280.0f};
            auto spacer = std::make_shared<TextComponent>(
                "", Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f},
                glm::vec2 {14.0f * scale, 1.0f});
            spacer->setSelectable(false);
            row.addElement(spacer, false);
            auto lock = std::make_shared<TextComponent>(sLock, Font::get(FONT_SIZE_MEDIUM),
                                                        sDimTextColor);
            lock->setSelectable(false);
            row.addElement(lock, false);
            auto gap = std::make_shared<TextComponent>(
                "", Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_CENTER, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f},
                glm::vec2 {10.0f * scale, 1.0f});
            gap->setSelectable(false);
            row.addElement(gap, false);
        }
        mLoginToggle = std::make_shared<SwitchComponent>(mRequireForLogin);
        mLoginToggle->setCallback([this] { submit(false, !mRequireForLogin, true, false, false,
                                                  std::string()); });
        mLoginToggle->setEnabled(!mAdmin);
        row.addElement(mLoginToggle, false);
        addRow(row);
    }

    // Require passcode to exit kiosk: enabled only when a passcode exists.
    {
        ComponentListRow row;
        auto label = std::make_shared<TextComponent>(_("REQUIRE PASSCODE TO EXIT KIOSK"),
                                                     Font::get(FONT_SIZE_MEDIUM),
                                                     mHasPasscode ? mMenuColorPrimary :
                                                                    sDimTextColor);
        label->setSelectable(true);
        row.addElement(label, true);
        mKioskToggle = std::make_shared<SwitchComponent>(mRequireForKiosk);
        mKioskToggle->setCallback([this] { submit(false, false, false, !mRequireForKiosk, true,
                                                  std::string()); });
        mKioskToggle->setEnabled(mHasPasscode);
        row.addElement(mKioskToggle, false);
        addRow(row);
    }
}

void GuiProfileSecurity::rebuildRows()
{
    getMenu().clearRows();
    buildRows();
    // The switch constructor always paints off.svg; make the visible state match the row.
    refreshToggles();
    getMenu().getList()->refreshCursor();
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
    SessionAction::Result result;
    if (!SessionAction::publish(request, error, &result)) {
        mWindow->pushGui(new GuiCardDialog(_("SECURITY NOT UPDATED"),
                                           {error.empty() ? _("THE CHANGE WAS REFUSED") : error},
                                           {{_("OK"), nullptr}}));
        refreshToggles();
        return;
    }
    applyResult(result);
}

void GuiProfileSecurity::applyResult(const SessionAction::Result& result)
{
    if (!result.hasGates) {
        // The set-passcode contract always returns the committed row and its live gates.
        // An incomplete reply must not move the controls or the gate off the last committed
        // state, and the request is never a substitute for authority.
        mWindow->pushGui(new GuiCardDialog(
            _("SECURITY NOT UPDATED"), {_("THE SECURITY REPLY WAS INCOMPLETE")},
            {{_("OK"), nullptr}}));
        refreshToggles();
        return;
    }

    const bool wasPasscode {mHasPasscode};
    mHasPasscode = result.gateHasPasscode;
    mRequireForLogin = result.gateRequireForLogin;
    mRequireForKiosk = result.gateRequireForKiosk;

    // Keep the live exit gate on the committed state, including the committed hash.
    std::string gateError;
    KioskExit::applyGate(mRequireForKiosk,
                         mHasPasscode ? result.passcodeHash : std::string(), gateError);

    // A passcode set/clear rebuilds the action rows in place so SET, CHANGE and REMOVE match
    // the committed row without leaving the screen.
    if (wasPasscode != mHasPasscode)
        rebuildRows();
    else
        refreshToggles();
}

void GuiProfileSecurity::refreshToggles()
{
    if (mLoginToggle != nullptr)
        mLoginToggle->setState(mRequireForLogin);
    if (mKioskToggle != nullptr) {
        mKioskToggle->setState(mRequireForKiosk);
        mKioskToggle->setEnabled(mHasPasscode);
    }
}

std::string GuiProfileSecurity::sceneState() const
{
    return std::string {"security passcode="} + (mHasPasscode ? "true" : "false") +
           " login=" + (mRequireForLogin ? "on" : "off") + " login-locked=" +
           (mAdmin ? "true" : "false") + " kiosk=" +
           (mRequireForKiosk ? "on" : "off") + " kiosk-enabled=" +
           (mHasPasscode ? "true" : "false") + " gate-required=" +
           (KioskExit::required() ? "true" : "false") + " gate-available=" +
           (KioskExit::available() ? "true" : "false");
}
