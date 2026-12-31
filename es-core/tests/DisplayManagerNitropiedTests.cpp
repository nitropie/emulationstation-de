//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayManagerNitropiedTests.cpp
//
//  The display manager against a real nitropied.sock protocol on a private Unix socket: status
//  parsing, apply/confirm/revert commands, refusals, malformed replies and events, reconnect,
//  server-side expiry notifications and the null fallback.
//

#include "TestHarness.h"

#include "display/DisplayManager.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

#if !defined(DISPLAY_MANAGER_NITROPIED)

TEST_CASE(displayManagerWithoutABackendIsNull)
{
    EXPECT(!DisplayManager::hasBackend());

    DisplayManager& manager {DisplayManager::getInstance()};
    EXPECT(!manager.isAvailable());

    const std::shared_ptr<const DisplaySnapshot> snapshot {manager.getSnapshot()};
    EXPECT(snapshot != nullptr);
    EXPECT(!snapshot->available);
    EXPECT(snapshot->outputs.empty());
    EXPECT(!snapshot->device.has_value());
    EXPECT(snapshot->sequence == 0);

    manager.apply("HDMI-A-1", "1920x1080@60");
    manager.confirm();
    manager.revert();
    manager.setChangeCallback([] {});
    EXPECT(manager.getSequence() >= snapshot->sequence);
}

#else

#include "ManagerTestSupport.h"
#include "NitropiedMockServer.h"
#include "display/DisplayManagerNitropied.h"
#include "display/DisplayMode.h"
#include "profiles/DaemonRpcSession.h"

#include <fstream>
#include <iterator>
#include <memory>

namespace
{
    constexpr const char* sNonce {"aaaabbbbccccddddeeeeffff00001111"};

    std::string readFixture(const char* name)
    {
        const std::string path {std::string {ES_CORE_TEST_DATA_DIR} + "/" + name};
        std::ifstream file {path, std::ios::binary};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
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

    DisplaySnapshot snapshotOf(const DisplayManager& manager)
    {
        const std::shared_ptr<const DisplaySnapshot> snapshot {manager.getSnapshot()};
        return snapshot != nullptr ? *snapshot : DisplaySnapshot {};
    }

    std::string modeJson(const std::string& id, const int width, const int height, const int hz)
    {
        return R"({"id":")" + id + R"(","width":)" + std::to_string(width) + R"(,"height":)" +
               std::to_string(height) + R"(,"refreshHz":)" + std::to_string(hz) +
               R"(,"refreshMilliHz":)" + std::to_string(hz * 1000) + R"(,"interlaced":false})";
    }

    std::string statusJson(const std::string& id,
                           const int width,
                           const int height,
                           const int hz,
                           const bool pending,
                           const std::string& storedMode = "1920x1080@60")
    {
        std::string json;
        json += R"({"outputs":[{"name":"HDMI-A-1","card":"/dev/dri/card1","connected":true,)"
                R"("index":0,"preferred":)";
        json += modeJson(id, width, height, hz);
        json += R"(,"modes":[)" + modeJson(id, width, height, hz) +
                R"(]}],"cap":)"
                R"({"width":1920,"height":1080},"capIgnored":false,)"
                R"("defaultMode":"1920x1080@60","stored":{"output":"HDMI-A-1","mode":")" +
                storedMode +
                R"(","updatedBy":"profile-admin",)"
                R"("updatedAt":"2026-12-31T18:00:00Z"},"pending":)";
        if (pending) {
            json += R"({"output":"HDMI-A-1","mode":")" + id + R"(","remainingMs":7500})";
        }
        else {
            json += "null";
        }
        json += R"(,"device":{"output":{"name":"HDMI-A-1","card":"/dev/dri/card1",)"
                R"("index":0},"mode":)";
        json += modeJson(id, width, height, hz);
        json += R"(,"validModes":[)" + modeJson(id, width, height, hz) + R"(]},"problem":null})";
        return json;
    }

    bool waitUntil(const std::atomic<int>& counter,
                   const int minimum,
                   const std::chrono::milliseconds timeout = std::chrono::milliseconds {3000})
    {
        const auto deadline {std::chrono::steady_clock::now() + timeout};
        while (std::chrono::steady_clock::now() < deadline) {
            if (counter.load() >= minimum)
                return true;
            std::this_thread::yield();
        }
        return counter.load() >= minimum;
    }
} // namespace

