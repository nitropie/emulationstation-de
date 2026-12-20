//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  BluetoothManagerTests.cpp
//
//  The Bluetooth manager against a real nitropied.sock protocol on a private Unix socket: the
//  canonical golden snapshots, pushed events with monotonic sequences, every one-shot command,
//  refused and malformed replies, reconnect and clean shutdown. The mock daemon lives in
//  BluetoothMockServer; the manager under test is the production implementation.
//

#include "TestHarness.h"

#include "bluetooth/BluetoothManager.h"

#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

#if !defined(BLUETOOTH_MANAGER_NITROPIED)

TEST_CASE(bluetoothManagerWithoutABackendIsNull)
{
    EXPECT(!BluetoothManager::hasBackend());

    BluetoothManager& manager {BluetoothManager::getInstance()};
    EXPECT(!manager.isAvailable());

    const std::shared_ptr<const BluetoothSnapshot> snapshot {manager.getSnapshot()};
    EXPECT(snapshot != nullptr);
    EXPECT(!snapshot->available);
    EXPECT(snapshot->devices.empty());

    // Every action is a safe no-op.
    manager.setPowered(true);
    manager.startDiscovery();
    manager.stopDiscovery();
    manager.pair("/org/bluez/hci0/dev_AA");
    manager.connect("/org/bluez/hci0/dev_AA");
    manager.disconnect("/org/bluez/hci0/dev_AA");
    manager.forget("/org/bluez/hci0/dev_AA");
    manager.setPairingEnabled(true);

    EXPECT(manager.getSequence() >= snapshot->sequence);
}

#else

#include "BluetoothMockServer.h"
#include "ManagerTestSupport.h"
#include "bluetooth/BluetoothManagerNitropied.h"
#include "profiles/DaemonRpcSession.h"

#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

namespace
{
    constexpr const char* sNonce {"aaaabbbbccccddddeeeeffff00001111"};
    constexpr const char* sDevicePath {"/org/bluez/hci0/dev_AA"};
    constexpr const char* sAdapterPath {"/org/bluez/hci0"};

    std::string readFixture(const char* name)
    {
        const std::string path {std::string {ES_CORE_TEST_DATA_DIR} + "/" + name};
        std::ifstream file {path, std::ios::binary};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
    }

    // The launcher environment for one test. Capturing is reset so each case starts from its own
    // variables, exactly as a fresh process would.
    struct SessionEnvironment {
        explicit SessionEnvironment(const std::string& socket)
        {
            setenv("NITROPIE_DAEMON_SOCKET", socket.c_str(), 1);
            setenv("NITROPIE_SESSION_NONCE", sNonce, 1);
            setenv("NITROPIE_SESSION_MODE", "chooser", 1);
            unsetenv("NITROPIE_ONBOARDING");
            unsetenv("NITROPIE_PROFILE_ID");
            DaemonRpcSession::resetForTesting();
        }

        ~SessionEnvironment()
        {
            unsetenv("NITROPIE_DAEMON_SOCKET");
            unsetenv("NITROPIE_SESSION_NONCE");
            unsetenv("NITROPIE_SESSION_MODE");
            DaemonRpcSession::resetForTesting();
        }

        SessionEnvironment(const SessionEnvironment&) = delete;
        SessionEnvironment& operator=(const SessionEnvironment&) = delete;
    };

    BluetoothSnapshot snapshotOf(const BluetoothManager& manager)
    {
        const std::shared_ptr<const BluetoothSnapshot> snapshot {manager.getSnapshot()};
        return snapshot != nullptr ? *snapshot : BluetoothSnapshot {};
    }

    std::string pushedUpdate()
    {
        return R"({"available":true,"powered":false,"adapterPath":"/org/bluez/hci0",)"
               R"("adapterName":"fixture-device","adapterAddress":"10:20:30:40:50:60",)"
               R"("discovering":true,"lastError":"pushed update","sequence":2,"devices":[)"
               R"({"path":"/org/bluez/hci0/dev_AA","address":"AA:BB:CC:DD:EE:01",)"
               R"("name":"Pad","icon":"input-gaming","uuids":[],"appearance":0,)"
               R"("deviceClass":0,"paired":false,"connected":false,"trusted":false,)"
               R"("battery":-1,"rssi":0,"kind":"controller","pending":"none"}]})";
    }
} // namespace

TEST_CASE(bluetoothManagerWithoutASessionSocketIsNull)
{
    unsetenv("NITROPIE_DAEMON_SOCKET");
    unsetenv("NITROPIE_SESSION_NONCE");
    DaemonRpcSession::resetForTesting();

    // The build has a backend; without a launcher socket it falls back to the null manager.
    EXPECT(BluetoothManager::hasBackend());
    const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
    EXPECT(manager != nullptr);
    EXPECT(!manager->isAvailable());
    const BluetoothSnapshot snapshot {snapshotOf(*manager)};
    EXPECT(!snapshot.available);
    EXPECT(snapshot.devices.empty());

    manager->setPowered(true);
    manager->startDiscovery();
    manager->pair(sDevicePath);
    EXPECT(manager->getSequence() >= snapshot.sequence);
}

