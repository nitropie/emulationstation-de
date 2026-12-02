//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSwitchUi.cpp
//

#include "profiles/ProfileSwitchUi.h"

#include "utils/LocalizationUtil.h"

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
    bool isLogoutVisible(const bool switchEnabled,
                         const bool chooserMode,
                         const bool sessionResolved)
    {
        // LOGOUT is available to every resolved authenticated session, including
        // the last declared profile; only legacy/chooser/unresolved sessions lack
        // it. The kiosk guard lives in the dispatch predicate.
        return switchEnabled && !chooserMode && sessionResolved;
    }

    std::string failureText(const std::string& error)
    {
        if (contains(error, "game-launched"))
            return _("A game is running. Close it before logging out.");
        if (contains(error, "modal-dialog"))
            return _("Close the open dialog before logging out.");
        if (contains(error, "collection-edit"))
            return _("Finish editing the collection before logging out.");
        if (contains(error, "background-command"))
            return _("Wait for the background command to finish before logging out.");
        if (contains(error, "pending-writes"))
            return _("The profile is still being saved. Try again in a moment.");

        if (startsWith(error, "the flush failed: ")) {
            return std::string {_("The profile could not be saved: ")} +
                   error.substr(std::string {"the flush failed: "}.size());
        }
        if (startsWith(error, "the switch environment") ||
            startsWith(error, "unknown session mode") ||
            startsWith(error, "the session nonce") ||
            startsWith(error, "the switch request path") ||
            startsWith(error, "the readiness descriptor") ||
            startsWith(error, "the session root") ||
            startsWith(error, "profile mode has no resolved session") ||
            startsWith(error, "a logout request is not available in chooser mode")) {
            return _("Logging out is not available right now.");
        }

        return std::string {_("Could not log out: ")} + error;
    }
} // namespace ProfileSwitchUi
