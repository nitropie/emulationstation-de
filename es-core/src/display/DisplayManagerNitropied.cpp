//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayManagerNitropied.cpp
//
//  Thin-client display implementation. One background thread owns a persistent
//  subscribe(["display"]) connection to nitropied.sock and publishes every snapshot it receives.
//  The UI thread only reads the published snapshot and posts commands into a queue that an eventfd
//  wakes up; it never touches the socket.
//

#include "display/DisplayManager.h"

#if defined(DISPLAY_MANAGER_NITROPIED)

#include "Log.h"
#include "display/DisplayManagerNitropied.h"
#include "display/DisplaySnapshotParser.h"
#include "profiles/DaemonRpcSession.h"
#include "profiles/DaemonRpcWire.h"

#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace
{
    constexpr const char* sRequestSchema {DaemonRpcWire::RequestSchema};
    constexpr const char* sResponseSchema {DaemonRpcWire::ResponseSchema};
    constexpr const char* sEventSchema {DaemonRpcWire::EventSchema};
    constexpr int sVersion {DaemonRpcWire::Version};
    constexpr const char* sDisplayTopic {"display"};
    constexpr const char* sSubscribeAction {"subscribe"};
    constexpr int sConnectTimeoutMs {1000};
    constexpr int sHandshakeTimeoutMs {3000};
    constexpr int sCommandTimeoutMs {2000};
    constexpr std::uint64_t sInitialBackoffMs {100};
    constexpr std::uint64_t sMaxBackoffMs {2000};
    constexpr std::size_t sMaxQueuedCommands {64};

    using DaemonRpcWire::checkEnvelope;
    using DaemonRpcWire::connectSocket;
    using DaemonRpcWire::FrameResult;
    using DaemonRpcWire::parseJson;
    using DaemonRpcWire::randomRequestId;
    using DaemonRpcWire::readFrame;
    using DaemonRpcWire::sendFrame;

    bool getString(const rapidjson::Value& object,
                   const char* name,
                   std::string& value,
                   std::string& error)
    {
        return DaemonRpcWire::getString(object, name, value, "the session daemon reply", error);
    }

    std::string replyError(const rapidjson::Document& document, const char* fallback)
    {
        const auto member {document.FindMember("error")};
        if (member != document.MemberEnd() && member->value.IsString()) {
            const std::string message {member->value.GetString()};
            if (!message.empty())
                return message;
        }
        return fallback;
    }

    class RequestBuilder
    {
    public:
        RequestBuilder(const char* action,
                       const std::string& requestId,
                       const DaemonRpcSession::Credentials& credentials)
        {
            mWriter.StartObject();
            mWriter.Key("schema");
            mWriter.String(sRequestSchema);
            mWriter.Key("version");
            mWriter.Int(sVersion);
            mWriter.Key("requestId");
            mWriter.String(requestId.c_str());
            mWriter.Key("action");
            mWriter.String(action);
            if (!credentials.source.empty()) {
                mWriter.Key("sourceProfileId");
                mWriter.String(credentials.source.c_str());
            }
            if (!credentials.nonce.empty()) {
                mWriter.Key("sessionNonce");
                mWriter.String(credentials.nonce.c_str());
            }
        }

        void subscribe()
        {
            mWriter.Key("payload");
            mWriter.StartObject();
            mWriter.Key("topics");
            mWriter.StartArray();
            mWriter.String(sDisplayTopic);
            mWriter.EndArray();
            mWriter.EndObject();
        }

        void apply(const std::string& output, const std::string& mode)
        {
            mWriter.Key("payload");
            mWriter.StartObject();
            mWriter.Key("output");
            mWriter.String(output.c_str(), static_cast<rapidjson::SizeType>(output.size()));
            mWriter.Key("mode");
            mWriter.String(mode.c_str(), static_cast<rapidjson::SizeType>(mode.size()));
            mWriter.EndObject();
        }

        void empty()
        {
            mWriter.Key("payload");
            mWriter.StartObject();
            mWriter.EndObject();
        }

        std::string finish()
        {
            mWriter.EndObject();
            return std::string {mBuffer.GetString(), mBuffer.GetSize()};
        }

    private:
        rapidjson::StringBuffer mBuffer;
        rapidjson::Writer<rapidjson::StringBuffer> mWriter {mBuffer};
    };
} // namespace

