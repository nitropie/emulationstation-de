//  SPDX-License-Identifier: MIT

#include "NitropiedMockServer.h"

#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>

constexpr int sVersion {1};
constexpr int sReadTimeoutMs {3000};
constexpr std::uint32_t sMaxFrameBytes {1024U * 1024U};

static std::string makeDirectory()
{
    char pattern[] {"/tmp/es-de-nitropied-XXXXXX"};
    char* directory {mkdtemp(pattern)};
    return directory == nullptr ? std::string {} : std::string {directory};
}

static bool writeAll(const int fd, const std::string& bytes)
{
    std::size_t sent {0};
    while (sent < bytes.size()) {
        const ssize_t written {::send(fd, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL)};
        if (written <= 0)
            return false;
        sent += static_cast<std::size_t>(written);
    }
    return true;
}

static bool writeBody(const int fd, const std::string& body)
{
    const std::uint32_t length {static_cast<std::uint32_t>(body.size())};
    std::string frame;
    for (int shift {24}; shift >= 0; shift -= 8)
        frame.push_back(static_cast<char>((length >> shift) & 0xffU));
    frame += body;
    return writeAll(fd, frame);
}

static std::string replyEnvelope(const std::string& requestId, const std::string& result)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer {buffer};
    writer.StartObject();
    writer.Key("schema");
    writer.String("nitropie.rpc-response");
    writer.Key("version");
    writer.Int(sVersion);
    writer.Key("requestId");
    writer.String(requestId.c_str());
    writer.Key("status");
    writer.String("ok");
    writer.Key("result");
    rapidjson::Document document;
    document.Parse(result.c_str(), result.size());
    document.Accept(writer);
    writer.EndObject();
    return std::string {buffer.GetString(), buffer.GetSize()};
}

static std::string refusedEnvelope(const std::string& requestId, const std::string& error)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer {buffer};
    writer.StartObject();
    writer.Key("schema");
    writer.String("nitropie.rpc-response");
    writer.Key("version");
    writer.Int(sVersion);
    writer.Key("requestId");
    writer.String(requestId.c_str());
    writer.Key("status");
    writer.String("refused");
    writer.Key("error");
    writer.String(error.c_str());
    writer.EndObject();
    return std::string {buffer.GetString(), buffer.GetSize()};
}

static bool readAll(const int fd, char* into, const std::size_t count)
{
    const auto deadline {std::chrono::steady_clock::now() +
                         std::chrono::milliseconds {sReadTimeoutMs}};
    std::size_t got {0};
    while (got < count) {
        pollfd descriptor {fd, POLLIN, 0};
        const auto remaining {std::chrono::duration_cast<std::chrono::milliseconds>(
                                  deadline - std::chrono::steady_clock::now())
                                  .count()};
        const int ready {::poll(&descriptor, 1, remaining < 0 ? 0 : static_cast<int>(remaining))};
        if (ready <= 0)
            return false;
        const ssize_t countRead {::recv(fd, into + got, count - got, 0)};
        if (countRead <= 0)
            return false;
        got += static_cast<std::size_t>(countRead);
    }
    return true;
}

NitropiedMockServer::NitropiedMockServer(std::string topic, std::string initialSnapshot)
    : mTopic {std::move(topic)}
    , mInitialSnapshot {std::move(initialSnapshot)}
{
}

NitropiedMockServer::~NitropiedMockServer()
{
    mStopping.store(true);
    if (mStopFd >= 0) {
        const std::uint64_t counter {1};
        const ssize_t ignored {::write(mStopFd, &counter, sizeof(counter))};
        (void)ignored;
    }
    if (mThread.joinable())
        mThread.join();
    {
        std::lock_guard<std::mutex> lock {mMutex};
        if (mSubscriberFd >= 0) {
            ::close(mSubscriberFd);
            mSubscriberFd = -1;
        }
    }
    if (mListenFd >= 0)
        ::close(mListenFd);
    if (mStopFd >= 0)
        ::close(mStopFd);
    if (!mSocketPath.empty())
        ::unlink(mSocketPath.c_str());
    if (!mDirectory.empty())
        ::rmdir(mDirectory.c_str());
}