TEST_CASE(nitropiedManagerParsesTheGoldenSnapshot)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(manager != nullptr);
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.available;
        }));

        const BluetoothSnapshot snapshot {snapshotOf(*manager)};
        EXPECT(snapshot.adapterPath == sAdapterPath);
        EXPECT(snapshot.adapterName == "fixture-device");
        EXPECT(snapshot.adapterAddress == "10:20:30:40:50:60");
        EXPECT(snapshot.powered);
        EXPECT(!snapshot.discovering);
        EXPECT(snapshot.lastError.empty());
        EXPECT(snapshot.sequence == 7);
        EXPECT(snapshot.devices.size() == 6);

        const BluetoothDevice& controller {snapshot.devices[0]};
        EXPECT(controller.path == "/org/bluez/hci0/dev_11_22_33_44_55_66");
        EXPECT(controller.address == "AA:BB:CC:DD:EE:FF");
        EXPECT(controller.name == "DualSense Wireless Controller");
        EXPECT(controller.icon == "input-gaming");
        EXPECT(controller.uuids.size() == 1);
        EXPECT(controller.appearance == 964);
        EXPECT(controller.deviceClass == 1288);
        EXPECT(controller.paired && controller.connected && controller.trusted);
        EXPECT(controller.battery == 85);
        EXPECT(controller.rssi == -52);
        EXPECT(controller.kind == BluetoothDeviceKind::controller);
        EXPECT(controller.pending == BluetoothOp::none);

        const BluetoothDevice& keyboard {snapshot.devices[1]};
        EXPECT(keyboard.kind == BluetoothDeviceKind::keyboard);
        EXPECT(keyboard.battery == -1);
        EXPECT(keyboard.pending == BluetoothOp::pairing);
        EXPECT(snapshot.devices[2].pending == BluetoothOp::connecting);
        EXPECT(snapshot.devices[3].kind == BluetoothDeviceKind::headset);
        EXPECT(snapshot.devices[3].pending == BluetoothOp::disconnecting);
        EXPECT(snapshot.devices[4].kind == BluetoothDeviceKind::speaker);
        EXPECT(snapshot.devices[4].pending == BluetoothOp::removing);
        EXPECT(snapshot.devices[5].kind == BluetoothDeviceKind::other);
        EXPECT(snapshot.devices[5].rssi == 0);

        EXPECT(server.waitForRequest("subscribe"));
        const BluetoothMockServer::Request request {server.requestAt("subscribe")};
        EXPECT(request.sourceProfileId == "chooser");
        EXPECT(request.sessionNonce == sNonce);
        EXPECT(request.topics.size() == 1);
        EXPECT(!request.topics.empty() && request.topics[0] == "bluetooth");
    }
}

TEST_CASE(nitropiedManagerPublishesEventsMonotonically)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.available;
        }));
        const std::uint64_t initial {snapshotOf(*manager).sequence};

        EXPECT(server.pushEvent(readFixture("bluetooth-event.golden.json")));
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return !snapshot.available;
        }));
        BluetoothSnapshot unavailable {snapshotOf(*manager)};
        EXPECT(unavailable.sequence > initial);
        EXPECT(unavailable.adapterPath.empty());
        EXPECT(unavailable.devices.empty());

        EXPECT(server.pushSnapshot(pushedUpdate()));
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.available && snapshot.devices.size() == 1;
        }));
        const BluetoothSnapshot pushed {snapshotOf(*manager)};
        EXPECT(pushed.sequence > unavailable.sequence);
        EXPECT(pushed.discovering);
        EXPECT(pushed.lastError == "pushed update");
        EXPECT(pushed.devices[0].name == "Pad");
        EXPECT(pushed.devices[0].kind == BluetoothDeviceKind::controller);
        EXPECT(manager->getSequence() == pushed.sequence);
    }
}

