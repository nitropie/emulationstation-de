//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiManagerNitropied.cpp
//
//  Thin-client Wi-Fi implementation. One background thread owns a persistent subscribe(["wifi"])
//  connection to nitropied.sock and publishes every snapshot it receives. The UI thread only reads
//  the published snapshot and posts commands into a queue that an eventfd wakes up; it never
//  touches the socket.
//

#include "wifi/WifiManager.h"

#if defined(WIFI_MANAGER_NITROPIED) || defined(WIFI_MANAGER_WPASUPPLICANT)

#include "Log.h"
#include "SystemStatus.h"
#include "profiles/DaemonRpcSession.h"
#include "wifi/WifiManagerNitropied.h"
#include "wifi/WifiSecretBuffer.h"

#include "rapidjson/document.h"
#include "rapidjson/error/en.h"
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
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{
    constexpr const char* sRequestSchema {"nitropie.rpc-request"};
    constexpr const char* sResponseSchema {"nitropie.rpc-response"};
    constexpr const char* sEventSchema {"nitropie.rpc-event"};
    constexpr int sVersion {1};
    constexpr const char* sWifiTopic {"wifi"};
    constexpr const char* sSubscribeAction {"subscribe"};
    // Requests and replies are small; the daemon caps a frame at 1 MiB.
    constexpr std::uint32_t sMaxFrameBytes {1024U * 1024U};
    constexpr int sConnectTimeoutMs {1000};
    constexpr int sHandshakeTimeoutMs {3000};
    constexpr int sCommandTimeoutMs {2000};
    constexpr std::uint64_t sInitialBackoffMs {100};
    constexpr std::uint64_t sMaxBackoffMs {2000};
    constexpr std::size_t sMaxQueuedCommands {64};

    enum class FrameResult { frame, idle, closed };

    //------------------------------------------------------------------------------------------
    // Wire helpers.

    bool sendAll(const int fd, const std::string& frame, const int timeoutMs, std::string& error)
    {
        const auto deadline {std::chrono::steady_clock::now() +
                             std::chrono::milliseconds {timeoutMs}};
        std::size_t sent {0};
        while (sent < frame.size()) {
            const ssize_t written {
                ::send(fd, frame.data() + sent, frame.size() - sent, MSG_NOSIGNAL)};
            if (written > 0) {
                sent += static_cast<std::size_t>(written);
                continue;
            }
            if (written < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                if (errno == EINTR)
                    continue;
                error = "cannot send to the session daemon";
                return false;
            }
            const auto remaining {std::chrono::duration_cast<std::chrono::milliseconds>(
                                      deadline - std::chrono::steady_clock::now())
                                      .count()};
            if (remaining <= 0) {
                error = "the session daemon did not accept the request in time";
                return false;
            }
            pollfd descriptor {fd, POLLOUT, 0};
            const int ready {::poll(&descriptor, 1, static_cast<int>(remaining))};
            if (ready < 0 && errno != EINTR) {
                error = "cannot wait for the session daemon";
                return false;
            }
            if (ready == 0) {
                error = "the session daemon did not accept the request in time";
                return false;
            }
        }
        return true;
    }

    FrameResult readFrame(const int fd,
                          std::string& buffer,
                          std::string& body,
                          const int timeoutMs,
                          std::string& error)
    {
        const auto deadline {std::chrono::steady_clock::now() +
                             std::chrono::milliseconds {timeoutMs}};
        for (;;) {
            if (buffer.size() >= 4) {
                const std::uint32_t length {(static_cast<std::uint32_t>(
                                                 static_cast<unsigned char>(buffer[0]))
                                             << 24) |
                                            (static_cast<std::uint32_t>(
                                                 static_cast<unsigned char>(buffer[1]))
                                             << 16) |
                                            (static_cast<std::uint32_t>(
                                                 static_cast<unsigned char>(buffer[2]))
                                             << 8) |
                                            static_cast<std::uint32_t>(
                                                static_cast<unsigned char>(buffer[3]))};
                if (length == 0 || length > sMaxFrameBytes) {
                    error = "the session daemon sent an invalid frame";
                    return FrameResult::closed;
                }
                if (buffer.size() >= 4U + length) {
                    body = buffer.substr(4, length);
                    buffer.erase(0, 4U + length);
                    return FrameResult::frame;
                }
            }

            const auto remaining {std::chrono::duration_cast<std::chrono::milliseconds>(
                                      deadline - std::chrono::steady_clock::now())
                                      .count()};
            // A zero timeout still gets one non-blocking poll: the caller saw POLLIN and the
            // frame may be complete in the kernel buffer.
            pollfd descriptor {fd, POLLIN, 0};
            const int ready {
                ::poll(&descriptor, 1, remaining < 0 ? 0 : static_cast<int>(remaining))};
            if (ready < 0) {
                if (errno == EINTR)
                    continue;
                error = "cannot wait for the session daemon";
                return FrameResult::closed;
            }
            if (ready == 0) {
                if (timeoutMs > 0)
                    error = "the session daemon did not answer in time";
                return FrameResult::idle;
            }

            char chunk[4096];
            const ssize_t count {::recv(fd, chunk, sizeof(chunk), 0)};
            if (count == 0) {
                error = "the session daemon closed the connection";
                return FrameResult::closed;
            }
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    return FrameResult::idle;
                error = "cannot read from the session daemon";
                return FrameResult::closed;
            }
            buffer.append(chunk, static_cast<std::size_t>(count));
        }
    }

    // Sends the four-byte big-endian length followed by the body. The body is sent from the
    // caller's buffer, so no extra copy of a passphrase is made here.
    bool sendFrame(const int fd, const std::string& body, const int timeoutMs, std::string& error)
    {
        const std::uint32_t length {static_cast<std::uint32_t>(body.size())};
        const char header[4] {
            static_cast<char>((length >> 24) & 0xffU),
            static_cast<char>((length >> 16) & 0xffU),
            static_cast<char>((length >> 8) & 0xffU),
            static_cast<char>(length & 0xffU),
        };
        if (!sendAll(fd, std::string(header, sizeof(header)), timeoutMs, error))
            return false;
        return sendAll(fd, body, timeoutMs, error);
    }

    int connectSocket(const std::string& path, const int timeoutMs, std::string& error)
    {
        if (path.empty()) {
            error = "the session daemon socket is not set";
            return -1;
        }
        sockaddr_un address {};
        address.sun_family = AF_UNIX;
#if defined(__APPLE__)
        address.sun_len = static_cast<unsigned char>(sizeof(address));
#endif
        if (path.size() >= sizeof(address.sun_path)) {
            error = "the session daemon socket path is too long";
            return -1;
        }
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);

        const int fd {::socket(AF_UNIX, SOCK_STREAM, 0)};
        if (fd < 0) {
            error = "cannot create the session client socket";
            return -1;
        }
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        const int flags {::fcntl(fd, F_GETFL, 0)};
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

        const int status {
            ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address))};
        if (status != 0 && errno != EINPROGRESS) {
            error = "cannot connect to the session daemon";
            ::close(fd);
            return -1;
        }
        if (status != 0) {
            pollfd descriptor {fd, POLLOUT, 0};
            const int ready {::poll(&descriptor, 1, timeoutMs)};
            if (ready <= 0) {
                error = "the session daemon did not answer within 3 seconds";
                ::close(fd);
                return -1;
            }
            int socketError {0};
            socklen_t length {sizeof(socketError)};
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socketError, &length) != 0 ||
                socketError != 0) {
                error = "cannot connect to the session daemon";
                ::close(fd);
                return -1;
            }
        }
        return fd;
    }

    std::string randomRequestId()
    {
        std::random_device device;
        constexpr const char* digits {"0123456789abcdef"};
        std::string id;
        id.reserve(32);
        for (int index {0}; index < 32; ++index)
            id.push_back(digits[device() % 16]);
        return id;
    }

    //------------------------------------------------------------------------------------------
    // Snapshot parsing.

    bool getString(const rapidjson::Value& object,
                   const char* name,
                   std::string& value,
                   std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsString()) {
            error = std::string {"the Wi-Fi snapshot is missing the "} + name + " string";
            return false;
        }
        value = member->value.GetString();
        return true;
    }

    bool getBool(const rapidjson::Value& object,
                 const char* name,
                 bool& value,
                 std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsBool()) {
            error = std::string {"the Wi-Fi snapshot is missing the "} + name + " boolean";
            return false;
        }
        value = member->value.GetBool();
        return true;
    }

    bool getUnsigned(const rapidjson::Value& object,
                     const char* name,
                     std::uint64_t& value,
                     std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() ||
            !(member->value.IsUint64() ||
              (member->value.IsInt64() && member->value.GetInt64() >= 0))) {
            error = std::string {"the Wi-Fi snapshot is missing the "} + name + " number";
            return false;
        }
        value = member->value.IsUint64() ? member->value.GetUint64() :
                                           static_cast<std::uint64_t>(member->value.GetInt64());
        return true;
    }

    bool getSigned(const rapidjson::Value& object,
                   const char* name,
                   std::int64_t& value,
                   std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() ||
            !(member->value.IsInt64() || member->value.IsUint64())) {
            error = std::string {"the Wi-Fi snapshot is missing the "} + name + " number";
            return false;
        }
        value = member->value.IsInt64() ? member->value.GetInt64() :
                                          static_cast<std::int64_t>(member->value.GetUint64());
        return true;
    }

    bool parseSecurity(const std::string& name, WifiSecurity& security)
    {
        if (name == "open")
            security = WifiSecurity::open;
        else if (name == "personal")
            security = WifiSecurity::personal;
        else if (name == "enterprise")
            security = WifiSecurity::enterprise;
        else
            return false;
        return true;
    }

    bool parseKeyMgmt(const std::string& name, WifiKeyMgmt& keyMgmt)
    {
        if (name == "none")
            keyMgmt = WifiKeyMgmt::none;
        else if (name == "wpaPsk")
            keyMgmt = WifiKeyMgmt::wpaPsk;
        else if (name == "sae")
            keyMgmt = WifiKeyMgmt::sae;
        else if (name == "wpaEap")
            keyMgmt = WifiKeyMgmt::wpaEap;
        else
            return false;
        return true;
    }

    bool parsePending(const std::string& name, WifiOp& pending)
    {
        if (name == "none")
            pending = WifiOp::none;
        else if (name == "connecting")
            pending = WifiOp::connecting;
        else if (name == "disconnecting")
            pending = WifiOp::disconnecting;
        else if (name == "forgetting")
            pending = WifiOp::forgetting;
        else
            return false;
        return true;
    }

    bool parseSnapshot(const rapidjson::Value& value,
                       WifiSnapshot& snapshot,
                       std::string& error)
    {
        if (!value.IsObject()) {
            error = "the Wi-Fi snapshot is not an object";
            return false;
        }
        if (!getBool(value, "available", snapshot.available, error) ||
            !getBool(value, "powered", snapshot.powered, error) ||
            !getBool(value, "hardBlocked", snapshot.hardBlocked, error) ||
            !getString(value, "interfacePath", snapshot.interfacePath, error) ||
            !getString(value, "interfaceName", snapshot.interfaceName, error) ||
            !getString(value, "state", snapshot.state, error) ||
            !getBool(value, "scanning", snapshot.scanning, error) ||
            !getBool(value, "connected", snapshot.connected, error) ||
            !getString(value, "activeSsid", snapshot.activeSsid, error) ||
            !getString(value, "ipAddress", snapshot.ipAddress, error) ||
            !getString(value, "lastError", snapshot.lastError, error) ||
            !getString(value, "failedSsid", snapshot.failedSsid, error) ||
            !getBool(value, "lastErrorNeedsPasswordRetry",
                     snapshot.lastErrorNeedsPasswordRetry, error))
            return false;

        std::uint64_t errorSequence {0};
        std::uint64_t sequence {0};
        if (!getUnsigned(value, "errorSequence", errorSequence, error) ||
            !getUnsigned(value, "sequence", sequence, error))
            return false;
        snapshot.errorSequence = errorSequence;
        snapshot.sequence = sequence;

        const auto networks {value.FindMember("networks")};
        if (networks == value.MemberEnd() || !networks->value.IsArray()) {
            error = "the Wi-Fi snapshot is missing the networks array";
            return false;
        }
        snapshot.networks.clear();
        for (const rapidjson::Value& entry : networks->value.GetArray()) {
            if (!entry.IsObject()) {
                error = "the Wi-Fi snapshot has a non-object network";
                return false;
            }
            WifiNetwork network;
            if (!getString(entry, "ssid", network.ssid, error) ||
                !getBool(entry, "visible", network.visible, error) ||
                !getBool(entry, "saved", network.saved, error) ||
                !getBool(entry, "connected", network.connected, error))
                return false;
            std::int64_t rssi {0};
            std::int64_t signal {0};
            if (!getSigned(entry, "rssi", rssi, error) ||
                !getSigned(entry, "signal", signal, error))
                return false;
            network.rssi = static_cast<int>(rssi);
            network.signal = static_cast<int>(signal);
            std::string security;
            std::string keyMgmt;
            std::string pending;
            if (!getString(entry, "security", security, error) ||
                !getString(entry, "preferredKeyMgmt", keyMgmt, error) ||
                !getString(entry, "pending", pending, error))
                return false;
            if (!parseSecurity(security, network.security)) {
                error = "the Wi-Fi snapshot has an unknown network security " + security;
                return false;
            }
            if (!parseKeyMgmt(keyMgmt, network.preferredKeyMgmt)) {
                error = "the Wi-Fi snapshot has an unknown key management " + keyMgmt;
                return false;
            }
            if (!parsePending(pending, network.pending)) {
                error = "the Wi-Fi snapshot has an unknown pending operation " + pending;
                return false;
            }
            snapshot.networks.push_back(std::move(network));
        }
        return true;
    }

    bool parseJson(const std::string& body,
                   rapidjson::Document& document,
                   std::string& error)
    {
        document.Parse(body.c_str(), body.size());
        if (document.HasParseError()) {
            error = std::string {"the session daemon sent malformed JSON: "} +
                    rapidjson::GetParseError_En(document.GetParseError());
            return false;
        }
        if (!document.IsObject()) {
            error = "the session daemon sent a non-object frame";
            return false;
        }
        return true;
    }

    bool checkEnvelope(const rapidjson::Value& document,
                       const char* schema,
                       std::string& error)
    {
        std::string actualSchema;
        std::uint64_t version {0};
        if (!getString(document, "schema", actualSchema, error) ||
            !getUnsigned(document, "version", version, error))
            return false;
        if (actualSchema != schema) {
            error = "the session daemon sent an unexpected frame schema " + actualSchema;
            return false;
        }
        if (version != static_cast<std::uint64_t>(sVersion)) {
            error = "the session daemon sent an unexpected frame version";
            return false;
        }
        return true;
    }

    //------------------------------------------------------------------------------------------
    // Request building.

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
            mWriter.String(sWifiTopic);
            mWriter.EndArray();
            mWriter.EndObject();
        }

        void powered(const bool value)
        {
            payloadStart();
            mWriter.Key("powered");
            mWriter.Bool(value);
            payloadEnd();
        }

        void empty()
        {
            mWriter.Key("payload");
            mWriter.StartObject();
            mWriter.EndObject();
        }

        void ssid(const std::string& value)
        {
            payloadStart();
            mWriter.Key("ssid");
            mWriter.String(value.c_str(), static_cast<rapidjson::SizeType>(value.size()));
            payloadEnd();
        }

        void ssidAndPassphrase(const std::string& ssid,
                               const WifiSecret::Buffer& passphrase)
        {
            payloadStart();
            mWriter.Key("ssid");
            mWriter.String(ssid.c_str(), static_cast<rapidjson::SizeType>(ssid.size()));
            mWriter.Key("passphrase");
            const std::string& bytes {passphrase.bytes()};
            mWriter.String(bytes.c_str(), static_cast<rapidjson::SizeType>(bytes.size()));
            payloadEnd();
        }

        std::string finish()
        {
            mWriter.EndObject();
            return std::string {mBuffer.GetString(), mBuffer.GetSize()};
        }

        // The writer's backing buffer holds a copy of the passphrase for a password request.
        void wipe()
        {
            WifiSecret::wipe(const_cast<char*>(mBuffer.GetString()), mBuffer.GetSize());
        }

    private:
        void payloadStart()
        {
            mWriter.Key("payload");
            mWriter.StartObject();
        }

        void payloadEnd() { mWriter.EndObject(); }

        rapidjson::StringBuffer mBuffer;
        rapidjson::Writer<rapidjson::StringBuffer> mWriter {mBuffer};
    };
} // namespace