class NitropiedDisplayManager : public DisplayManager
{
public:
    explicit NitropiedDisplayManager(DaemonRpcSession::Credentials credentials)
        : mCredentials {std::move(credentials)}
    {
        mWakeFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (mWakeFd < 0) {
            LOG(LogError) << "Display: could not create the wake file descriptor: "
                          << std::strerror(errno);
            publishUnavailable("the display service is not available");
            return;
        }
        publishUnavailable(std::string {});
        mThread = std::thread {&NitropiedDisplayManager::run, this};
    }

    ~NitropiedDisplayManager() override
    {
        mStopping.store(true);
        wake();
        if (mThread.joinable())
            mThread.join();
        closeSubscription();
        if (mWakeFd >= 0)
            ::close(mWakeFd);
    }

    NitropiedDisplayManager(const NitropiedDisplayManager&) = delete;
    NitropiedDisplayManager& operator=(const NitropiedDisplayManager&) = delete;

    bool isAvailable() const override
    {
        const std::shared_ptr<const DisplaySnapshot> snapshot {getSnapshot()};
        return snapshot != nullptr && snapshot->available;
    }

    std::shared_ptr<const DisplaySnapshot> getSnapshot() const override
    {
        std::lock_guard<std::mutex> lock {mSnapshotMutex};
        return mSnapshot;
    }

    std::uint64_t getSequence() const override { return mSequence.load(); }

    void apply(const std::string& output, const std::string& mode) override
    {
        postCommand({Type::apply, output, mode});
    }

    void confirm() override { postCommand({Type::confirm, {}, {}}); }
    void revert() override { postCommand({Type::revert, {}, {}}); }

    void setChangeCallback(std::function<void()> callback) override
    {
        std::lock_guard<std::mutex> lock {mCallbackMutex};
        mChangeCallback = std::move(callback);
    }

private:
    enum class Type {
        apply,
        confirm,
        revert
    };

    struct Command {
        Type type;
        std::string output;
        std::string mode;
    };

    void wake()
    {
        if (mWakeFd < 0)
            return;
        const std::uint64_t counter {1};
        if (::write(mWakeFd, &counter, sizeof(counter)) < 0 && errno != EAGAIN)
            LOG(LogWarning) << "Display: could not signal the worker";
    }

    void drainWake()
    {
        std::uint64_t counter {0};
        if (::read(mWakeFd, &counter, sizeof(counter)) < 0 && errno != EAGAIN)
            LOG(LogWarning) << "Display: could not drain the worker wakeup";
    }

    void postCommand(Command command)
    {
        {
            std::lock_guard<std::mutex> lock {mCommandMutex};
            if (mCommands.size() >= sMaxQueuedCommands)
                return;
            mCommands.push_back(std::move(command));
        }
        wake();
    }

    void publish(DisplaySnapshot snapshot)
    {
        std::uint64_t sequence {mSequence.load() + 1};
        if (snapshot.sequence > sequence)
            sequence = snapshot.sequence;
        snapshot.sequence = sequence;
        mSequence.store(sequence);

        std::shared_ptr<const DisplaySnapshot> shared {
            std::make_shared<const DisplaySnapshot>(std::move(snapshot))};
        {
            std::lock_guard<std::mutex> lock {mSnapshotMutex};
            mSnapshot = shared;
        }
        std::function<void()> callback;
        {
            std::lock_guard<std::mutex> lock {mCallbackMutex};
            callback = mChangeCallback;
        }
        if (callback)
            callback();
    }

    void publishUnavailable(const std::string& error)
    {
        if (!mPublishedAvailable && mLastPublishedError == error)
            return;
        mPublishedAvailable = false;
        mLastPublishedError = error;
        DisplaySnapshot snapshot;
        snapshot.available = false;
        snapshot.lastError = error;
        snapshot.errorSequence = ++mErrorSequence;
        publish(std::move(snapshot));
    }

    void publishDaemonSnapshot(DisplaySnapshot snapshot)
    {
        mPublishedAvailable = snapshot.available;
        mLastPublishedError = snapshot.lastError;
        publish(std::move(snapshot));
    }

    void reportClientError(const std::string& message)
    {
        std::shared_ptr<const DisplaySnapshot> current {getSnapshot()};
        DisplaySnapshot snapshot {current != nullptr ? *current : DisplaySnapshot {}};
        snapshot.lastError = message;
        snapshot.errorSequence = ++mErrorSequence;
        publish(std::move(snapshot));
    }

    void failCommand(const std::string& message)
    {
        LOG(LogWarning) << "Display: " << message;
        reportClientError(message);
    }

