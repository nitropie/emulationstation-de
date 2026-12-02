//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileRbac.h
//
//  Role-based capabilities for the appliance session. The permanent role is
//  guest, user or admin; kiosk is a temporary in-memory override of an active
//  user or admin session. Kiosk is never a client-supplied role and never
//  persisted.
//

#ifndef ES_APP_PROFILES_PROFILE_RBAC_H
#define ES_APP_PROFILES_PROFILE_RBAC_H

#include <string>

namespace ProfileRbac
{
    enum class Role {
        Guest,
        User,
        Admin,
    };

    struct State {
        Role role;
        bool kiosk;
    };

    // Parses NITROPIE_PROFILE_ROLE. The appliance supervisor always exports it;
    // when it is absent a profile session is treated as a plain user and a
    // legacy desktop run as an admin (the upstream full UI).
    Role roleFromValue(const std::string& value, const bool profileMode);
    std::string roleName(Role role);

    // The pure capability matrix. Every menu gate and dispatch guard uses these,
    // so the model can be verified without a live window.
    bool canLaunchGames(const State& state);
    bool canToggleFavorites(const State& state);
    bool canAdjustVolume(const State& state);
    bool canExitKiosk(const State& state);
    bool canLogout(const State& state);
    bool canPowerAction(const State& state);
    bool canManageWifiBluetooth(const State& state);
    bool canManageOwnSettings(const State& state);
    bool canResetProfileSettings(const State& state);
    bool canDeleteOwnProfile(const State& state);
    bool canManageGlobalUnprivileged(const State& state);
    bool canManageGlobalPrivileged(const State& state);
    bool canManageUsers(const State& state);
    bool canFactoryReset(const State& state);
    bool canEnterKiosk(const State& state);

    // Process-wide state. The permanent role is read from the environment; the
    // kiosk override lives only in memory and dies with the process.
    State current();
    Role permanentRole();
    bool isKiosk();
    bool enterKiosk();
    void exitKiosk();
    void resetForTest();
} // namespace ProfileRbac

#endif // ES_APP_PROFILES_PROFILE_RBAC_H
