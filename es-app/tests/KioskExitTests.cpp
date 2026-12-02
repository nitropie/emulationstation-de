//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  KioskExitTests.cpp
//
//  The kiosk exit gate reads the supervisor-delivered flag and hash once,
//  validates the hash under the locked parameter set, and removes it from the
//  environment so emulator children cannot inherit it.
//

#include "TestHarness.h"

#include "profiles/KioskExit.h"
#include "profiles/PasscodeHash.h"

#include <cstdlib>
#include <string>

namespace
{
    class KioskEnvironment
    {
    public:
        KioskEnvironment()
        {
            unsetenv("NITROPIE_REQUIRE_KIOSK");
            unsetenv("NITROPIE_PASSCODE_HASH");
            KioskExit::resetForTesting();
        }

        ~KioskEnvironment()
        {
            unsetenv("NITROPIE_REQUIRE_KIOSK");
            unsetenv("NITROPIE_PASSCODE_HASH");
            KioskExit::resetForTesting();
        }
    };

    std::string validHash()
    {
        std::string stored;
        std::string error;
        if (!PasscodeHash::hash("123456", stored, error))
            return "";
        return stored;
    }
} // namespace

TEST_CASE(kioskExitHoldsAValidHashAndRemovesIt)
{
    KioskEnvironment environment;
    const std::string stored {validHash()};
    EXPECT(!stored.empty());
    setenv("NITROPIE_REQUIRE_KIOSK", "1", 1);
    setenv("NITROPIE_PASSCODE_HASH", stored.c_str(), 1);

    KioskExit::initialize();
    EXPECT(KioskExit::required());
    EXPECT(KioskExit::available());
    EXPECT(KioskExit::hash() == stored);
    // An emulator child must never inherit the hash.
    EXPECT(getenv("NITROPIE_PASSCODE_HASH") == nullptr);
}

TEST_CASE(kioskExitIsOpenWhenTheRequirementIsDisabled)
{
    KioskEnvironment environment;
    setenv("NITROPIE_REQUIRE_KIOSK", "0", 1);
    setenv("NITROPIE_PASSCODE_HASH", "not-a-locked-hash", 1);

    KioskExit::initialize();
    EXPECT(!KioskExit::required());
    EXPECT(KioskExit::available());
    EXPECT(KioskExit::hash().empty());
    EXPECT(getenv("NITROPIE_PASSCODE_HASH") == nullptr);
}

TEST_CASE(kioskExitFailsClosedWithoutAUsableHash)
{
    {
        KioskEnvironment environment;
        setenv("NITROPIE_REQUIRE_KIOSK", "1", 1);
        KioskExit::initialize();
        EXPECT(KioskExit::required());
        EXPECT(!KioskExit::available());
        EXPECT(KioskExit::hash().empty());
    }
    {
        KioskEnvironment environment;
        setenv("NITROPIE_REQUIRE_KIOSK", "1", 1);
        setenv("NITROPIE_PASSCODE_HASH", "pbkdf2_sha256$1$bad$bad", 1);
        KioskExit::initialize();
        EXPECT(KioskExit::required());
        EXPECT(!KioskExit::available());
        EXPECT(KioskExit::hash().empty());
        EXPECT(getenv("NITROPIE_PASSCODE_HASH") == nullptr);
    }
}
