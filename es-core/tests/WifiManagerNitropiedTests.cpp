//  SPDX-License-Identifier: MIT

#include "TestHarness.h"

#include "wifi/WifiManager.h"

#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

#if !defined(WIFI_MANAGER_NITROPIED)


#else

#include "SystemStatus.h"
#include "WifiMockServer.h"
#include "profiles/DaemonRpcSession.h"
#include "wifi/WifiManagerNitropied.h"
#include "wifi/WifiSecretBuffer.h"

#include <fcntl.h>
#include <unistd.h>

#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

namespace
{
    constexpr const char* sNonce {"aaaabbbbccccddddeeeeffff00001111"};
    constexpr const char* sPassphrase {"correct horse battery staple"};

    std::string readFixture(const char* name)
    {
        const std::string path {std::string {ES_CORE_TEST_DATA_DIR} + "/" + name};
        std::ifstream file {path, std::ios::binary};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
    }

    std::string replaceOnce(std::string text, const std::string& from, const std::string& to)
    {
        const std::size_t at {text.find(from)};
        if (at != std::string::npos)
            text.replace(at, from.size(), to);
        return text;
    }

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

    template <typename Predicate>
    bool waitFor(const WifiManager& manager,
                 Predicate predicate,
                 const std::chrono::milliseconds timeout = std::chrono::milliseconds {3000})
    {
        const auto deadline {std::chrono::steady_clock::now() + timeout};
        while (std::chrono::steady_clock::now() < deadline) {
            const std::shared_ptr<const WifiSnapshot> snapshot {manager.getSnapshot()};
            if (snapshot != nullptr && predicate(*snapshot))
                return true;
            std::this_thread::yield();
        }
        return false;
    }

    WifiSnapshot snapshotOf(const WifiManager& manager)
    {
        const std::shared_ptr<const WifiSnapshot> snapshot {manager.getSnapshot()};
        return snapshot != nullptr ? *snapshot : WifiSnapshot {};
    }

    std::string disconnectedSnapshot()
    {
        return R"({"available":true,"powered":true,"hardBlocked":false,)"
               R"("interfacePath":"/fi/w1/wpa_supplicant1/Interfaces/0",)"
               R"("interfaceName":"wlan0","state":"disconnected","scanning":false,)"
               R"("connected":false,"activeSsid":"","ipAddress":"","lastError":"",)"
               R"("failedSsid":"","lastErrorNeedsPasswordRetry":false,"errorSequence":0,)"
               R"("sequence":2,"networks":[{"ssid":"Cafe","security":"personal",)"
               R"("preferredKeyMgmt":"wpaPsk","visible":true,"saved":true,)"
               R"("connected":false,"rssi":-54,"signal":92,"pending":"none"}]})";
    }

    std::string snapshotWithSequence(const int sequence,
                                     const bool connected,
                                     const std::string& activeSsid,
                                     const std::string& lastError)
    {
        std::string json {R"({"available":true,"powered":true,"hardBlocked":false,)"
                          R"("interfacePath":"/fi/w1/wpa_supplicant1/Interfaces/0",)"
                          R"("interfaceName":"wlan0","state":"completed","scanning":false,)"
                          R"("connected":)"};
        json += connected ? "true" : "false";
        json += R"(,"activeSsid":")";
        json += activeSsid;
        json += R"(","ipAddress":"192.0.2.7","lastError":")";
        json += lastError;
        json += R"(","failedSsid":"","lastErrorNeedsPasswordRetry":false,"errorSequence":0,)"
                R"("sequence":)";
        json += std::to_string(sequence);
        json += R"(,"networks":[]})";
        return json;
    }

    class StderrCapture
    {
    public:
        StderrCapture()
        {
            char pattern[] {"/tmp/es-de-wifi-stderr-XXXXXX"};
            const int fd {mkstemp(pattern)};
            if (fd < 0)
                return;
            mPath = pattern;
            mSaved = dup(STDERR_FILENO);
            if (mSaved >= 0 && dup2(fd, STDERR_FILENO) >= 0)
                mActive = true;
            ::close(fd);
        }

        ~StderrCapture()
        {
            restore();
            if (!mPath.empty())
                ::unlink(mPath.c_str());
        }

        void restore()
        {
            if (!mActive)
                return;
            ::dup2(mSaved, STDERR_FILENO);
            ::close(mSaved);
            mSaved = -1;
            mActive = false;
        }

        std::string read()
        {
            std::ifstream file {mPath, std::ios::binary};
            if (!file.is_open())
                return "";
            return std::string {std::istreambuf_iterator<char> {file},
                                std::istreambuf_iterator<char> {}};
        }

    private:
        std::string mPath;
        int mSaved {-1};
        bool mActive {false};
    };
}

