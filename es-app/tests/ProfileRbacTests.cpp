//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileRbacTests.cpp
//
//  The four-role capability matrix (guest, user, admin and the in-memory kiosk
//  override) plus the role parser and the kiosk transition.
//

#include "TestHarness.h"

#include "profiles/ProfileRbac.h"

#include <cstdlib>
#include <string>

namespace
{
    using ProfileRbac::Role;
    using ProfileRbac::State;

    const State sGuest {Role::Guest, false};
    const State sUser {Role::User, false};
    const State sAdmin {Role::Admin, false};
    const State sKioskUser {Role::User, true};
    const State sKioskAdmin {Role::Admin, true};
    const State sStates[] {sGuest, sUser, sAdmin, sKioskUser, sKioskAdmin};

    class RoleEnvironment
    {
    public:
        explicit RoleEnvironment(const char* value)
        {
            if (value != nullptr)
                setenv("NITROPIE_PROFILE_ROLE", value, 1);
            else
                unsetenv("NITROPIE_PROFILE_ROLE");
            ProfileRbac::resetForTest();
        }

        ~RoleEnvironment()
        {
            unsetenv("NITROPIE_PROFILE_ROLE");
            ProfileRbac::resetForTest();
        }
    };
} // namespace

TEST_CASE(profileRbacCapabilityMatrix)
{
    // Browsing, favourites and volume are available to every role.
    for (const State& state : sStates) {
        EXPECT(ProfileRbac::canLaunchGames(state));
        EXPECT(ProfileRbac::canToggleFavorites(state));
        EXPECT(ProfileRbac::canAdjustVolume(state));
    }

    // EXIT KIOSK only exists while the override is active.
    EXPECT(ProfileRbac::canExitKiosk(sKioskUser));
    EXPECT(ProfileRbac::canExitKiosk(sKioskAdmin));
    EXPECT(!ProfileRbac::canExitKiosk(sGuest));
    EXPECT(!ProfileRbac::canExitKiosk(sUser));
    EXPECT(!ProfileRbac::canExitKiosk(sAdmin));

    // LOGOUT: Guest, user and admin; never kiosk.
    EXPECT(ProfileRbac::canLogout(sGuest));
    EXPECT(ProfileRbac::canLogout(sUser));
    EXPECT(ProfileRbac::canLogout(sAdmin));
    EXPECT(!ProfileRbac::canLogout(sKioskUser));
    EXPECT(!ProfileRbac::canLogout(sKioskAdmin));

    // Power: user and admin; never Guest or kiosk.
    EXPECT(ProfileRbac::canPowerAction(sUser));
    EXPECT(ProfileRbac::canPowerAction(sAdmin));
    EXPECT(!ProfileRbac::canPowerAction(sGuest));
    EXPECT(!ProfileRbac::canPowerAction(sKioskUser));
    EXPECT(!ProfileRbac::canPowerAction(sKioskAdmin));

    // Wi-Fi and Bluetooth: user and admin, not Guest or kiosk.
    EXPECT(ProfileRbac::canManageWifiBluetooth(sUser));
    EXPECT(ProfileRbac::canManageWifiBluetooth(sAdmin));
    EXPECT(!ProfileRbac::canManageWifiBluetooth(sGuest));
    EXPECT(!ProfileRbac::canManageWifiBluetooth(sKioskUser));
    EXPECT(!ProfileRbac::canManageWifiBluetooth(sKioskAdmin));

    // Own profile surface: settings, history, passcode, reset, self-delete and
    // global_unprivileged.
    for (const State& state : {sUser, sAdmin}) {
        EXPECT(ProfileRbac::canManageOwnSettings(state));
        EXPECT(ProfileRbac::canResetProfileSettings(state));
        EXPECT(ProfileRbac::canDeleteOwnProfile(state));
        EXPECT(ProfileRbac::canManageGlobalUnprivileged(state));
    }
    for (const State& state : {sGuest, sKioskUser, sKioskAdmin}) {
        EXPECT(!ProfileRbac::canManageOwnSettings(state));
        EXPECT(!ProfileRbac::canResetProfileSettings(state));
        EXPECT(!ProfileRbac::canDeleteOwnProfile(state));
        EXPECT(!ProfileRbac::canManageGlobalUnprivileged(state));
    }

    // Admin-only surface, and never through the kiosk override.
    for (const State& state : {sGuest, sUser, sKioskUser, sKioskAdmin}) {
        EXPECT(!ProfileRbac::canManageGlobalPrivileged(state));
        EXPECT(!ProfileRbac::canManageUsers(state));
        EXPECT(!ProfileRbac::canFactoryReset(state));
    }
    EXPECT(ProfileRbac::canManageGlobalPrivileged(sAdmin));
    EXPECT(ProfileRbac::canManageUsers(sAdmin));
    EXPECT(ProfileRbac::canFactoryReset(sAdmin));

    // Enter kiosk only from a permanent user or admin session.
    EXPECT(ProfileRbac::canEnterKiosk(sUser));
    EXPECT(ProfileRbac::canEnterKiosk(sAdmin));
    EXPECT(!ProfileRbac::canEnterKiosk(sGuest));
    EXPECT(!ProfileRbac::canEnterKiosk(sKioskUser));
    EXPECT(!ProfileRbac::canEnterKiosk(sKioskAdmin));
}

