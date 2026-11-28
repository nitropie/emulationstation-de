//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSwitchUiTests.cpp
//
//  Test cases for the SWITCH PROFILE rules: visibility, the three-way decision and the exact
//  user-facing refusal sentences.
//

#include "TestHarness.h"

#include "profiles/ProfileSwitchUi.h"

#include <string>
#include <vector>

namespace
{
    using ProfileSwitchUi::Decision;

    std::vector<std::string> catalog()
    {
        return {"aaa11111-1111-4111-8111-111111111111",
                "bbb22222-2222-4222-8222-222222222222"};
    }
} // namespace

TEST_CASE(profileSwitchUiVisibilityMatrix)
{
    // Two declared profiles, a usable switch environment and a resolved session.
    EXPECT(ProfileSwitchUi::isMenuEntryVisible(true, false, 2, true));
    EXPECT(ProfileSwitchUi::isMenuEntryVisible(true, false, 6, true));

    // Legacy mode: the switch environment is not present.
    EXPECT(!ProfileSwitchUi::isMenuEntryVisible(false, false, 2, true));
    // Chooser mode: never.
    EXPECT(!ProfileSwitchUi::isMenuEntryVisible(true, true, 2, true));
    // One or zero profiles: nothing to switch to.
    EXPECT(!ProfileSwitchUi::isMenuEntryVisible(true, false, 1, true));
    EXPECT(!ProfileSwitchUi::isMenuEntryVisible(true, false, 0, true));
    // An unresolved session cannot switch either.
    EXPECT(!ProfileSwitchUi::isMenuEntryVisible(true, false, 2, false));
}

TEST_CASE(profileSwitchUiKidStartMatrix)
{
    // Non-kid modes always behave as upstream: Start opens the normal menu, whether or not the
    // switch environment is usable and whatever the profile count is.
    for (const bool enable : {false, true}) {
        for (const std::size_t count : {0U, 1U, 2U, 6U}) {
            for (const bool enabled : {false, true}) {
                for (const bool chooser : {false, true}) {
                    for (const bool resolved : {false, true}) {
                        EXPECT(ProfileSwitchUi::kidStartAction(false, enable, enabled, chooser,
                                                               count, resolved) ==
                               ProfileSwitchUi::StartAction::NormalMenu);
                    }
                }
            }
        }
    }

    // Kid mode with EnableMenuKidMode always uses the normal kid menu, even with one profile.
    EXPECT(ProfileSwitchUi::kidStartAction(true, true, true, false, 2, true) ==
           ProfileSwitchUi::StartAction::NormalMenu);
    EXPECT(ProfileSwitchUi::kidStartAction(true, true, false, false, 1, true) ==
           ProfileSwitchUi::StartAction::NormalMenu);

    // Kid mode without EnableMenuKidMode: only a usable switch entry opens the reduced menu.
    EXPECT(ProfileSwitchUi::kidStartAction(true, false, true, false, 2, true) ==
           ProfileSwitchUi::StartAction::ReducedSwitchMenu);
    EXPECT(ProfileSwitchUi::kidStartAction(true, false, true, false, 6, true) ==
           ProfileSwitchUi::StartAction::ReducedSwitchMenu);

    // Everything else is a no-op, exactly as upstream.
    EXPECT(ProfileSwitchUi::kidStartAction(true, false, true, false, 1, true) ==
           ProfileSwitchUi::StartAction::NoOp);
    EXPECT(ProfileSwitchUi::kidStartAction(true, false, true, false, 0, true) ==
           ProfileSwitchUi::StartAction::NoOp);
    EXPECT(ProfileSwitchUi::kidStartAction(true, false, false, false, 2, true) ==
           ProfileSwitchUi::StartAction::NoOp);
    EXPECT(ProfileSwitchUi::kidStartAction(true, false, true, true, 2, true) ==
           ProfileSwitchUi::StartAction::NoOp);
    EXPECT(ProfileSwitchUi::kidStartAction(true, false, true, false, 2, false) ==
           ProfileSwitchUi::StartAction::NoOp);
}

TEST_CASE(profileSwitchUiDecide)
{
    const std::string active {"aaa11111-1111-4111-8111-111111111111"};
    const std::string other {"bbb22222-2222-4222-8222-222222222222"};

    EXPECT(ProfileSwitchUi::decide(active, active, catalog()) == Decision::NoOp);
    EXPECT(ProfileSwitchUi::decide(other, active, catalog()) == Decision::Request);
    EXPECT(ProfileSwitchUi::decide("ccc33333-3333-4333-8333-333333333333", active, catalog()) ==
           Decision::Invalid);
    EXPECT(ProfileSwitchUi::decide("", active, catalog()) == Decision::Invalid);
    EXPECT(ProfileSwitchUi::decide(active, active, {}) == Decision::NoOp);
}

TEST_CASE(profileSwitchUiFailureText)
{
    EXPECT(ProfileSwitchUi::failureText("the frontend is not idle: game-launched") ==
           "A game is running. Close it before switching profiles.");
    EXPECT(ProfileSwitchUi::failureText("the frontend stopped being idle: modal-dialog") ==
           "Close the open dialog before switching profiles.");
    EXPECT(ProfileSwitchUi::failureText("the frontend is not idle: collection-edit") ==
           "Finish editing the collection before switching profiles.");
    EXPECT(ProfileSwitchUi::failureText("the frontend is not idle: background-command") ==
           "Wait for the background command to finish before switching profiles.");
    EXPECT(ProfileSwitchUi::failureText("the frontend is not idle: pending-writes") ==
           "The profile is still being saved. Try again in a moment.");

    EXPECT(ProfileSwitchUi::failureText("the flush failed: overlays: snes: disk full; ") ==
           "The profile could not be saved: overlays: snes: disk full; ");

    EXPECT(ProfileSwitchUi::failureText("the target is not in the profile catalog") ==
           "That profile is no longer available.");
    EXPECT(ProfileSwitchUi::failureText("the target is already the active profile") ==
           "That profile is already active.");

    for (const std::string error : {
             "the switch environment is not present",
             "unknown session mode \"bogus\"",
             "the session nonce is missing or not 128-bit hex",
             "the switch request path is missing or not absolute",
             "the readiness descriptor is missing or invalid",
             "the session root is missing",
             "profile mode has no resolved session",
             "a switch request is not available in chooser mode",
         }) {
        EXPECT(ProfileSwitchUi::failureText(error) ==
               "Profile switching is not available right now.");
    }

    EXPECT(ProfileSwitchUi::failureText("something unexpected") ==
           "The profile switch failed: something unexpected");
}