void NitropiedMockServer::start()
{
    mDirectory = makeDirectory();
    mSocketPath = mDirectory + "/nitropied.sock";
    mListenFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, mSocketPath.c_str(), mSocketPath.size() + 1);
    if (::bind(mListenFd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0)
        std::abort();
    ::fcntl(mListenFd, F_SETFD, FD_CLOEXEC);
    if (::listen(mListenFd, 8) != 0)
        std::abort();
    mStopFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    mThread = std::thread {&NitropiedMockServer::acceptLoop, this};
}

bool NitropiedMockServer::readFrame(const int fd, std::string& body)
{
    unsigned char header[4] {};
    if (!readAll(fd, reinterpret_cast<char*>(header), sizeof(header)))
        return false;
    const std::uint32_t length {(static_cast<std::uint32_t>(header[0]) << 24) |
                                (static_cast<std::uint32_t>(header[1]) << 16) |
                                (static_cast<std::uint32_t>(header[2]) << 8) |
                                static_cast<std::uint32_t>(header[3])};
    if (length == 0 || length > sMaxFrameBytes)
        return false;
    body.resize(length);
    return readAll(fd, body.data(), body.size());
}

bool NitropiedMockServer::writeFrame(const int fd, const std::string& body)
{
    return writeBody(fd, body);
}

static std::string unavailableDisplaySnapshot()
{
    return R"({"outputs":[],"cap":null,"capIgnored":false,"defaultMode":null,"stored":null,)"
           R"("pending":null,"device":null,"problem":"no display output is connected"})";
}

std::string NitropiedMockServer::subscribeReply(const std::string& requestId,
                                                const Request& request) const
{
    std::string snapshot;
    std::string error;
    bool malformed {false};
    {
        std::lock_guard<std::mutex> lock {mConfigMutex};
        snapshot = mInitialSnapshot;
        error = mSubscribeError;
        malformed = mMalformedReply;
    }
    if (malformed)
        return "{\"schema\":";
    if (!error.empty())
        return refusedEnvelope(requestId, error);
    std::vector<std::string> topics;
    for (const std::string& topic : request.topics) {
        if (topic.empty() || std::find(topics.cbegin(), topics.cend(), topic) != topics.cend())
            continue;
        if (topic == mTopic || topic == "display")
            topics.push_back(topic);
    }
    if (topics.empty())
        topics.push_back(mTopic);
    rapidjson::StringBuffer result;
    rapidjson::Writer<rapidjson::StringBuffer> writer {result};
    writer.StartObject();
    writer.Key("subscribed");
    writer.StartArray();
    for (const std::string& topic : topics)
        writer.String(topic.c_str());
    writer.EndArray();
    writer.Key("snapshots");
    writer.StartObject();
    for (const std::string& topic : topics) {
        writer.Key(topic.c_str());
        const std::string& value {topic == mTopic ? snapshot : unavailableDisplaySnapshot()};
        rapidjson::Document document;
        document.Parse(value.c_str(), value.size());
        if (document.HasParseError())
            writer.String(value.c_str());
        else
            document.Accept(writer);
    }
    writer.EndObject();
    writer.EndObject();
    return replyEnvelope(requestId, std::string {result.GetString(), result.GetSize()});
}

std::string NitropiedMockServer::commandReply(const std::string& requestId,
                                              const std::string& action) const
{
    std::string error;
    std::string result {"{\"accepted\":true}"};
    bool malformed {false};
    {
        std::lock_guard<std::mutex> lock {mConfigMutex};
        error = mCommandRefusal;
        malformed = mMalformedReply;
        const auto configured {mActionResults.find(action)};
        if (configured != mActionResults.end())
            result = configured->second;
        else if (action == "display-status")
            result = mTopic == "display" ? mInitialSnapshot : unavailableDisplaySnapshot();
    }
    if (malformed)
        return "{\"schema\":";
    if (!error.empty())
        return refusedEnvelope(requestId, error);
    return replyEnvelope(requestId, result);
}

void NitropiedMockServer::setInitialSnapshot(std::string snapshot)
{
    std::lock_guard<std::mutex> lock {mConfigMutex};
    mInitialSnapshot = std::move(snapshot);
}

void NitropiedMockServer::setSubscribeError(std::string error)
{
    std::lock_guard<std::mutex> lock {mConfigMutex};
    mSubscribeError = std::move(error);
}

void NitropiedMockServer::setMalformedReply(const bool malformed)
{
    std::lock_guard<std::mutex> lock {mConfigMutex};
    mMalformedReply = malformed;
}