TEST_CASE(profileRbacRoleParsing)
{
    EXPECT(ProfileRbac::roleFromValue("guest", true) == Role::Guest);
    EXPECT(ProfileRbac::roleFromValue("user", true) == Role::User);
    EXPECT(ProfileRbac::roleFromValue("admin", true) == Role::Admin);
    // Missing or unknown: least privilege inside a profile session, upstream
    // full UI for a legacy desktop run.
    EXPECT(ProfileRbac::roleFromValue("", true) == Role::User);
    EXPECT(ProfileRbac::roleFromValue("", false) == Role::Admin);
    EXPECT(ProfileRbac::roleFromValue("bogus", true) == Role::User);
    EXPECT(ProfileRbac::roleFromValue("Admin", true) == Role::User);
    EXPECT(ProfileRbac::roleName(Role::Guest) == "guest");
    EXPECT(ProfileRbac::roleName(Role::User) == "user");
    EXPECT(ProfileRbac::roleName(Role::Admin) == "admin");
}

TEST_CASE(profileRbacKioskOverrideIsInMemory)
{
    RoleEnvironment environment {"admin"};
    EXPECT(ProfileRbac::permanentRole() == Role::Admin);
    EXPECT(!ProfileRbac::isKiosk());
    EXPECT(ProfileRbac::canPowerAction(ProfileRbac::current()));

    EXPECT(ProfileRbac::enterKiosk());
    EXPECT(ProfileRbac::isKiosk());
    EXPECT(!ProfileRbac::canLogout(ProfileRbac::current()));
    EXPECT(!ProfileRbac::canPowerAction(ProfileRbac::current()));
    EXPECT(ProfileRbac::canExitKiosk(ProfileRbac::current()));
    // The permanent role is unchanged underneath the override.
    EXPECT(ProfileRbac::permanentRole() == Role::Admin);

    ProfileRbac::exitKiosk();
    EXPECT(!ProfileRbac::isKiosk());
    EXPECT(ProfileRbac::canLogout(ProfileRbac::current()));
    EXPECT(ProfileRbac::canPowerAction(ProfileRbac::current()));
}

TEST_CASE(profileRbacGuestCannotEnterKiosk)
{
    RoleEnvironment environment {"guest"};
    EXPECT(ProfileRbac::permanentRole() == Role::Guest);
    EXPECT(!ProfileRbac::enterKiosk());
    EXPECT(!ProfileRbac::isKiosk());

    RoleEnvironment user {"user"};
    EXPECT(ProfileRbac::enterKiosk());
    // A second enter while kiosk is active is refused.
    EXPECT(!ProfileRbac::enterKiosk());
    ProfileRbac::exitKiosk();
    EXPECT(!ProfileRbac::isKiosk());
}