TEST_CASE(nitropiedWifiManagerParsesTheGoldenSnapshot)
{
    const std::string served {replaceOnce(readFixture("wifi-snapshot.golden.json"),
                                          R"("sequence": 1)", R"("sequence": 41)")};
    WifiMockServer server {served};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.available;
        }));

        const WifiSnapshot snapshot {snapshotOf(*manager)};
        EXPECT(snapshot.available);
        EXPECT(snapshot.powered);
        EXPECT(!snapshot.hardBlocked);
        EXPECT(snapshot.interfacePath == "/fi/w1/wpa_supplicant1/Interfaces/0");
        EXPECT(snapshot.interfaceName == "wlan0");
        EXPECT(snapshot.state == "completed");
        EXPECT(!snapshot.scanning);
        EXPECT(snapshot.connected);
        EXPECT(snapshot.activeSsid == "Cafe");
        EXPECT(snapshot.ipAddress == "192.168.1.42");
        EXPECT(snapshot.lastError.empty());
        EXPECT(snapshot.failedSsid.empty());
        EXPECT(!snapshot.lastErrorNeedsPasswordRetry);
        EXPECT(snapshot.errorSequence == 0);
        EXPECT(snapshot.sequence == 41);
        EXPECT(manager->getSequence() == 41);
        EXPECT(snapshot.networks.size() == 1);
        if (snapshot.networks.size() != 1)
            return;

        const WifiNetwork& network {snapshot.networks[0]};
        EXPECT(network.ssid == "Cafe");
        EXPECT(network.security == WifiSecurity::personal);
        EXPECT(network.preferredKeyMgmt == WifiKeyMgmt::wpaPsk);
        EXPECT(network.visible);
        EXPECT(network.saved);
        EXPECT(network.connected);
        EXPECT(network.rssi == -54);
        EXPECT(network.signal == 92);
        EXPECT(network.pending == WifiOp::none);

        EXPECT(server.waitForRequest("subscribe"));
        const WifiMockServer::Request request {server.requestAt("subscribe")};
        EXPECT(request.sourceProfileId == "chooser");
        EXPECT(request.sessionNonce == sNonce);
        EXPECT(request.topics.size() == 1);
        EXPECT(!request.topics.empty() && request.topics[0] == "wifi");
    }
}

TEST_CASE(nitropiedWifiManagerParsesTheUnavailableGoldenSnapshot)
{
    std::string served {readFixture("wifi-unavailable.golden.json")};
    served = replaceOnce(served, R"("sequence": 0)", R"("sequence": 41)");
    served = replaceOnce(served, R"("lastError": "")",
                         R"("lastError": "subscribe fixture unavailable")");
    served = replaceOnce(served, R"("errorSequence": 0)", R"("errorSequence": 7)");
    WifiMockServer server {served};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(server.waitForRequest("subscribe"));
        EXPECT(waitFor(*manager,
                       [](const WifiSnapshot& snapshot) { return snapshot.sequence == 41; }));

        const WifiSnapshot snapshot {snapshotOf(*manager)};
        EXPECT(!snapshot.available);
        EXPECT(!snapshot.powered);
        EXPECT(snapshot.interfacePath.empty());
        EXPECT(snapshot.interfaceName.empty());
        EXPECT(!snapshot.connected);
        EXPECT(snapshot.networks.empty());
        EXPECT(snapshot.lastError == "subscribe fixture unavailable");
        EXPECT(snapshot.errorSequence == 7);
        EXPECT(snapshot.sequence == 41);
        EXPECT(manager->getSequence() == 41);
    }
}