void NitropiedMockServer::setCommandRefusal(std::string error)
{
    std::lock_guard<std::mutex> lock {mConfigMutex};
    mCommandRefusal = std::move(error);
}

void NitropiedMockServer::setActionResult(std::string action, std::string result)
{
    std::lock_guard<std::mutex> lock {mConfigMutex};
    mActionResults[std::move(action)] = std::move(result);
}

void NitropiedMockServer::handleConnection(const int fd)
{
    std::string body;
    if (!readFrame(fd, body)) {
        ::close(fd);
        return;
    }

    rapidjson::Document document;
    document.Parse(body.c_str(), body.size());
    if (document.HasParseError() || !document.IsObject()) {
        ::close(fd);
        return;
    }

    Request request;
    const auto action {document.FindMember("action")};
    if (action != document.MemberEnd() && action->value.IsString())
        request.action = action->value.GetString();
    const auto source {document.FindMember("sourceProfileId")};
    if (source != document.MemberEnd() && source->value.IsString())
        request.sourceProfileId = source->value.GetString();
    const auto nonce {document.FindMember("sessionNonce")};
    if (nonce != document.MemberEnd() && nonce->value.IsString())
        request.sessionNonce = nonce->value.GetString();
    const auto payload {document.FindMember("payload")};
    if (payload != document.MemberEnd() && payload->value.IsObject()) {
        const auto ssid {payload->value.FindMember("ssid")};
        if (ssid != payload->value.MemberEnd() && ssid->value.IsString())
            request.ssid = ssid->value.GetString();
        const auto passphrase {payload->value.FindMember("passphrase")};
        if (passphrase != payload->value.MemberEnd() && passphrase->value.IsString())
            request.passphrase = passphrase->value.GetString();
        const auto device {payload->value.FindMember("devicePath")};
        if (device != payload->value.MemberEnd() && device->value.IsString())
            request.devicePath = device->value.GetString();
        const auto output {payload->value.FindMember("output")};
        if (output != payload->value.MemberEnd() && output->value.IsString())
            request.output = output->value.GetString();
        const auto mode {payload->value.FindMember("mode")};
        if (mode != payload->value.MemberEnd() && mode->value.IsString())
            request.mode = mode->value.GetString();
        const auto powered {payload->value.FindMember("powered")};
        if (powered != payload->value.MemberEnd() && powered->value.IsBool()) {
            request.hasPowered = true;
            request.powered = powered->value.GetBool();
        }
        const auto enabled {payload->value.FindMember("enabled")};
        if (enabled != payload->value.MemberEnd() && enabled->value.IsBool()) {
            request.hasEnabled = true;
            request.enabled = enabled->value.GetBool();
        }
        const auto topics {payload->value.FindMember("topics")};
        if (topics != payload->value.MemberEnd() && topics->value.IsArray()) {
            for (const rapidjson::Value& topic : topics->value.GetArray()) {
                if (topic.IsString())
                    request.topics.emplace_back(topic.GetString());
            }
        }
    }

    const auto requestId {document.FindMember("requestId")};
    const std::string id {requestId != document.MemberEnd() && requestId->value.IsString() ?
                              requestId->value.GetString() :
                              std::string {}};

    if (request.action == "subscribe") {
        std::lock_guard<std::mutex> lock {mMutex};
        mRequests.push_back(request);
        if (mSubscriberFd >= 0)
            ::close(mSubscriberFd);
        mSubscriberFd = fd;
        mSubscriberConnected = true;
        mSubscriberClosed = false;
        if (!writeBody(fd, subscribeReply(id, request))) {
            ::close(fd);
            mSubscriberFd = -1;
            mSubscriberConnected = false;
            mSubscriberClosed = true;
        }
        mRequestCondition.notify_all();
        mSubscriberCondition.notify_all();
        return;
    }

    const std::string reply {commandReply(id, request.action)};
    {
        std::lock_guard<std::mutex> lock {mMutex};
        mLastCommandReply = reply;
        mRequests.push_back(request);
        mRequestCondition.notify_all();
    }
    writeBody(fd, reply);
    ::close(fd);
}

