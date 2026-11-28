//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSwitchUi.h
//
//  Pure rules for the SWITCH PROFILE menu entry: when it is visible, what a chosen row means,
//  and how a refused switch is described to the user. No GUI comes from this file, so the rules
//  can be tested in the plain es-app harness.
//

#ifndef ES_APP_PROFILES_PROFILE_SWITCH_UI_H
#define ES_APP_PROFILES_PROFILE_SWITCH_UI_H

#include <cstddef>
#include <string>
#include <vector>

namespace ProfileSwitchUi
{
    // The entry is offered only in a resolved profile session with a usable switch environment
    // and at least one other declared profile. It is never shown in chooser or legacy mode.
    bool isMenuEntryVisible(bool switchEnabled,
                            bool chooserMode,
                            std::size_t declaredProfiles,
                            bool sessionResolved);

    // The Start button in kid mode. With EnableMenuKidMode the normal kid menu applies; without
    // it Start opens only the reduced switch menu when switching is possible, and otherwise does
    // nothing (upstream behaviour). Non-kid modes always use the normal menu.
    enum class StartAction { NoOp, ReducedSwitchMenu, NormalMenu };

    StartAction kidStartAction(bool kidMode,
                               bool enableMenuKidMode,
                               bool switchEnabled,
                               bool chooserMode,
                               std::size_t declaredProfiles,
                               bool sessionResolved);

    enum class Decision {
        // The target is the active profile: close the menus and change nothing.
        NoOp,
        // The target is another declared profile: close the menus and request the switch.
        Request,
        // The target is not in the catalog.
        Invalid
    };

    Decision decide(const std::string& targetId,
                    const std::string& activeId,
                    const std::vector<std::string>& catalogIds);

    // A user-facing sentence for a ProfileSwitch refusal. The blocker names and the flush
    // failure are the ones the client reports; unknown text falls back to a generic sentence.
    std::string failureText(const std::string& error);
} // namespace ProfileSwitchUi

#endif // ES_APP_PROFILES_PROFILE_SWITCH_UI_H
