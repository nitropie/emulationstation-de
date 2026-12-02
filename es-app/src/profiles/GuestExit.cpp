//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuestExit.cpp
//

#include "profiles/GuestExit.h"

#include <cstdlib>

namespace
{
    bool sInitialized {false};
    bool sRequired {false};
    std::string sHash;

    const char* envOrEmpty(const char* name)
    {
        const char* value {std::getenv(name)};
        return value != nullptr ? value : "";
    }
} // namespace

namespace GuestExit
{
    void initialize()
    {
        if (sInitialized)
            return;
        sInitialized = true;

        sRequired = std::string {envOrEmpty("NITROPIE_GUEST_REQUIRE_PASSCODE")} == "1";
        const std::string hash {envOrEmpty("NITROPIE_GUEST_PASSCODE_HASH")};
        if (sRequired && !hash.empty())
            sHash = hash;
        // The hash must never reach an emulator child.
        unsetenv("NITROPIE_GUEST_PASSCODE_HASH");
    }

    bool required()
    {
        return sRequired;
    }

    bool available()
    {
        return !sRequired || !sHash.empty();
    }

    const std::string& hash()
    {
        return sHash;
    }

    void resetForTesting()
    {
        sInitialized = false;
        sRequired = false;
        sHash.clear();
    }
} // namespace GuestExit
