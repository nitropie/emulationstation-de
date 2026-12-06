//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  KioskExit.cpp
//

#include "profiles/KioskExit.h"

#include "profiles/PasscodeHash.h"

#include <cstdlib>
#include <vector>

namespace
{
    bool sInitialized {false};
    bool sRequired {false};
    bool sValid {false};
    std::string sHash;

    const char* envOrEmpty(const char* name)
    {
        const char* value {std::getenv(name)};
        return value != nullptr ? value : "";
    }
} // namespace

namespace KioskExit
{
    void initialize()
    {
        if (sInitialized)
            return;
        sInitialized = true;

        sRequired = std::string {envOrEmpty("NITROPIE_REQUIRE_KIOSK")} == "1";
        const std::string hash {envOrEmpty("NITROPIE_PASSCODE_HASH")};
        if (!hash.empty()) {
            std::vector<unsigned char> salt;
            std::vector<unsigned char> derivedKey;
            std::string error;
            // A malformed hash must never leave a half-usable gate: it is held
            // only when it parses under the locked parameter set.
            if (PasscodeHash::parseStored(hash, salt, derivedKey, error)) {
                sHash = hash;
                sValid = true;
            }
        }
        // The hash must never reach an emulator child.
        unsetenv("NITROPIE_PASSCODE_HASH");
    }

    bool required()
    {
        return sRequired;
    }

    bool available()
    {
        return !sRequired || sValid;
    }

    const std::string& hash()
    {
        return sHash;
    }

    void applyGate(const bool required, const std::string& stored, std::string& error)
    {
        error.clear();
        sInitialized = true;
        sRequired = required;
        sHash.clear();
        sValid = false;
        if (!required)
            return;
        std::vector<unsigned char> salt;
        std::vector<unsigned char> derivedKey;
        if (!PasscodeHash::parseStored(stored, salt, derivedKey, error)) {
            error = error.empty() ? "the live kiosk passcode hash is not usable" : error;
            return;
        }
        sHash = stored;
        sValid = true;
    }

    void resetForTesting()
    {
        sInitialized = false;
        sRequired = false;
        sValid = false;
        sHash.clear();
    }
} // namespace KioskExit
