//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileRbac.cpp
//
//  Role-based capabilities for the appliance session.
//

#include "profiles/ProfileRbac.h"

#include "Log.h"
#include "profiles/ProfileMode.h"

#include <cstdlib>

namespace
{
    // The kiosk override is a process-local flag, never persisted and never
    // accepted from the session request. It is cleared on exit/restart.
    bool sKiosk {false};
} // namespace

namespace ProfileRbac
{
    Role roleFromValue(const std::string& value, const bool profileMode)
    {
        if (value == "guest")
            return Role::Guest;
        if (value == "user")
            return Role::User;
        if (value == "admin")
            return Role::Admin;
        // The supervisor always exports the role for a profile session. Without
        // it, keep the upstream full UI for a desktop run and use the least
        // privileged permanent role inside a profile session.
        return profileMode ? Role::User : Role::Admin;
    }

    std::string roleName(const Role role)
    {
        switch (role) {
            case Role::Guest:
                return "guest";
            case Role::User:
                return "user";
            case Role::Admin:
                return "admin";
        }

        return "user";
    }

    Role permanentRole()
    {
        const char* value {std::getenv("NITROPIE_PROFILE_ROLE")};
        return roleFromValue(value != nullptr ? value : "", ProfileMode::isMode());
    }

    bool canLaunchGames(const State&)
    {
        return true;
    }

    bool canToggleFavorites(const State&)
    {
        return true;
    }

    bool canAdjustVolume(const State&)
    {
        return true;
    }

    bool canExitKiosk(const State& state)
    {
        return state.kiosk;
    }

    bool canLogout(const State& state)
    {
        // Guest LOGOUT is additionally passcode-gated by the Guest UX slice.
        return !state.kiosk;
    }

    bool canPowerAction(const State& state)
    {
        return !state.kiosk && state.role != Role::Guest;
    }

    bool canManageWifiBluetooth(const State& state)
    {
        return !state.kiosk && state.role != Role::Guest;
    }

    bool canManageOwnSettings(const State& state)
    {
        return !state.kiosk && state.role != Role::Guest;
    }

    bool canResetProfileSettings(const State& state)
    {
        return !state.kiosk && state.role != Role::Guest;
    }

    bool canDeleteOwnProfile(const State& state)
    {
        return !state.kiosk && state.role != Role::Guest;
    }

    bool canManageGlobalUnprivileged(const State& state)
    {
        return !state.kiosk && state.role != Role::Guest;
    }

    bool canManageGlobalPrivileged(const State& state)
    {
        return !state.kiosk && state.role == Role::Admin;
    }

    bool canManageUsers(const State& state)
    {
        return !state.kiosk && state.role == Role::Admin;
    }

    bool canFactoryReset(const State& state)
    {
        return !state.kiosk && state.role == Role::Admin;
    }

    bool canEnterKiosk(const State& state)
    {
        return !state.kiosk && state.role != Role::Guest;
    }

    State current()
    {
        return {permanentRole(), sKiosk};
    }

    bool isKiosk()
    {
        return sKiosk;
    }

    bool enterKiosk()
    {
        if (!canEnterKiosk(current())) {
            LOG(LogWarning) << "ProfileRbac: this session cannot enter kiosk mode";
            return false;
        }
        sKiosk = true;
        LOG(LogInfo) << "ProfileRbac: kiosk mode entered";
        return true;
    }

    void exitKiosk()
    {
        if (!sKiosk)
            return;
        sKiosk = false;
        LOG(LogInfo) << "ProfileRbac: kiosk mode exited";
    }

    void resetForTest()
    {
        sKiosk = false;
    }
} // namespace ProfileRbac
