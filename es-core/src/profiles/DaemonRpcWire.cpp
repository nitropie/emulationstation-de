//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DaemonRpcWire.cpp
//
//  Framed JSON transport and JSON field helpers shared by the nitropied thin-client backends.
//

#include "profiles/DaemonRpcWire.h"

#include "rapidjson/error/en.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <random>

namespace
{
    int sendFlags()
    {
#if defined(MSG_NOSIGNAL)
        return MSG_NOSIGNAL;
#else
        return 0;
#endif
    }
} // namespace

namespace DaemonRpcWire
{
    bool sendAll(const int fd, const std::string& frame, const int timeoutMs, std::string& error)
    {
        const auto deadline {std::chrono::steady_clock::now() +
                             std::chrono::milliseconds {timeoutMs}};
        std::size_t sent {0};
        while (sent < frame.size()) {
            const ssize_t written {
                ::send(fd, frame.data() + sent, frame.size() - sent, sendFlags())};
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

    std::string frame(const std::string& body)
    {
        const std::uint32_t length {static_cast<std::uint32_t>(body.size())};
        std::string bytes;
        bytes.reserve(4 + body.size());
        for (int shift {24}; shift >= 0; shift -= 8)
            bytes.push_back(static_cast<char>((length >> shift) & 0xffU));
        bytes += body;
        return bytes;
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
                const std::uint32_t length {
                    (static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[0])) << 24) |
                    (static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[1])) << 16) |
                    (static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[2])) << 8) |
                    static_cast<std::uint32_t>(static_cast<unsigned char>(buffer[3]))};
                if (length == 0 || length > MaxFrameBytes) {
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

    bool sendFrame(const int fd, const std::string& body, const int timeoutMs, std::string& error)
    {
        return sendAll(fd, frame(body), timeoutMs, error);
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

    bool parseJson(const std::string& body, rapidjson::Document& document, std::string& error)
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

    bool checkEnvelope(const rapidjson::Value& document, const char* schema, std::string& error)
    {
        std::string actualSchema;
        std::uint64_t version {0};
        if (!getString(document, "schema", actualSchema, "the session daemon frame", error) ||
            !getUnsigned(document, "version", version, "the session daemon frame", error))
            return false;
        if (actualSchema != schema) {
            error = "the session daemon sent an unexpected frame schema " + actualSchema;
            return false;
        }
        if (version != static_cast<std::uint64_t>(Version)) {
            error = "the session daemon sent an unexpected frame version";
            return false;
        }
        return true;
    }

    bool getString(const rapidjson::Value& object,
                   const char* name,
                   std::string& value,
                   const char* subject,
                   std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsString()) {
            error = std::string {subject} + " is missing the " + name + " string";
            return false;
        }
        value = member->value.GetString();
        return true;
    }

    bool getBool(const rapidjson::Value& object,
                 const char* name,
                 bool& value,
                 const char* subject,
                 std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsBool()) {
            error = std::string {subject} + " is missing the " + name + " boolean";
            return false;
        }
        value = member->value.GetBool();
        return true;
    }

    bool getUnsigned(const rapidjson::Value& object,
                     const char* name,
                     std::uint64_t& value,
                     const char* subject,
                     std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() ||
            !(member->value.IsUint64() ||
              (member->value.IsInt64() && member->value.GetInt64() >= 0))) {
            error = std::string {subject} + " is missing the " + name + " number";
            return false;
        }
        value = member->value.IsUint64() ? member->value.GetUint64() :
                                           static_cast<std::uint64_t>(member->value.GetInt64());
        return true;
    }

    bool getSigned(const rapidjson::Value& object,
                   const char* name,
                   std::int64_t& value,
                   const char* subject,
                   std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() ||
            !(member->value.IsInt64() || member->value.IsUint64())) {
            error = std::string {subject} + " is missing the " + name + " number";
            return false;
        }
        value = member->value.IsInt64() ? member->value.GetInt64() :
                                          static_cast<std::int64_t>(member->value.GetUint64());
        return true;
    }

    bool getStrings(const rapidjson::Value& object,
                    const char* name,
                    std::vector<std::string>& values,
                    const char* subject,
                    std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsArray()) {
            error = std::string {subject} + " is missing the " + name + " array";
            return false;
        }
        values.clear();
        for (const rapidjson::Value& entry : member->value.GetArray()) {
            if (!entry.IsString()) {
                error = std::string {subject} + " has a non-string " + name + " entry";
                return false;
            }
            values.emplace_back(entry.GetString());
        }
        return true;
    }
} // namespace DaemonRpcWire
