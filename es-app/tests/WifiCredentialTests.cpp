//  SPDX-License-Identifier: MIT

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

namespace
{
    constexpr const char* sPassphrase {"correct horse battery staple"};
}

#if defined(WIFI_MANAGER_NITROPIED)

namespace
{
    constexpr const char* sNonce {"aaaabbbbccccddddeeeeffff00001111"};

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
}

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
    EXPECT(!WifiManager::hasBackend());
    SessionAction::scrubForEmulators();
    WifiManager& manager {WifiManager::getInstance()};
    EXPECT(!manager.isAvailable());
    manager.connectWithPassword("Cafe", sPassphrase);
    SessionAction::resetForTesting();
}

#endif
