//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiCredentialTests.cpp
//
//  The Wi-Fi thin client is initialized lazily, long after FileData::launchGame() has called
//  SessionAction::scrubForEmulators() for an emulator. The shared DaemonRpcSession cache must
//  still carry the socket, nonce and source, so the manager connects and sends commands after the
//  environment variables are gone.
//

#include "TestHarness.h"

#include "WifiMockServer.h"
#include "profiles/DaemonRpcSession.h"
#include "profiles/SessionAction.h"
#include "wifi/WifiManager.h"
#include "wifi/WifiManagerNitropied.h"

#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#if defined(WIFI_MANAGER_NITROPIED) || defined(WIFI_MANAGER_WPASUPPLICANT)

namespace
{
    constexpr const char* sNonce {"aaaabbbbccccddddeeeeffff00001111"};
    constexpr const char* sPassphrase {"correct horse battery staple"};

    const char* sSnapshot {
        R"({"available":true,"powered":true,"hardBlocked":false,)"
        R"("interfacePath":"/fi/w1/wpa_supplicant1/Interfaces/0","interfaceName":"wlan0",)"
        R"("state":"disconnected","scanning":false,"connected":false,"activeSsid":"",)"
        R"("ipAddress":"","lastError":"","failedSsid":"","lastErrorNeedsPasswordRetry":false,)"
        R"("errorSequence":0,"sequence":1,"networks":[]})"};

    bool waitForAvailable(const WifiManager& manager,
                          const std::chrono::milliseconds timeout = std::chrono::milliseconds {3000})
    {
        const auto deadline {std::chrono::steady_clock::now() + timeout};
        while (std::chrono::steady_clock::now() < deadline) {
            const std::shared_ptr<const WifiSnapshot> snapshot {manager.getSnapshot()};
            if (snapshot != nullptr && snapshot->available)
                return true;
            std::this_thread::yield();
        }
        return false;
    }
} // namespace

TEST_CASE(wifiManagerConnectsAfterSessionActionScrubbedTheCredentials)
{
    WifiMockServer server {sSnapshot};
    server.start();

    setenv("NITROPIE_DAEMON_SOCKET", server.socketPath().c_str(), 1);
    setenv("NITROPIE_SESSION_NONCE", sNonce, 1);
    setenv("NITROPIE_SESSION_MODE", "chooser", 1);
    setenv("NITROPIE_SWITCH_REQUEST", "/tmp/es-de-wifi-request.json", 1);
    unsetenv("NITROPIE_ONBOARDING");
    unsetenv("NITROPIE_PROFILE_ID");
    SessionAction::resetForTesting();

    // FileData::launchGame() runs this before every emulator. The manager is initialized only
    // when the Wi-Fi screen is opened afterwards, which may be after the game has exited.
    SessionAction::scrubForEmulators();
    EXPECT(std::getenv("NITROPIE_DAEMON_SOCKET") == nullptr);
    EXPECT(std::getenv("NITROPIE_SESSION_NONCE") == nullptr);

    {
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitForAvailable(*manager));

        manager->connectWithPassword("Cafe", sPassphrase);
        EXPECT(server.waitForRequest("wifi-connect-with-password"));
        EXPECT(server.requestAt("wifi-connect-with-password").passphrase == sPassphrase);

        const WifiMockServer::Request subscribe {server.requestAt("subscribe")};
        EXPECT(subscribe.sourceProfileId == "chooser");
        EXPECT(subscribe.sessionNonce == sNonce);
        const WifiMockServer::Request command {server.requestAt("wifi-connect-with-password")};
        EXPECT(command.sourceProfileId == "chooser");
        EXPECT(command.sessionNonce == sNonce);
    }

    unsetenv("NITROPIE_DAEMON_SOCKET");
    unsetenv("NITROPIE_SESSION_NONCE");
    unsetenv("NITROPIE_SESSION_MODE");
    unsetenv("NITROPIE_SWITCH_REQUEST");
    SessionAction::resetForTesting();
}

#else

TEST_CASE(wifiManagerWithoutABackendIgnoresTheScrubbedSession)
{
    // A build without a Wi-Fi backend has nothing to connect; the null manager stays available
    // to the UI as unavailable and every action is a no-op.
    EXPECT(!WifiManager::hasBackend());
    SessionAction::scrubForEmulators();
    WifiManager& manager {WifiManager::getInstance()};
    EXPECT(!manager.isAvailable());
    manager.connectWithPassword("Cafe", sPassphrase);
    SessionAction::resetForTesting();
}

#endif // WIFI_MANAGER_NITROPIED || WIFI_MANAGER_WPASUPPLICANT
