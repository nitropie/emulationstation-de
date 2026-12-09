//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DaemonRpcSession.cpp
//
//  Eager, process-wide capture of the daemon session credentials. SessionAction resolves them for
//  the request writer and BluetoothManagerNitropied resolves them for the snapshot stream; both
//  must keep working after an emulator launch scrubbed the environment.
//

#include "profiles/DaemonRpcSession.h"

#include <cstdlib>
#include <mutex>

namespace
{
    std::mutex sMutex;
    bool sCaptured {false};
    DaemonRpcSession::Credentials sCredentials;

    const char* envOrEmpty(const char* name)
    {
        const char* value {std::getenv(name)};
        return value != nullptr ? value : "";
    }

    void captureLocked()
    {
        if (sCaptured)
            return;
        sCaptured = true;

        sCredentials.socketPath = envOrEmpty("NITROPIE_DAEMON_SOCKET");
        sCredentials.nonce = envOrEmpty("NITROPIE_SESSION_NONCE");
        // The same precedence SessionAction uses: onboarding wins over the chooser, and a profile
        // session is identified by its UUID.
        if (std::string {envOrEmpty("NITROPIE_ONBOARDING")} == "1")
            sCredentials.source = "onboarding";
        else if (std::string {envOrEmpty("NITROPIE_SESSION_MODE")} == "chooser")
            sCredentials.source = "chooser";
        else
            sCredentials.source = envOrEmpty("NITROPIE_PROFILE_ID");
    }
} // namespace

namespace DaemonRpcSession
{
    const Credentials& capture()
    {
        std::lock_guard<std::mutex> lock {sMutex};
        captureLocked();
        return sCredentials;
    }

    void scrubForEmulators()
    {
        {
            std::lock_guard<std::mutex> lock {sMutex};
            captureLocked();
        }
        unsetenv("NITROPIE_SESSION_NONCE");
        unsetenv("NITROPIE_DAEMON_SOCKET");
    }

    void resetForTesting()
    {
        std::lock_guard<std::mutex> lock {sMutex};
        sCaptured = false;
        sCredentials = Credentials {};
    }

} // namespace DaemonRpcSession