TEST_CASE(nitropiedDisplayManagerParsesTheGoldenSnapshot)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; }));

        const DisplaySnapshot snapshot {snapshotOf(*manager)};
        EXPECT(snapshot.available);
        EXPECT(snapshot.outputs.size() == 2);
        if (snapshot.outputs.size() == 2) {
            const DisplayOutput& output {snapshot.outputs[0]};
            EXPECT(output.name == "HDMI-A-1");
            EXPECT(output.card == "/dev/dri/card1");
            EXPECT(output.connected);
            EXPECT(output.index.has_value() && *output.index == 0);
            EXPECT(output.preferred.has_value());
            if (output.preferred.has_value()) {
                EXPECT(output.preferred->id == "1920x1080@60");
                EXPECT(output.preferred->refreshHz == 60);
                EXPECT(output.preferred->refreshMilliHz == 60000);
            }
            EXPECT(output.modes.size() == 3);
            if (output.modes.size() == 3) {
                EXPECT(output.modes[1].id == "1280x720@60");
                EXPECT(output.modes[1].refreshHz == 60);
                EXPECT(output.modes[2].id == "1280x720@50");
                EXPECT(output.modes[2].refreshHz == 50);
            }
            EXPECT(!snapshot.outputs[1].connected);
            EXPECT(!snapshot.outputs[1].index.has_value());
            EXPECT(!snapshot.outputs[1].preferred.has_value());
            EXPECT(snapshot.outputs[1].modes.empty());
        }
        EXPECT(snapshot.cap.has_value());
        if (snapshot.cap.has_value()) {
            EXPECT(snapshot.cap->width == 1920);
            EXPECT(snapshot.cap->height == 1080);
        }
        EXPECT(!snapshot.capIgnored);
        EXPECT(snapshot.defaultMode.has_value() && *snapshot.defaultMode == "1920x1080@60");
        EXPECT(snapshot.stored.has_value());
        if (snapshot.stored.has_value()) {
            EXPECT(snapshot.stored->output == "HDMI-A-1");
            EXPECT(snapshot.stored->mode == "1920x1080@60");
            EXPECT(snapshot.stored->updatedBy == "profile-admin");
            EXPECT(snapshot.stored->updatedAt == "2026-12-31T18:00:00Z");
        }
        EXPECT(!snapshot.pending.has_value());
        EXPECT(snapshot.device.has_value());
        if (snapshot.device.has_value()) {
            EXPECT(snapshot.device->output.name == "HDMI-A-1");
            EXPECT(snapshot.device->output.card == "/dev/dri/card1");
            EXPECT(snapshot.device->output.index == 0);
            EXPECT(snapshot.device->mode.id == "1920x1080@60");
            EXPECT(snapshot.device->mode.width == 1920);
            EXPECT(snapshot.device->mode.height == 1080);
            EXPECT(snapshot.device->mode.refreshHz == 60);
            EXPECT(snapshot.device->validModes.size() == 3);
        }
        EXPECT(!snapshot.problem.has_value());
        EXPECT(snapshot.lastError.empty());
        EXPECT(snapshot.sequence == manager->getSequence());

        EXPECT(server.waitForRequest("subscribe"));
        const NitropiedMockServer::Request request {server.requestAt("subscribe")};
        EXPECT(request.sourceProfileId == "chooser");
        EXPECT(request.sessionNonce == sNonce);
        EXPECT(request.topics.size() == 1);
        EXPECT(!request.topics.empty() && request.topics[0] == "display");
    }
}

TEST_CASE(nitropiedDisplayManagerPublishesPendingExpiryAndNotifies)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; }));
        const std::uint64_t initial {snapshotOf(*manager).sequence};

        std::atomic<int> changes {0};
        manager->setChangeCallback([&changes] { ++changes; });

        EXPECT(server.pushSnapshot(statusJson("1280x720@60", 1280, 720, 60, true)));
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return snapshot.pending.has_value() && snapshot.pending->mode == "1280x720@60" &&
                   snapshot.device.has_value() && snapshot.device->mode.id == "1280x720@60";
        }));
        EXPECT(waitUntil(changes, 1));
        const DisplaySnapshot pending {snapshotOf(*manager)};
        EXPECT(pending.sequence > initial);
        EXPECT(pending.pending.has_value());
        if (pending.pending.has_value()) {
            EXPECT(pending.pending->output == "HDMI-A-1");
            EXPECT(pending.pending->remainingMs == 7500);
        }

        DisplayModeTracker tracker;
        tracker.reset(DisplayModeRequest {0, 1280, 720, 60});
        const std::optional<DisplayModeRequest> pendingTarget {
            DisplayStartup::snapshotRequest(pending)};
        EXPECT(pendingTarget.has_value() && !tracker.update(pendingTarget));

        const int changesBeforeRevert {changes.load()};
        EXPECT(server.pushSnapshot(statusJson("1920x1080@60", 1920, 1080, 60, false)));
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.pending.has_value() && snapshot.device.has_value() &&
                   snapshot.device->mode.id == "1920x1080@60";
        }));
        EXPECT(waitUntil(changes, changesBeforeRevert + 1));
        const DisplaySnapshot reverted {snapshotOf(*manager)};
        EXPECT(reverted.sequence > pending.sequence);
        const std::optional<DisplayModeRequest> revertTarget {
            DisplayStartup::snapshotRequest(reverted)};
        const DisplayModeRequest expectedRevert {0, 1920, 1080, 60};
        EXPECT(revertTarget.has_value());
        if (revertTarget.has_value()) {
            EXPECT(*revertTarget == expectedRevert);
            EXPECT(tracker.update(revertTarget));
            EXPECT(tracker.current().has_value() && *tracker.current() == expectedRevert);
        }
    }
}

