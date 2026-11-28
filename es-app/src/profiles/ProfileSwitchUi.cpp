//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSwitchUi.cpp
//

#include "profiles/ProfileSwitchUi.h"

#include "utils/LocalizationUtil.h"

#include <algorithm>

namespace
{
    bool contains(const std::string& text, const char* needle)
    {
        return text.find(needle) != std::string::npos;
    }

    bool startsWith(const std::string& text, const char* prefix)
    {
        return text.rfind(prefix, 0) == 0;
    }
} // namespace

namespace ProfileSwitchUi
{
    bool isMenuEntryVisible(const bool switchEnabled,
                            const bool chooserMode,
                            const std::size_t declaredProfiles,
                            const bool sessionResolved)
    {
        return switchEnabled && !chooserMode && declaredProfiles > 1 && sessionResolved;
    }

    StartAction kidStartAction(const bool kidMode,
                               const bool enableMenuKidMode,
                               const bool switchEnabled,
                               const bool chooserMode,
                               const std::size_t declaredProfiles,
                               const bool sessionResolved)
    {
        if (!kidMode || enableMenuKidMode)
            return StartAction::NormalMenu;
        return isMenuEntryVisible(switchEnabled, chooserMode, declaredProfiles, sessionResolved) ?
                   StartAction::ReducedSwitchMenu :
                   StartAction::NoOp;
    }

    Decision decide(const std::string& targetId,
                    const std::string& activeId,
                    const std::vector<std::string>& catalogIds)
    {
        if (targetId == activeId)
            return Decision::NoOp;
        if (std::find(catalogIds.cbegin(), catalogIds.cend(), targetId) == catalogIds.cend())
            return Decision::Invalid;
        return Decision::Request;
    }

    std::string failureText(const std::string& error)
    {
        if (contains(error, "game-launched"))
            return _("A game is running. Close it before switching profiles.");
        if (contains(error, "modal-dialog"))
            return _("Close the open dialog before switching profiles.");
        if (contains(error, "collection-edit"))
            return _("Finish editing the collection before switching profiles.");
        if (contains(error, "background-command"))
            return _("Wait for the background command to finish before switching profiles.");
        if (contains(error, "pending-writes"))
            return _("The profile is still being saved. Try again in a moment.");

        if (startsWith(error, "the flush failed: ")) {
            return std::string {_("The profile could not be saved: ")} +
                   error.substr(std::string {"the flush failed: "}.size());
        }
        if (contains(error, "not in the profile catalog"))
            return _("That profile is no longer available.");
        if (error == "the target is already the active profile")
            return _("That profile is already active.");
        if (startsWith(error, "the switch environment") ||
            startsWith(error, "unknown session mode") ||
            startsWith(error, "the session nonce") ||
            startsWith(error, "the switch request path") ||
            startsWith(error, "the readiness descriptor") ||
            startsWith(error, "the session root") ||
            startsWith(error, "profile mode has no resolved session") ||
            startsWith(error, "a switch request is not available in chooser mode")) {
            return _("Profile switching is not available right now.");
        }

        return std::string {_("The profile switch failed: ")} + error;
    }
} // namespace ProfileSwitchUi