    void run()
    {
        while (!mStopping.load()) {
            if (mSocketFd < 0) {
                std::string error;
                if (!connectAndSubscribe(error)) {
                    publishUnavailable(error);
                    waitBackoff();
                    continue;
                }
                mBackoffMs = sInitialBackoffMs;
            }

            pollfd descriptors[2] {
                {mWakeFd, POLLIN, 0},
                {mSocketFd, POLLIN, 0},
            };
            const int ready {::poll(descriptors, 2, -1)};
            if (ready < 0) {
                if (errno == EINTR)
                    continue;
                publishUnavailable("cannot wait for the session daemon");
                closeSubscription();
                waitBackoff();
                continue;
            }
            if (descriptors[0].revents & POLLIN)
                drainWake();
            if (descriptors[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) {
                std::string error;
                bool closed {false};
                for (;;) {
                    std::string body;
                    const FrameResult result {readFrame(mSocketFd, mReceiveBuffer, body, 0, error)};
                    if (result == FrameResult::idle)
                        break;
                    if (result == FrameResult::closed) {
                        closed = true;
                        break;
                    }
                    if (!handleEvent(body, error)) {
                        closed = true;
                        break;
                    }
                }
                if (closed) {
                    closeSubscription();
                    publishUnavailable(error);
                    waitBackoff();
                    continue;
                }
            }
            handleCommands();
        }
        closeSubscription();
    }

    bool connectAndSubscribe(std::string& error)
    {
        const int fd {connectSocket(mCredentials.socketPath, sConnectTimeoutMs, error)};
        if (fd < 0)
            return false;
        mSocketFd = fd;
        mReceiveBuffer.clear();
        mSubscribed = false;

        const std::string requestId {randomRequestId()};
        RequestBuilder builder {sSubscribeAction, requestId, mCredentials};
        builder.subscribe();
        if (!sendFrame(mSocketFd, builder.finish(), sConnectTimeoutMs, error)) {
            closeSubscription();
            return false;
        }

        std::string body;
        const FrameResult result {
            readFrame(mSocketFd, mReceiveBuffer, body, sHandshakeTimeoutMs, error)};
        if (result != FrameResult::frame) {
            closeSubscription();
            if (result == FrameResult::idle && error.empty())
                error = "the session daemon did not answer the subscription";
            return false;
        }
        DisplaySnapshot snapshot;
        if (!parseSubscribeReply(body, requestId, snapshot, error)) {
            closeSubscription();
            return false;
        }
        mSubscribed = true;
        publishDaemonSnapshot(std::move(snapshot));
        return true;
    }

    bool parseSubscribeReply(const std::string& body,
                             const std::string& requestId,
                             DisplaySnapshot& snapshot,
                             std::string& error)
    {
        rapidjson::Document document;
        if (!parseJson(body, document, error) || !checkEnvelope(document, sResponseSchema, error))
            return false;
        std::string actualId;
        if (!getString(document, "requestId", actualId, error))
            return false;
        if (actualId != requestId) {
            error = "the session daemon answered a different request";
            return false;
        }
        std::string status;
        if (!getString(document, "status", status, error))
            return false;
        if (status != "ok") {
            error = replyError(document, "the session daemon refused the display subscription");
            return false;
        }
        const auto result {document.FindMember("result")};
        if (result == document.MemberEnd() || !result->value.IsObject()) {
            error = "the session daemon returned no subscription result";
            return false;
        }
        const auto snapshots {result->value.FindMember("snapshots")};
        if (snapshots == result->value.MemberEnd() || !snapshots->value.IsObject()) {
            error = "the session daemon returned no display snapshot";
            return false;
        }
        const auto display {snapshots->value.FindMember(sDisplayTopic)};
        if (display == snapshots->value.MemberEnd()) {
            error = "the session daemon did not include the display snapshot";
            return false;
        }
        return DisplaySnapshotParser::parse(display->value, snapshot, error);
    }

    bool handleEvent(const std::string& body, std::string& error)
    {
        rapidjson::Document document;
        if (!parseJson(body, document, error) || !checkEnvelope(document, sEventSchema, error))
            return false;
        std::string topic;
        if (!getString(document, "topic", topic, error))
            return false;
        if (topic != sDisplayTopic) {
            error = "the session daemon pushed an unknown topic";
            return false;
        }
        const auto snapshot {document.FindMember("snapshot")};
        if (snapshot == document.MemberEnd()) {
            error = "the session daemon pushed an event without a snapshot";
            return false;
        }
        DisplaySnapshot parsed;
        if (!DisplaySnapshotParser::parse(snapshot->value, parsed, error))
            return false;
        publishDaemonSnapshot(std::move(parsed));
        return true;
    }

    void handleCommands()
    {
        std::deque<Command> commands;
        {
            std::lock_guard<std::mutex> lock {mCommandMutex};
            commands.swap(mCommands);
        }
        for (const Command& command : commands)
            sendCommand(command);
    }

    void sendCommand(const Command& command)
    {
        std::string error;
        const int fd {connectSocket(mCredentials.socketPath, sConnectTimeoutMs, error)};
        if (fd < 0) {
            failCommand(error);
            return;
        }
        const std::string requestId {randomRequestId()};
        RequestBuilder builder {sActionName(command.type), requestId, mCredentials};
        switch (command.type) {
            case Type::apply:
                builder.apply(command.output, command.mode);
                break;
            case Type::confirm:
            case Type::revert:
                builder.empty();
                break;
        }
        const bool sent {sendFrame(fd, builder.finish(), sConnectTimeoutMs, error)};
        std::string reply;
        if (sent) {
            std::string buffer;
            const FrameResult result {readFrame(fd, buffer, reply, sCommandTimeoutMs, error)};
            if (result != FrameResult::frame)
                error = error.empty() ? "the session daemon did not answer the command" : error;
        }
        ::close(fd);
        if (!sent || reply.empty()) {
            failCommand(error);
            return;
        }
        handleCommandReply(reply);
    }

    void handleCommandReply(const std::string& body)
    {
        rapidjson::Document document;
        std::string error;
        if (!parseJson(body, document, error) || !checkEnvelope(document, sResponseSchema, error)) {
            failCommand(error);
            return;
        }
        std::string status;
        if (!getString(document, "status", status, error)) {
            failCommand(error);
            return;
        }
        if (status != "ok") {
            const std::string message {
                replyError(document, "the session daemon refused the display command")};
            LOG(LogWarning) << "Display: the session daemon refused a command: " << message;
            reportClientError(message);
            return;
        }
        const auto result {document.FindMember("result")};
        if (result == document.MemberEnd()) {
            failCommand("the session daemon returned no display status");
            return;
        }
        DisplaySnapshot snapshot;
        if (!DisplaySnapshotParser::parse(result->value, snapshot, error)) {
            failCommand(error);
            return;
        }
        publishDaemonSnapshot(std::move(snapshot));
    }

    static const char* sActionName(const Type type)
    {
        switch (type) {
            case Type::apply:
                return "display-apply";
            case Type::confirm:
                return "display-confirm";
            case Type::revert:
                return "display-revert";
        }
        return "";
    }

    void waitBackoff()
    {
        const auto deadline {std::chrono::steady_clock::now() +
                             std::chrono::milliseconds {mBackoffMs}};
        while (!mStopping.load()) {
            const auto remaining {std::chrono::duration_cast<std::chrono::milliseconds>(
                                      deadline - std::chrono::steady_clock::now())
                                      .count()};
            if (remaining <= 0)
                break;
            pollfd descriptor {mWakeFd, POLLIN, 0};
            const int ready {::poll(&descriptor, 1, static_cast<int>(remaining))};
            if (ready < 0 && errno != EINTR)
                break;
            if (ready > 0 && (descriptor.revents & POLLIN))
                drainWake();
        }
        mBackoffMs = std::min(mBackoffMs * 2, sMaxBackoffMs);
    }

    void closeSubscription()
    {
        if (mSocketFd >= 0) {
            ::close(mSocketFd);
            mSocketFd = -1;
        }
        mReceiveBuffer.clear();
        mSubscribed = false;
    }

    const DaemonRpcSession::Credentials mCredentials;
    int mWakeFd {-1};
    int mSocketFd {-1};
    std::string mReceiveBuffer;
    bool mSubscribed {false};
    std::uint64_t mBackoffMs {sInitialBackoffMs};
    std::atomic<bool> mStopping {false};
    std::thread mThread;

    mutable std::mutex mSnapshotMutex;
    std::shared_ptr<const DisplaySnapshot> mSnapshot;
    std::atomic<std::uint64_t> mSequence {0};
    std::atomic<std::uint64_t> mErrorSequence {0};

    bool mPublishedAvailable {true};
    std::string mLastPublishedError;

    std::mutex mCallbackMutex;
    std::function<void()> mChangeCallback;

    std::mutex mCommandMutex;
    std::deque<Command> mCommands;
};

std::unique_ptr<DisplayManager> createNitropiedDisplayManager()
{
    return std::make_unique<NitropiedDisplayManager>(DaemonRpcSession::capture());
}

#endif // DISPLAY_MANAGER_NITROPIED