TEST_CASE(nitropiedWifiManagerPublishesTheGoldenEvent)
{
    WifiMockServer server {readFixture("wifi-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.available;
        }));
        const std::uint64_t initial {snapshotOf(*manager).sequence};

        server.pushEvent(readFixture("wifi-event.golden.json"));
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return !snapshot.available;
        }));
        const WifiSnapshot unavailable {snapshotOf(*manager)};
        EXPECT(unavailable.sequence > initial);
        EXPECT(unavailable.interfacePath.empty());
        EXPECT(unavailable.networks.empty());
        EXPECT(unavailable.activeSsid.empty());
    }
}

TEST_CASE(nitropiedWifiManagerSendsEveryCommand)
{
    WifiMockServer server {readFixture("wifi-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.available;
        }));

        manager->setPowered(true);
        EXPECT(server.waitForRequest("wifi-set-powered"));
        EXPECT(server.requestAt("wifi-set-powered").hasPowered);
        EXPECT(server.requestAt("wifi-set-powered").powered);
        manager->setPowered(false);
        EXPECT(server.waitForRequest("wifi-set-powered", 2));
        EXPECT(server.requestAt("wifi-set-powered", 1).hasPowered);
        EXPECT(!server.requestAt("wifi-set-powered", 1).powered);

        manager->startScan();
        EXPECT(server.waitForRequest("wifi-start-scan"));

        manager->connect("Cafe");
        EXPECT(server.waitForRequest("wifi-connect"));
        EXPECT(server.requestAt("wifi-connect").ssid == "Cafe");
        EXPECT(server.requestAt("wifi-connect").passphrase.empty());

        manager->connectWithPassword("Cafe", sPassphrase);
        EXPECT(server.waitForRequest("wifi-connect-with-password"));
        EXPECT(server.requestAt("wifi-connect-with-password").ssid == "Cafe");
        EXPECT(server.requestAt("wifi-connect-with-password").passphrase == sPassphrase);

        manager->disconnect();
        EXPECT(server.waitForRequest("wifi-disconnect"));

        manager->forget("Cafe");
        EXPECT(server.waitForRequest("wifi-forget"));
        EXPECT(server.requestAt("wifi-forget").ssid == "Cafe");

        const WifiMockServer::Request command {server.requestAt("wifi-forget")};
        EXPECT(command.sourceProfileId == "chooser");
        EXPECT(command.sessionNonce == sNonce);
    }
}

TEST_CASE(nitropiedWifiSecretBuffersAreWiped)
{
    std::string bytes {sPassphrase};
    WifiSecret::wipe(bytes.data(), bytes.size());
    for (const char byte : bytes)
        EXPECT(byte == '\0');

    WifiSecret::Buffer buffer {sPassphrase};
    EXPECT(!buffer.empty());
    EXPECT(buffer.bytes() == sPassphrase);
    buffer.clear();
    EXPECT(buffer.empty());

    WifiSecret::Buffer moved {std::string {sPassphrase}};
    WifiSecret::Buffer target {std::move(moved)};
    EXPECT(moved.empty());
    EXPECT(target.bytes() == sPassphrase);
}

TEST_CASE(nitropiedWifiManagerNeverLogsThePassphrase)
{
    WifiMockServer server {readFixture("wifi-snapshot.golden.json")};
    server.setCommandRefusal("the Wi-Fi passphrase was rejected");
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        StderrCapture capture;
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.available;
        }));

        manager->connectWithPassword("Cafe", sPassphrase);
        EXPECT(server.waitForRequest("wifi-connect-with-password"));
        EXPECT(server.requestAt("wifi-connect-with-password").passphrase == sPassphrase);

        const auto deadline {std::chrono::steady_clock::now() + std::chrono::milliseconds {2000}};
        while (std::chrono::steady_clock::now() < deadline &&
               capture.read().find("rejected") == std::string::npos)
            std::this_thread::yield();

        const std::string output {capture.read()};
        EXPECT(output.find("the Wi-Fi passphrase was rejected") != std::string::npos);
        EXPECT(output.find(sPassphrase) == std::string::npos);
    }
}

TEST_CASE(nitropiedWifiManagerRecoversFromARefusedSubscription)
{
    WifiMockServer server {readFixture("wifi-snapshot.golden.json")};
    server.setSubscribeError("the Guest profile may not use hardware services");
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("Guest profile may not use hardware services") !=
                       std::string::npos;
        }));

        server.setSubscribeError("");
        EXPECT(waitFor(*manager,
                       [](const WifiSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));
        EXPECT(server.requestCount("subscribe") >= 2);
    }
}