//----------------------------------------------------------------------------------------------
// The manager.

class NitropiedWifiManager : public WifiManager
{
public:
    explicit NitropiedWifiManager(DaemonRpcSession::Credentials credentials)
        : mCredentials {std::move(credentials)}
    {
        mWakeFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (mWakeFd < 0) {
            LOG(LogError) << "Wi-Fi: could not create the wake file descriptor: "
                          << std::strerror(errno);
            publishUnavailable("the Wi-Fi service is not available");
            return;
        }
        publishUnavailable(std::string {});
        mThread = std::thread {&NitropiedWifiManager::run, this};
    }

    ~NitropiedWifiManager() override
    {
        mStopping.store(true);
        wake();
        if (mThread.joinable())
            mThread.join();
        closeSubscription();
        if (mWakeFd >= 0)
            ::close(mWakeFd);
    }

    NitropiedWifiManager(const NitropiedWifiManager&) = delete;
    NitropiedWifiManager& operator=(const NitropiedWifiManager&) = delete;

    bool isAvailable() const override
    {
        const std::shared_ptr<const WifiSnapshot> snapshot {getSnapshot()};
        return snapshot != nullptr && snapshot->available;
    }

    std::shared_ptr<const WifiSnapshot> getSnapshot() const override
    {
        std::lock_guard<std::mutex> lock {mSnapshotMutex};
        return mSnapshot;
    }

