//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DaemonRpcSession.h
//
//  The credentials the launcher exported for the live session child. They are captured once, when
//  the first subsystem asks for them, and stay readable after SessionAction::scrubForEmulators()
//  removes them from the environment before an emulator is spawned.
//

#ifndef ES_CORE_PROFILES_DAEMON_RPC_SESSION_H
#define ES_CORE_PROFILES_DAEMON_RPC_SESSION_H

#include <string>

namespace DaemonRpcSession
{
    struct Credentials {
        // The nitropied socket, empty in an unsupervised desktop run.
        std::string socketPath;
        // The 128-bit session nonce, empty in an unsupervised desktop run.
        std::string nonce;
        // The source the supervisor expects: "chooser", "onboarding" or the live profile UUID.
        std::string source;
    };

    // Captures the launcher environment once and returns the cached credentials. Safe to call
    // from any thread; later calls never read the environment again.
    const Credentials& capture();

    // Captures the credentials, then removes NITROPIE_DAEMON_SOCKET and NITROPIE_SESSION_NONCE
    // from the environment so a spawned emulator cannot speak for the live child.
    void scrubForEmulators();

    // Test seam: forgets the cached credentials so the next capture reads the environment again.
    void resetForTesting();

} // namespace DaemonRpcSession

#endif // ES_CORE_PROFILES_DAEMON_RPC_SESSION_H
