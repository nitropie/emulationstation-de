//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSwitchUi.h
//
//  Pure rules for the LOGOUT entry: when it is visible and how a refused logout is described to
//  the user. No GUI comes from this file, so the rules can be tested in the plain es-app
//  harness.
//

#ifndef ES_APP_PROFILES_PROFILE_SWITCH_UI_H
#define ES_APP_PROFILES_PROFILE_SWITCH_UI_H

#include <string>

namespace ProfileSwitchUi
{
    // LOGOUT is offered in every resolved authenticated profile session, including
    // the last declared profile. It is never shown in chooser mode or while the
    // session environment is unavailable; the kiosk denial lives in the dispatch
    // predicate.
    bool isLogoutVisible(bool switchEnabled, bool chooserMode, bool sessionResolved);

    // A user-facing sentence for a refused logout. The blocker names and the flush failure are
    // the ones the client reports; unknown text falls back to a generic sentence.
    std::string failureText(const std::string& error);
} // namespace ProfileSwitchUi

#endif // ES_APP_PROFILES_PROFILE_SWITCH_UI_H