    std::uint64_t getSequence() const override { return mSequence.load(); }

    void setPowered(const bool powered) override { postCommand({Type::setPowered, {}, {}, powered}); }
    void startScan() override { postCommand({Type::startScan, {}, {}, false}); }
    void connect(const std::string& ssid) override { postCommand({Type::connect, ssid, {}, false}); }
    void connectWithPassword(const std::string& ssid, const std::string& passphrase) override
    {
        postCommand({Type::connectWithPassword, ssid, WifiSecret::Buffer {passphrase}, false});
    }
    void disconnect() override { postCommand({Type::disconnect, {}, {}, false}); }
    void forget(const std::string& ssid) override { postCommand({Type::forget, ssid, {}, false}); }

private:
    enum class Type {
        setPowered,
        startScan,
        connect,
        connectWithPassword,
        disconnect,
        forget
    };

    // Move-only: the passphrase buffer wipes what it owns as soon as this command is destroyed.
    struct Command {
        Type type;
        std::string ssid;
        WifiSecret::Buffer passphrase;
        bool state;
    };

    void wake()
    {
        if (mWakeFd < 0)
            return;
        const std::uint64_t counter {1};
        if (::write(mWakeFd, &counter, sizeof(counter)) < 0 && errno != EAGAIN) {
            LOG(LogWarning) << "Wi-Fi: could not signal the worker";
        }
    }