TEST_CASE(nitropiedWifiManagerRecoversFromMalformedReplies)
{
    WifiMockServer server {readFixture("wifi-snapshot.golden.json")};
    server.setMalformedReply(true);
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("malformed JSON") != std::string::npos;
        }));

        server.setMalformedReply(false);
        EXPECT(waitFor(*manager,
                       [](const WifiSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));

        server.pushMalformedEvent();
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("malformed JSON") != std::string::npos;
        }));
        EXPECT(waitFor(*manager,
                       [](const WifiSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));

        server.setMalformedReply(true);
        manager->startScan();
        EXPECT(server.waitForRequest("wifi-start-scan"));
        server.setMalformedReply(false);
        const std::uint64_t before {snapshotOf(*manager).sequence};
        server.pushSnapshot(snapshotWithSequence(9, false, "", "after malformed command"));
        EXPECT(waitFor(*manager, [before](const WifiSnapshot& snapshot) {
            return snapshot.sequence > before &&
                   snapshot.lastError == "after malformed command";
        }));
    }
}

TEST_CASE(nitropiedWifiManagerReconnectsAfterTheDaemonDrops)
{
    WifiMockServer server {readFixture("wifi-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.available;
        }));
        const std::uint64_t before {snapshotOf(*manager).sequence};

        EXPECT(server.waitForSubscriber(std::chrono::milliseconds {0}));
        server.closeSubscriber();
        EXPECT(server.waitForSubscriberClosed());
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return !snapshot.available;
        }));
        EXPECT(waitFor(*manager,
                       [](const WifiSnapshot& snapshot) { return snapshot.available; },
                       std::chrono::milliseconds {5000}));
        EXPECT(snapshotOf(*manager).sequence > before);
        EXPECT(server.requestCount("subscribe") >= 2);
    }
}

TEST_CASE(nitropiedWifiManagerWithoutASessionSocketIsNull)
{
    unsetenv("NITROPIE_DAEMON_SOCKET");
    unsetenv("NITROPIE_SESSION_NONCE");
    DaemonRpcSession::resetForTesting();

    EXPECT(WifiManager::hasBackend());
    EXPECT(createNitropiedWifiManager() == nullptr);

#if defined(WIFI_MANAGER_NITROPIED)
    const std::unique_ptr<WifiManager> fallback {createWifiManagerForTesting()};
    EXPECT(fallback != nullptr);
    EXPECT(!fallback->isAvailable());
    const WifiSnapshot snapshot {snapshotOf(*fallback)};
    EXPECT(!snapshot.available);
    fallback->connect("Cafe");
#endif
}

TEST_CASE(nitropiedWifiManagerSetsPollImmediatelyOnConnectOrSsidChange)
{
    WifiMockServer server {disconnectedSnapshot()};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.available && !snapshot.connected;
        }));

        SystemStatus::getInstance().setPollImmediately(false);
        EXPECT(!SystemStatus::getInstance().getPollImmediately());

        server.pushSnapshot(snapshotWithSequence(3, true, "Cafe", ""));
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.connected && snapshot.activeSsid == "Cafe";
        }));
        EXPECT(SystemStatus::getInstance().getPollImmediately());

        SystemStatus::getInstance().setPollImmediately(false);
        server.pushSnapshot(snapshotWithSequence(4, true, "Cafe", "same state"));
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.lastError == "same state";
        }));
        EXPECT(!SystemStatus::getInstance().getPollImmediately());

        SystemStatus::getInstance().setPollImmediately(false);
        server.pushSnapshot(snapshotWithSequence(5, true, "Home", ""));
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.activeSsid == "Home";
        }));
        EXPECT(SystemStatus::getInstance().getPollImmediately());
    }
}

TEST_CASE(nitropiedWifiManagerStopsCleanly)
{
    WifiMockServer server {readFixture("wifi-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        std::unique_ptr<WifiManager> manager {createNitropiedWifiManager()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const WifiSnapshot& snapshot) {
            return snapshot.available;
        }));
        EXPECT(server.waitForSubscriber());
        manager.reset();
    }
    EXPECT(server.waitForSubscriberClosed());
}

#endif
