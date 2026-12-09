//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  BluetoothCredentialTests.cpp
//
//  The Bluetooth thin client is initialized lazily, long after FileData::launchGame() has called
//  SessionAction::scrubForEmulators() for an emulator. The shared DaemonRpcSession cache must
//  still carry the socket, nonce and source, so the manager connects and sends commands after the
//  environment variables are gone.
//

#include "TestHarness.h"

#include "BluetoothMockServer.h"
#include "bluetooth/BluetoothManager.h"
#include "profiles/DaemonRpcSession.h"
#include "profiles/SessionAction.h"

#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <thread>

#if defined(BLUETOOTH_MANAGER_NITROPIED)

namespace
{
    constexpr const char* sNonce {"aaaabbbbccccddddeeeeffff00001111"};

    const char* sSnapshot {
        R"({"available":true,"powered":true,"adapterPath":"/org/bluez/hci0",)"
        R"("adapterName":"amalthea","adapterAddress":"10:20:30:40:50:60",)"
        R"("discovering":false,"lastError":"","sequence":3,"devices":[]})"};

    bool waitForAvailable(const BluetoothManager& manager,
                          const std::chrono::milliseconds timeout = std::chrono::milliseconds {3000})
    {
        const auto deadline {std::chrono::steady_clock::now() + timeout};
        while (std::chrono::steady_clock::now() < deadline) {
            const std::shared_ptr<const BluetoothSnapshot> snapshot {manager.getSnapshot()};
            if (snapshot != nullptr && snapshot->available)
                return true;
            std::this_thread::yield();
        }
        return false;
    }
} // namespace

TEST_CASE(bluetoothManagerConnectsAfterSessionActionScrubbedTheCredentials)
{
    BluetoothMockServer server {sSnapshot};
    server.start();

    setenv("NITROPIE_DAEMON_SOCKET", server.socketPath().c_str(), 1);
    setenv("NITROPIE_SESSION_NONCE", sNonce, 1);
    setenv("NITROPIE_SESSION_MODE", "chooser", 1);
    setenv("NITROPIE_SWITCH_REQUEST", "/tmp/es-de-bluetooth-request.json", 1);
    unsetenv("NITROPIE_ONBOARDING");
    unsetenv("NITROPIE_PROFILE_ID");
    SessionAction::resetForTesting();

    // FileData::launchGame() runs this before every emulator. The manager is initialized only
    // when the Bluetooth screen is opened afterwards, which may be after the game has exited.
    SessionAction::scrubForEmulators();
    EXPECT(std::getenv("NITROPIE_DAEMON_SOCKET") == nullptr);
    EXPECT(std::getenv("NITROPIE_SESSION_NONCE") == nullptr);

    {
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(manager != nullptr);
        EXPECT(waitForAvailable(*manager));

        manager->startDiscovery();
        EXPECT(server.waitForRequest("bluetooth-start-discovery"));
        const BluetoothMockServer::Request subscribe {server.requestAt("subscribe")};
        EXPECT(subscribe.sourceProfileId == "chooser");
        EXPECT(subscribe.sessionNonce == sNonce);
    }

    unsetenv("NITROPIE_DAEMON_SOCKET");
    unsetenv("NITROPIE_SESSION_NONCE");
    unsetenv("NITROPIE_SESSION_MODE");
    unsetenv("NITROPIE_SWITCH_REQUEST");
    SessionAction::resetForTesting();
}

#endif // BLUETOOTH_MANAGER_NITROPIED