    void drainWake()
    {
        std::uint64_t counter {0};
        if (::read(mWakeFd, &counter, sizeof(counter)) < 0 && errno != EAGAIN) {
            LOG(LogWarning) << "Wi-Fi: could not drain the worker wakeup";
        }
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

    //------------------------------------------------------------------------------------------
    // Publication.

    void publish(WifiSnapshot snapshot)
    {
        std::uint64_t sequence {mSequence.load() + 1};
        if (snapshot.sequence > sequence)
            sequence = snapshot.sequence;
        snapshot.sequence = sequence;
        mSequence.store(sequence);

        std::shared_ptr<const WifiSnapshot> shared {
            std::make_shared<const WifiSnapshot>(std::move(snapshot))};
        {
            std::lock_guard<std::mutex> lock {mSnapshotMutex};
            mSnapshot = shared;
        }
    }

    void publishUnavailable(const std::string& error)
    {
        if (!mPublishedAvailable && mLastPublishedError == error)
            return;
        WifiSnapshot snapshot;
        snapshot.available = false;
        snapshot.lastError = error;
        publishDaemonSnapshot(std::move(snapshot));
    }

    void publishDaemonSnapshot(WifiSnapshot snapshot)
    {
        const bool connectedTransition {snapshot.connected && !mPublishedConnected};
        const bool ssidChange {snapshot.activeSsid != mPublishedActiveSsid};
        mPublishedAvailable = snapshot.available;
        mPublishedConnected = snapshot.connected;
        mPublishedActiveSsid = snapshot.activeSsid;
        mLastPublishedError = snapshot.lastError;
        // The system status icon belongs to the same connection state the snapshot reports, so it
        // must not wait for its own poll interval when the network changes. The request is
        // raised before the snapshot becomes visible, so a reader that sees the transition also
        // sees the request.
        if (connectedTransition || ssidChange)
            SystemStatus::getInstance().setPollImmediately(true);
        publish(std::move(snapshot));
    }

    //------------------------------------------------------------------------------------------
    // Worker.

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
        const std::string body {builder.finish()};
        builder.wipe();
        if (!sendFrame(mSocketFd, body, sConnectTimeoutMs, error)) {
            closeSubscription();
            return false;
        }

        std::string replyBody;
        const FrameResult result {
            readFrame(mSocketFd, mReceiveBuffer, replyBody, sHandshakeTimeoutMs, error)};
        if (result != FrameResult::frame) {
            closeSubscription();
            if (result == FrameResult::idle && error.empty())
                error = "the session daemon did not answer the subscription";
            return false;
        }
        WifiSnapshot snapshot;
        if (!parseSubscribeReply(replyBody, requestId, snapshot, error)) {
            closeSubscription();
            return false;
        }
        mSubscribed = true;
        publishDaemonSnapshot(std::move(snapshot));
        return true;
    }

