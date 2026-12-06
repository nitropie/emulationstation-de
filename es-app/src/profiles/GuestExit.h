//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuestExit.h
//
//  The Guest exit gate. The supervisor delivers the authoritative
//  GuestRequirePasscode flag and, only while it is required, the stored
//  passcode hash to the Guest child. The hash is read once at startup and
//  unset immediately so an emulator child can never inherit it.
//

#ifndef ES_APP_PROFILES_GUEST_EXIT_H
#define ES_APP_PROFILES_GUEST_EXIT_H

#include <string>

namespace GuestExit
{
    // Reads NITROPIE_GUEST_REQUIRE_PASSCODE and NITROPIE_GUEST_PASSCODE_HASH
    // once, then removes the hash from the environment. Safe to call more than
    // once; call it before anything can spawn an emulator.
    void initialize();

    // True when leaving the Guest session requires the configured passcode.
    bool required();

    // True when the exit gate can be satisfied: either no passcode is required
    // or the supervisor delivered a hash. Fails closed when a hash is missing.
    bool available();

    // The authoritative stored hash, empty when none was delivered.
    const std::string& hash();

    // Test seam.
    void resetForTesting();
} // namespace GuestExit

#endif // ES_APP_PROFILES_GUEST_EXIT_H