TEST_CASE(nitropiedManagerSendsEveryCommand)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.available;
        }));

        manager->setPowered(true);
        EXPECT(server.waitForRequest("bluetooth-set-powered", 1));
        EXPECT(server.requestAt("bluetooth-set-powered").hasPowered);
        EXPECT(server.requestAt("bluetooth-set-powered").powered);
        manager->setPowered(false);
        EXPECT(server.waitForRequest("bluetooth-set-powered", 2));
        EXPECT(server.requestAt("bluetooth-set-powered", 1).hasPowered);
        EXPECT(!server.requestAt("bluetooth-set-powered", 1).powered);

        manager->startDiscovery();
        EXPECT(server.waitForRequest("bluetooth-start-discovery"));
        manager->stopDiscovery();
        EXPECT(server.waitForRequest("bluetooth-stop-discovery"));

        manager->pair(sDevicePath);
        EXPECT(server.waitForRequest("bluetooth-pair"));
        EXPECT(server.requestAt("bluetooth-pair").devicePath == sDevicePath);
        manager->connect(sDevicePath);
        EXPECT(server.waitForRequest("bluetooth-connect"));
        EXPECT(server.requestAt("bluetooth-connect").devicePath == sDevicePath);
        manager->disconnect(sDevicePath);
        EXPECT(server.waitForRequest("bluetooth-disconnect"));
        EXPECT(server.requestAt("bluetooth-disconnect").devicePath == sDevicePath);
        manager->forget(sDevicePath);
        EXPECT(server.waitForRequest("bluetooth-forget"));
        EXPECT(server.requestAt("bluetooth-forget").devicePath == sDevicePath);

        manager->setPairingEnabled(true);
        EXPECT(server.waitForRequest("bluetooth-set-pairing-enabled"));
        EXPECT(server.requestAt("bluetooth-set-pairing-enabled").enabled);
        manager->setPairingEnabled(false);
        EXPECT(server.waitForRequest("bluetooth-set-pairing-enabled", 2));
        EXPECT(!server.requestAt("bluetooth-set-pairing-enabled", 1).enabled);

        // Every command carries the live child's session identity.
        const BluetoothMockServer::Request command {server.requestAt("bluetooth-pair")};
        EXPECT(command.sourceProfileId == "chooser");
        EXPECT(command.sessionNonce == sNonce);
    }
}

TEST_CASE(nitropiedManagerRecoversFromARefusedSubscription)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.setSubscribeError("the Guest profile may not use hardware services");
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("Guest profile may not use hardware services") !=
                       std::string::npos;
        }));

        // The denial is permanent only while the source is invalid; a later reconnect succeeds.
        server.setSubscribeError("");
        EXPECT(waitFor(*manager,
                       [](const BluetoothSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));
        EXPECT(server.requestCount("subscribe") >= 2);
    }
}

TEST_CASE(nitropiedManagerRecoversFromMalformedReplies)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.setMalformedReply(true);
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("malformed JSON") != std::string::npos;
        }));

        server.setMalformedReply(false);
        EXPECT(waitFor(*manager,
                       [](const BluetoothSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));

        EXPECT(server.waitForSubscriber(std::chrono::milliseconds {0}));

        // A malformed pushed event is a broken stream, not a snapshot: the manager drops the
        // subscription, publishes the reason and reconnects.
        EXPECT(server.pushMalformedEvent());
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("malformed JSON") != std::string::npos;
        }));
        EXPECT(waitFor(*manager,
                       [](const BluetoothSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));
    }
}

TEST_CASE(nitropiedManagerKeepsTheSubscriptionAfterARefusedCommand)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.setCommandRefusal("the Bluetooth command was refused");
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        StderrCapture capture;
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager,
                       [](const BluetoothSnapshot& snapshot) { return snapshot.available; }));

        manager->setPowered(true);
        EXPECT(server.waitForRequest("bluetooth-set-powered"));
        const auto deadline {std::chrono::steady_clock::now() + std::chrono::milliseconds {2000}};
        while (std::chrono::steady_clock::now() < deadline &&
               capture.read().find("the Bluetooth command was refused") == std::string::npos)
            std::this_thread::yield();
        EXPECT(capture.read().find("the Bluetooth command was refused") != std::string::npos);

        EXPECT(server.pushSnapshot(pushedUpdate()));
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.lastError == "pushed update";
        }));
    }
}

TEST_CASE(nitropiedManagerKeepsTheSubscriptionAfterAMalformedCommandReply)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager,
                       [](const BluetoothSnapshot& snapshot) { return snapshot.available; }));

        server.setMalformedReply(true);
        manager->setPowered(true);
        EXPECT(server.waitForRequest("bluetooth-set-powered"));
        const std::string reply {server.lastCommandReply()};
        EXPECT(!reply.empty());
        EXPECT(reply.find("nitropie.rpc-response") == std::string::npos);
        server.setMalformedReply(false);

        EXPECT(server.pushSnapshot(pushedUpdate()));
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.lastError == "pushed update";
        }));
    }
}

TEST_CASE(nitropiedManagerReconnectsAfterTheDaemonDrops)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.available;
        }));
        const std::uint64_t before {snapshotOf(*manager).sequence};

        EXPECT(server.waitForSubscriber(std::chrono::milliseconds {0}));
        EXPECT(server.closeSubscriber());
        EXPECT(server.waitForSubscriberClosed());
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return !snapshot.available;
        }));
        EXPECT(waitFor(*manager,
                       [](const BluetoothSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));
        EXPECT(snapshotOf(*manager).sequence > before);
        EXPECT(server.requestCount("subscribe") >= 2);
    }
}

TEST_CASE(nitropiedManagerStopsCleanly)
{
    BluetoothMockServer server {readFixture("bluetooth-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        std::unique_ptr<BluetoothManager> manager {createBluetoothManagerForTesting()};
        EXPECT(waitFor(*manager, [](const BluetoothSnapshot& snapshot) {
            return snapshot.available;
        }));
        EXPECT(server.waitForSubscriber());
        manager.reset();
    }
    EXPECT(server.waitForSubscriberClosed());
}

#endif // BLUETOOTH_MANAGER_NITROPIED