TEST_CASE(nitropiedDisplayManagerSendsApplyConfirmRevert)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.setActionResult("display-apply", statusJson("1280x720@60", 1280, 720, 60, true));
    server.setActionResult("display-confirm",
                           statusJson("1280x720@60", 1280, 720, 60, false, "1280x720@60"));
    server.setActionResult("display-revert", statusJson("1920x1080@60", 1920, 1080, 60, false));
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; }));

        manager->apply("HDMI-A-1", "1280x720@60");
        EXPECT(server.waitForRequest("display-apply"));
        const NitropiedMockServer::Request apply {server.requestAt("display-apply")};
        EXPECT(apply.output == "HDMI-A-1");
        EXPECT(apply.mode == "1280x720@60");
        EXPECT(apply.sourceProfileId == "chooser");
        EXPECT(apply.sessionNonce == sNonce);
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return snapshot.pending.has_value() && snapshot.pending->mode == "1280x720@60" &&
                   snapshot.device.has_value() && snapshot.device->mode.id == "1280x720@60";
        }));

        manager->confirm();
        EXPECT(server.waitForRequest("display-confirm"));
        EXPECT(server.requestAt("display-confirm").sourceProfileId == "chooser");
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.pending.has_value() && snapshot.stored.has_value() &&
                   snapshot.stored->mode == "1280x720@60" && snapshot.device.has_value() &&
                   snapshot.device->mode.id == "1280x720@60";
        }));

        manager->revert();
        EXPECT(server.waitForRequest("display-revert"));
        EXPECT(server.requestAt("display-revert").sessionNonce == sNonce);
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.pending.has_value() && snapshot.stored.has_value() &&
                   snapshot.stored->mode == "1920x1080@60" && snapshot.device.has_value() &&
                   snapshot.device->mode.id == "1920x1080@60";
        }));
        EXPECT(server.requestCount("display-apply") == 1);
        EXPECT(server.requestCount("display-confirm") == 1);
        EXPECT(server.requestCount("display-revert") == 1);
    }
}

TEST_CASE(nitropiedDisplayManagerReportsARefusedCommandAndKeepsTheStream)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.setCommandRefusal("only an admin profile may change the display");
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        StderrCapture capture;
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; }));

        manager->apply("HDMI-A-1", "1280x720@60");
        EXPECT(server.waitForRequest("display-apply"));
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return snapshot.available &&
                   snapshot.lastError == "only an admin profile may change the display" &&
                   snapshot.errorSequence > 0;
        }));
        const auto deadline {std::chrono::steady_clock::now() + std::chrono::milliseconds {2000}};
        while (std::chrono::steady_clock::now() < deadline &&
               capture.read().find("only an admin profile may change the display") ==
                   std::string::npos)
            std::this_thread::yield();
        EXPECT(capture.read().find("only an admin profile may change the display") !=
               std::string::npos);

        server.setCommandRefusal("");
        const std::uint64_t before {snapshotOf(*manager).sequence};
        EXPECT(server.pushSnapshot(statusJson("1920x1080@60", 1920, 1080, 60, false)));
        EXPECT(waitFor(*manager, [before](const DisplaySnapshot& snapshot) {
            return snapshot.sequence > before && snapshot.available && snapshot.lastError.empty();
        }));
        EXPECT(snapshotOf(*manager).errorSequence == 0);
    }
}

TEST_CASE(nitropiedDisplayManagerRecoversFromARefusedSubscription)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.setSubscribeError("the Guest profile may not read the display");
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("Guest profile may not read the display") !=
                       std::string::npos;
        }));

        server.setSubscribeError("");
        EXPECT(waitFor(
            *manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; },
            std::chrono::milliseconds {5000}));
        EXPECT(server.requestCount("subscribe") >= 2);
    }
}

