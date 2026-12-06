//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  KioskExit.h
//
//  The kiosk-exit gate for a permanent profile. The supervisor delivers the
//  live require_for_kiosk flag and, only while it is required, the stored
//  passcode hash to the profile child. The hash is read once at startup and
//  unset immediately so an emulator child can never inherit it.
//

#ifndef ES_APP_PROFILES_KIOSK_EXIT_H
#define ES_APP_PROFILES_KIOSK_EXIT_H

#include <string>

namespace KioskExit
{
    // Reads NITROPIE_REQUIRE_KIOSK and NITROPIE_PASSCODE_HASH once, then removes
    // the hash from the environment. Safe to call more than once; call it before
    // anything can spawn an emulator.
    void initialize();

    // True when leaving kiosk mode requires the configured passcode.
    bool required();

    // True when the exit gate can be satisfied: either no passcode is required
    // or the supervisor delivered a well-formed hash. Fails closed when the hash
    // is missing or malformed.
    bool available();

    // The authoritative stored hash, empty when none was delivered or it did not
    // parse.
    const std::string& hash();

    // Applies the gate the live daemon returned from a set-passcode call, so
    // the running session can honour the new requirement without a relaunch.
    // An empty or malformed hash leaves the gate unavailable (fail closed).
    void applyGate(bool required, const std::string& stored, std::string& error);

    // Test seam.
    void resetForTesting();
} // namespace KioskExit

#endif // ES_APP_PROFILES_KIOSK_EXIT_H
