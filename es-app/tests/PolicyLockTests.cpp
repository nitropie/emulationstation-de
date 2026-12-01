//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PolicyLockTests.cpp
//
//  Unit tests for the policy lock that the settings menus apply to appliance-owned keys, and
//  for the save-pass write guard that keeps a save lambda from mutating an enforced value.
//

#include "TestHarness.h"

#include "Settings.h"
#include "guis/GuiSettings.h"

#include <set>
#include <string>

namespace
{
    Settings* settings()
    {
        return Settings::getInstance();
    }

    void clearPolicyKeys()
    {
        settings()->setPolicyKeys({});
    }
} // namespace

TEST_CASE(policyRowStateLocksPolicyKeysAndLeavesOthersEditable)
{
    settings()->setPolicyKeys({"ShowHiddenFiles"});

    const GuiSettings::PolicyLockState locked {
        GuiSettings::policyLockState("ShowHiddenFiles")};
    EXPECT(locked.locked);
    EXPECT(!locked.enabled);
    EXPECT(locked.opacity == DISABLED_OPACITY);
    EXPECT(locked.editSuppressed);

    const GuiSettings::PolicyLockState free {GuiSettings::policyLockState("ShowHiddenGames")};
    EXPECT(!free.locked);
    EXPECT(free.enabled);
    EXPECT(free.opacity == 1.0f);
    EXPECT(!free.editSuppressed);

    // The decision is dynamic: dropping the key unlocks the row again.
    clearPolicyKeys();
    const GuiSettings::PolicyLockState unlocked {
        GuiSettings::policyLockState("ShowHiddenFiles")};
    EXPECT(!unlocked.locked);
    EXPECT(unlocked.enabled);
    EXPECT(unlocked.opacity == 1.0f);
}

TEST_CASE(policyLockedComponentIgnoresLaterEnable)
{
    // The dynamic re-enable guard lives in GuiComponent: a callback on an unlocked sibling may
    // call setEnabled(true), but a locked component stays disabled.
    GuiComponent component;
    EXPECT(component.getEnabled());
    component.setPolicyLocked(true);
    EXPECT(!component.getEnabled());
    component.setEnabled(true);
    EXPECT(!component.getEnabled());
    EXPECT(component.getPolicyLocked());
}

TEST_CASE(policyWriteGuardRejectsPolicyWritesAndAllowsOthers)
{
    settings()->setPolicyKeys({"ShowHiddenFiles"});
    const bool policyValue {settings()->getBool("ShowHiddenFiles")};
    const bool freeValue {settings()->getBool("ShowHiddenGames")};

    settings()->beginPolicyWriteGuard();
    // A policy write is rejected and the enforced value is unchanged.
    EXPECT(!settings()->setBool("ShowHiddenFiles", !policyValue));
    EXPECT(settings()->getBool("ShowHiddenFiles") == policyValue);
    // An unlocked sibling is still writable inside the same pass.
    EXPECT(settings()->setBool("ShowHiddenGames", !freeValue));
    settings()->endPolicyWriteGuard();

    EXPECT(settings()->getBool("ShowHiddenGames") == !freeValue);
    // Once the guard ends, the policy key becomes writable again.
    EXPECT(settings()->setBool("ShowHiddenFiles", !policyValue));
    EXPECT(settings()->getBool("ShowHiddenFiles") == !policyValue);

    // Restore the values the rest of the suite starts from.
    EXPECT(settings()->setBool("ShowHiddenFiles", policyValue));
    EXPECT(settings()->setBool("ShowHiddenGames", freeValue));
    clearPolicyKeys();
}