    bool parseSubscribeReply(const std::string& body,
                             const std::string& requestId,
                             WifiSnapshot& snapshot,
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
            std::string message;
            const auto member {document.FindMember("error")};
            if (member != document.MemberEnd() && member->value.IsString())
                message = member->value.GetString();
            if (message.empty())
                message = "the session daemon refused the Wi-Fi subscription";
            error = message;
            return false;
        }
        const auto result {document.FindMember("result")};
        if (result == document.MemberEnd() || !result->value.IsObject()) {
            error = "the session daemon returned no subscription result";
            return false;
        }
        const auto snapshots {result->value.FindMember("snapshots")};
        if (snapshots == result->value.MemberEnd() || !snapshots->value.IsObject()) {
            error = "the session daemon returned no Wi-Fi snapshot";
            return false;
        }
        const auto wifi {snapshots->value.FindMember(sWifiTopic)};
        if (wifi == snapshots->value.MemberEnd()) {
            error = "the session daemon did not include the Wi-Fi snapshot";
            return false;
        }
        return parseSnapshot(wifi->value, snapshot, error);
    }

    bool handleEvent(const std::string& body, std::string& error)
    {
        rapidjson::Document document;
        if (!parseJson(body, document, error) || !checkEnvelope(document, sEventSchema, error))
            return false;
        std::string topic;
        if (!getString(document, "topic", topic, error))
            return false;
        if (topic != sWifiTopic) {
            error = "the session daemon pushed an unknown topic";
            return false;
        }
        const auto snapshot {document.FindMember("snapshot")};
        if (snapshot == document.MemberEnd()) {
            error = "the session daemon pushed an event without a snapshot";
            return false;
        }
        WifiSnapshot parsed;
        if (!parseSnapshot(snapshot->value, parsed, error))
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
        for (Command& command : commands)
            sendCommand(command);
    }

    void sendCommand(Command& command)
    {
        std::string error;
        const int fd {connectSocket(mCredentials.socketPath, sConnectTimeoutMs, error)};
        if (fd < 0) {
            LOG(LogWarning) << "Wi-Fi: " << error;
            return;
        }
        std::string requestId {randomRequestId()};
        RequestBuilder builder {sActionName(command.type), requestId, mCredentials};
        switch (command.type) {
            case Type::setPowered:
                builder.powered(command.state);
                break;
            case Type::startScan:
            case Type::disconnect:
                builder.empty();
                break;
            case Type::connect:
            case Type::forget:
                builder.ssid(command.ssid);
                break;
            case Type::connectWithPassword:
                builder.ssidAndPassphrase(command.ssid, command.passphrase);
                break;
        }
        // The serialized request carries a copy of the passphrase next to the command buffer;
        // both are wiped after the attempt, on every path.
        std::string body {builder.finish()};
        builder.wipe();
        const bool sent {sendFrame(fd, body, sConnectTimeoutMs, error)};
        WifiSecret::wipe(body.data(), body.size());
        if (!sent) {
            LOG(LogWarning) << "Wi-Fi: " << error;
        }
        else {
            std::string buffer;
            std::string reply;
            const FrameResult result {readFrame(fd, buffer, reply, sCommandTimeoutMs, error)};
            if (result != FrameResult::frame)
                LOG(LogWarning) << "Wi-Fi: " << error;
            else
                reportRefusal(reply);
        }
        command.passphrase.clear();
        ::close(fd);
    }

    void reportRefusal(const std::string& body)
    {
        rapidjson::Document document;
        std::string error;
        if (!parseJson(body, document, error))
            return;
        std::string status;
        if (!getString(document, "status", status, error) || status == "ok")
            return;
        std::string message;
        const auto member {document.FindMember("error")};
        if (member != document.MemberEnd() && member->value.IsString())
            message = member->value.GetString();
        LOG(LogWarning) << "Wi-Fi: the session daemon refused a command: " << message;
    }

    static const char* sActionName(const Type type)
    {
        switch (type) {
            case Type::setPowered:
                return "wifi-set-powered";
            case Type::startScan:
                return "wifi-start-scan";
            case Type::connect:
                return "wifi-connect";
            case Type::connectWithPassword:
                return "wifi-connect-with-password";
            case Type::disconnect:
                return "wifi-disconnect";
            case Type::forget:
                return "wifi-forget";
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
    std::shared_ptr<const WifiSnapshot> mSnapshot;
    std::atomic<std::uint64_t> mSequence {0};

    // Only the worker thread touches the publication bookkeeping.
    bool mPublishedAvailable {true};
    bool mPublishedConnected {false};
    std::string mPublishedActiveSsid;
    std::string mLastPublishedError;

    std::mutex mCommandMutex;
    std::deque<Command> mCommands;
};

std::unique_ptr<WifiManager> createNitropiedWifiManager()
{
    const DaemonRpcSession::Credentials& credentials {DaemonRpcSession::capture()};
    if (credentials.socketPath.empty())
        return nullptr;
    return std::make_unique<NitropiedWifiManager>(credentials);
}

#endif // WIFI_MANAGER_NITROPIED || WIFI_MANAGER_WPASUPPLICANT