void NitropiedMockServer::acceptLoop()
{
    while (!mStopping.load()) {
        pollfd descriptors[3] {
            {mListenFd, POLLIN, 0},
            {mStopFd, POLLIN, 0},
            {-1, POLLIN, 0},
        };
        {
            std::lock_guard<std::mutex> lock {mMutex};
            descriptors[2].fd = mSubscriberFd;
        }
        const int ready {::poll(descriptors, 3, 50)};
        if (ready < 0 && errno != EINTR)
            break;
        if (descriptors[1].revents & POLLIN)
            break;
        if (descriptors[2].fd >= 0 && (descriptors[2].revents & (POLLIN | POLLHUP | POLLERR))) {
            char scratch[256];
            const ssize_t count {::recv(descriptors[2].fd, scratch, sizeof(scratch), 0)};
            if (count <= 0) {
                std::lock_guard<std::mutex> lock {mMutex};
                if (mSubscriberFd == descriptors[2].fd) {
                    ::close(mSubscriberFd);
                    mSubscriberFd = -1;
                    mSubscriberClosed = true;
                    mSubscriberCondition.notify_all();
                }
            }
        }
        if (descriptors[0].revents & POLLIN) {
            const int fd {::accept(mListenFd, nullptr, nullptr)};
            if (fd >= 0)
                handleConnection(fd);
        }
    }
}

bool NitropiedMockServer::pushSnapshot(const std::string& snapshot)
{
    const std::string event {"{\"schema\":\"nitropie.rpc-event\",\"version\":1,"
                             "\"topic\":\"" +
                             mTopic + "\",\"snapshot\":" + snapshot + "}"};
    std::lock_guard<std::mutex> lock {mMutex};
    if (mSubscriberFd < 0)
        return false;
    return writeFrame(mSubscriberFd, event);
}

bool NitropiedMockServer::pushEvent(const std::string& eventDocument)
{
    std::lock_guard<std::mutex> lock {mMutex};
    if (mSubscriberFd < 0)
        return false;
    return writeFrame(mSubscriberFd, eventDocument);
}

bool NitropiedMockServer::pushMalformedEvent()
{
    std::lock_guard<std::mutex> lock {mMutex};
    if (mSubscriberFd < 0)
        return false;
    return writeFrame(mSubscriberFd, "{\"schema\":\"nitropie.rpc-event\",");
}

bool NitropiedMockServer::closeSubscriber()
{
    std::lock_guard<std::mutex> lock {mMutex};
    if (mSubscriberFd < 0)
        return false;
    ::close(mSubscriberFd);
    mSubscriberFd = -1;
    mSubscriberClosed = true;
    mSubscriberCondition.notify_all();
    return true;
}

std::size_t NitropiedMockServer::requestCount()
{
    std::lock_guard<std::mutex> lock {mMutex};
    return mRequests.size();
}

std::size_t NitropiedMockServer::requestCount(const std::string& action)
{
    std::lock_guard<std::mutex> lock {mMutex};
    return static_cast<std::size_t>(
        std::count_if(mRequests.cbegin(), mRequests.cend(),
                      [&action](const Request& request) { return request.action == action; }));
}

NitropiedMockServer::Request NitropiedMockServer::requestAt(const std::string& action,
                                                            const std::size_t index)
{
    std::lock_guard<std::mutex> lock {mMutex};
    std::size_t seen {0};
    for (const Request& request : mRequests) {
        if (request.action != action)
            continue;
        if (seen == index)
            return request;
        ++seen;
    }
    return Request {};
}

std::string NitropiedMockServer::lastCommandReply()
{
    std::lock_guard<std::mutex> lock {mMutex};
    return mLastCommandReply;
}

bool NitropiedMockServer::waitForRequest(const std::string& action,
                                         const std::size_t count,
                                         const std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock {mMutex};
    return mRequestCondition.wait_for(lock, timeout, [&]() {
        return std::count_if(mRequests.cbegin(), mRequests.cend(),
                             [&action](const Request& request) {
                                 return request.action == action;
                             }) >= static_cast<std::ptrdiff_t>(count);
    });
}

bool NitropiedMockServer::waitForSubscriber(const std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock {mMutex};
    return mSubscriberCondition.wait_for(
        lock, timeout, [&]() { return mSubscriberConnected && !mSubscriberClosed; });
}

bool NitropiedMockServer::waitForSubscriberClosed(const std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock {mMutex};
    return mSubscriberCondition.wait_for(lock, timeout, [&]() { return mSubscriberClosed; });
}
