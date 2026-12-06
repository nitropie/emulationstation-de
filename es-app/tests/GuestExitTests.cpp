//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuestExitTests.cpp
//
//  The Guest exit gate reads the supervisor-delivered flag and hash once and
//  removes the hash from the environment so emulator children cannot inherit it.
//

#include "TestHarness.h"

#include "profiles/GuestExit.h"

#include <cstdlib>
#include <string>

namespace
{
    class GuestEnvironment
    {
    public:
        GuestEnvironment()
        {
            unsetenv("NITROPIE_GUEST_REQUIRE_PASSCODE");
            unsetenv("NITROPIE_GUEST_PASSCODE_HASH");
            GuestExit::resetForTesting();
        }

        ~GuestEnvironment()
        {
            unsetenv("NITROPIE_GUEST_REQUIRE_PASSCODE");
            unsetenv("NITROPIE_GUEST_PASSCODE_HASH");
            GuestExit::resetForTesting();
        }
    };
} // namespace

TEST_CASE(guestExitVerifiesAndRemovesTheHash)
{
    GuestEnvironment environment;
    setenv("NITROPIE_GUEST_REQUIRE_PASSCODE", "1", 1);
    setenv("NITROPIE_GUEST_PASSCODE_HASH", "stored-hash", 1);

    GuestExit::initialize();
    EXPECT(GuestExit::required());
    EXPECT(GuestExit::available());
    EXPECT(GuestExit::hash() == "stored-hash");
    // An emulator child must never inherit the hash.
    EXPECT(getenv("NITROPIE_GUEST_PASSCODE_HASH") == nullptr);
}

TEST_CASE(guestExitIsOpenWhenTheRequirementIsDisabled)
{
    GuestEnvironment environment;
    setenv("NITROPIE_GUEST_REQUIRE_PASSCODE", "0", 1);
    setenv("NITROPIE_GUEST_PASSCODE_HASH", "stored-hash", 1);

    GuestExit::initialize();
    EXPECT(!GuestExit::required());
    EXPECT(GuestExit::available());
    EXPECT(GuestExit::hash().empty());
}

TEST_CASE(guestExitFailsClosedWithoutAHash)
{
    GuestEnvironment environment;
    setenv("NITROPIE_GUEST_REQUIRE_PASSCODE", "1", 1);

    GuestExit::initialize();
    EXPECT(GuestExit::required());
    EXPECT(!GuestExit::available());
    EXPECT(GuestExit::hash().empty());
}
