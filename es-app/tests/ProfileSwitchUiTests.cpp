//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSwitchUiTests.cpp
//
//  Test cases for the LOGOUT rules: visibility and the exact user-facing refusal sentences.
//

#include "TestHarness.h"

#include "profiles/ProfileSwitchUi.h"

#include <string>

TEST_CASE(profileLogoutUiVisibilityMatrix)
{
    // A resolved authenticated session always offers LOGOUT, including the last
    // declared profile. The declared profile count is no longer an input.
    EXPECT(ProfileSwitchUi::isLogoutVisible(true, false, true));

    // Legacy mode: the session environment is not present.
    EXPECT(!ProfileSwitchUi::isLogoutVisible(false, false, true));
    // Chooser mode: never.
    EXPECT(!ProfileSwitchUi::isLogoutVisible(true, true, true));
    // An unresolved session cannot log out either.
    EXPECT(!ProfileSwitchUi::isLogoutVisible(true, false, false));
}

TEST_CASE(profileLogoutUiFailureText)
{
    using ProfileSwitchUi::failureText;

    EXPECT(failureText("the frontend is not idle: game-launched") ==
           "A game is running. Close it before logging out.");
    EXPECT(failureText("the frontend is not idle: modal-dialog") ==
           "Close the open dialog before logging out.");
    EXPECT(failureText("the frontend is not idle: collection-edit") ==
           "Finish editing the collection before logging out.");
    EXPECT(failureText("the frontend stopped being idle: background-command") ==
           "Wait for the background command to finish before logging out.");
    EXPECT(failureText("the frontend is not idle: pending-writes") ==
           "The profile is still being saved. Try again in a moment.");

    EXPECT(failureText("the flush failed: settings: disk full") ==
           "The profile could not be saved: settings: disk full");

    EXPECT(failureText("a logout request is not available in chooser mode") ==
           "Logging out is not available right now.");
    EXPECT(failureText("the switch environment is not usable") ==
           "Logging out is not available right now.");
    EXPECT(failureText("profile mode has no resolved session") ==
           "Logging out is not available right now.");

    EXPECT(failureText("something unexpected") == "Could not log out: something unexpected");
}