TEST_CASE(nitropiedDisplayManagerRecoversFromMalformedReplies)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.setMalformedReply(true);
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("malformed JSON") != std::string::npos;
        }));

        server.setMalformedReply(false);
        EXPECT(waitFor(
            *manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; },
            std::chrono::milliseconds {5000}));

        server.setMalformedReply(true);
        manager->apply("HDMI-A-1", "1280x720@60");
        EXPECT(server.waitForRequest("display-apply"));
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return snapshot.available &&
                   snapshot.lastError.find("malformed JSON") != std::string::npos;
        }));
        server.setMalformedReply(false);
        const std::uint64_t before {snapshotOf(*manager).sequence};
        EXPECT(server.pushSnapshot(statusJson("1920x1080@60", 1920, 1080, 60, false)));
        EXPECT(waitFor(*manager, [before](const DisplaySnapshot& snapshot) {
            return snapshot.available && snapshot.sequence > before && snapshot.lastError.empty();
        }));
    }
}

TEST_CASE(nitropiedDisplayManagerRecoversFromMalformedEvents)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; }));

        EXPECT(server.pushMalformedEvent());
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("malformed JSON") != std::string::npos;
        }));
        EXPECT(waitFor(
            *manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; },
            std::chrono::milliseconds {5000}));

        EXPECT(server.pushEvent(R"({"schema":"nitropie.rpc-event","version":1,)"
                                R"("topic":"display","snapshot":{"outputs":[]}})"));
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.available &&
                   snapshot.lastError.find("the display snapshot") != std::string::npos;
        }));
        EXPECT(waitFor(
            *manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; },
            std::chrono::milliseconds {5000}));

        std::string badModeStatus {statusJson("1280x720@60", 1280, 720, 60, true)};
        const std::string refreshField {R"("refreshHz":60)"};
        const std::size_t refreshAt {badModeStatus.find(refreshField)};
        EXPECT(refreshAt != std::string::npos);
        if (refreshAt == std::string::npos)
            return;
        badModeStatus.replace(refreshAt, refreshField.size(), R"("refreshHz":"60")");
        EXPECT(server.pushEvent(R"({"schema":"nitropie.rpc-event","version":1,)"
                                R"("topic":"display","snapshot":)" +
                                badModeStatus + "}"));
        EXPECT(waitFor(*manager, [](const DisplaySnapshot& snapshot) {
            return !snapshot.available && snapshot.lastError.find("refreshHz") != std::string::npos;
        }));
        EXPECT(waitFor(
            *manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; },
            std::chrono::milliseconds {5000}));
    }
}

TEST_CASE(nitropiedDisplayManagerReconnectsAfterTheDaemonDrops)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; }));
        const std::uint64_t before {snapshotOf(*manager).sequence};

        EXPECT(server.waitForSubscriber(std::chrono::milliseconds {0}));
        EXPECT(server.closeSubscriber());
        EXPECT(server.waitForSubscriberClosed());
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return !snapshot.available; }));
        EXPECT(waitFor(
            *manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; },
            std::chrono::milliseconds {5000}));
        EXPECT(snapshotOf(*manager).sequence > before);
        EXPECT(server.requestCount("subscribe") >= 2);
    }
}

TEST_CASE(nitropiedDisplayManagerWithoutASessionSocketIsNull)
{
    unsetenv("NITROPIE_DAEMON_SOCKET");
    unsetenv("NITROPIE_SESSION_NONCE");
    DaemonRpcSession::resetForTesting();

    EXPECT(DisplayManager::hasBackend());
    const std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
    EXPECT(manager != nullptr);
    if (manager == nullptr)
        return;
    EXPECT(!manager->isAvailable());
    const DisplaySnapshot snapshot {snapshotOf(*manager)};
    EXPECT(!snapshot.available);
    EXPECT(snapshot.sequence == 0);
    EXPECT(manager->getSequence() == 0);

    manager->apply("HDMI-A-1", "1920x1080@60");
    manager->confirm();
    manager->revert();
    manager->setChangeCallback([] {});
    EXPECT(manager->getSequence() >= snapshot.sequence);
}

TEST_CASE(nitropiedDisplayManagerStopsCleanly)
{
    NitropiedMockServer server {"display", readFixture("display-snapshot.golden.json")};
    server.start();
    {
        SessionEnvironment session {server.socketPath()};
        std::unique_ptr<DisplayManager> manager {createDisplayManagerForTesting()};
        EXPECT(manager != nullptr);
        if (manager == nullptr)
            return;
        EXPECT(
            waitFor(*manager, [](const DisplaySnapshot& snapshot) { return snapshot.available; }));
        EXPECT(server.waitForSubscriber());
        manager.reset();
    }
    EXPECT(server.waitForSubscriberClosed());
}

#endif // DISPLAY_MANAGER_NITROPIED
