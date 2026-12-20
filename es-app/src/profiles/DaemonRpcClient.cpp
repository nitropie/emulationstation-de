//  SPDX-License-Identifier: MIT

#include "profiles/DaemonRpcClient.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>

namespace
{
    std::string timeoutError(const std::chrono::milliseconds timeout)
    {
        std::string message {"the session daemon did not answer within "};
        if (timeout.count() >= 1000 && timeout.count() % 1000 == 0)
            message += std::to_string(timeout.count() / 1000) + " seconds";
        else
            message += std::to_string(timeout.count()) + " ms";
        return message;
    }

    bool budget_ok(const std::chrono::steady_clock::time_point deadline,
                   const std::chrono::milliseconds timeout,
                   std::string& error)
    {
        if (std::chrono::steady_clock::now() >= deadline) {
            error = timeoutError(timeout);
            return false;
        }
        return true;
    }

    bool wait_ready(const int fd,
                    const short events,
                    const std::chrono::steady_clock::time_point deadline,
                    const std::chrono::milliseconds timeout,
                    std::string& error)
    {
        for (;;) {
            if (!budget_ok(deadline, timeout, error))
                return false;
            const auto remaining {std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now())};
            if (remaining.count() <= 0) {
                error = timeoutError(timeout);
                return false;
            }
            pollfd descriptor {fd, events, 0};
            const int pollTimeout {static_cast<int>(
                remaining.count() > 2147483647LL ? 2147483647LL : remaining.count())};
            const int ready {::poll(&descriptor, 1, pollTimeout)};
            if (ready < 0) {
                if (errno == EINTR)
                    continue;
                error = "cannot wait for the session daemon";
                return false;
            }
            if (ready == 0) {
                error = timeoutError(timeout);
                return false;
            }
            return true;
        }
    }
} // namespace

namespace DaemonRpcClient
{
    bool send(const std::string& socketPath,
              const std::string& body,
              std::string& reply,
              std::string& error,
              const std::chrono::milliseconds timeout)
    {
        if (socketPath.empty()) {
            error = "the session daemon socket is not set";
            return false;
        }
        const auto deadline {std::chrono::steady_clock::now() + timeout};
        sockaddr_un address {};
        address.sun_family = AF_UNIX;
#if defined(__APPLE__)
        address.sun_len = static_cast<unsigned char>(sizeof(address));
#endif
        if (socketPath.size() >= sizeof(address.sun_path)) {
            error = "the session daemon socket path is too long";
            return false;
        }
        std::memcpy(address.sun_path, socketPath.c_str(), socketPath.size() + 1);

        const int fd {::socket(AF_UNIX, SOCK_STREAM, 0)};
        if (fd < 0) {
            error = "cannot create the session client socket";
            return false;
        }
        struct CloseFd {
            int fd;
            ~CloseFd() { ::close(fd); }
        } guard {fd};
        if (::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
            error = "cannot prepare the session client socket";
            return false;
        }

        const int flags {::fcntl(fd, F_GETFL, 0)};
        if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
            error = "cannot prepare the session client socket";
            return false;
        }
        const int status {
            ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address))};
        if (status != 0 && errno != EINPROGRESS && errno != EINTR) {
            error = "cannot connect to the session daemon";
            return false;
        }
        if (status != 0) {
            if (!wait_ready(fd, POLLOUT, deadline, timeout, error))
                return false;
            int socketError {0};
            socklen_t length {sizeof(socketError)};
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socketError, &length) != 0 ||
                socketError != 0) {
                error = "cannot connect to the session daemon";
                return false;
            }
        }
        if (!budget_ok(deadline, timeout, error))
            return false;

        const std::uint32_t length {static_cast<std::uint32_t>(body.size())};
        std::string frame;
        frame.reserve(4 + body.size());
        for (int shift {24}; shift >= 0; shift -= 8)
            frame.push_back(static_cast<char>((length >> shift) & 0xffU));
        frame += body;

        std::size_t sent {0};
        while (sent < frame.size()) {
            if (!budget_ok(deadline, timeout, error))
                return false;
            const ssize_t written {
                ::send(fd, frame.data() + sent, frame.size() - sent, MSG_NOSIGNAL)};
            if (written > 0) {
                sent += static_cast<std::size_t>(written);
                continue;
            }
            if (written < 0 && errno == EINTR)
                continue;
            if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                if (!wait_ready(fd, POLLOUT, deadline, timeout, error))
                    return false;
                continue;
            }
            error = "cannot send the session request";
            return false;
        }
        if (!budget_ok(deadline, timeout, error))
            return false;

        const auto receive = [&](char* into, const std::size_t count) {
            std::size_t got {0};
            while (got < count) {
                if (!budget_ok(deadline, timeout, error))
                    return false;
                const ssize_t read {::recv(fd, into + got, count - got, 0)};
                if (read > 0) {
                    got += static_cast<std::size_t>(read);
                    continue;
                }
                if (read == 0) {
                    error = "the session daemon closed the connection";
                    return false;
                }
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    if (!wait_ready(fd, POLLIN, deadline, timeout, error))
                        return false;
                    continue;
                }
                error = "cannot read the session reply";
                return false;
            }
            return budget_ok(deadline, timeout, error);
        };

        unsigned char header[4] {};
        if (!receive(reinterpret_cast<char*>(header), sizeof(header)))
            return false;
        const std::uint32_t replyLength {(static_cast<std::uint32_t>(header[0]) << 24) |
                                         (static_cast<std::uint32_t>(header[1]) << 16) |
                                         (static_cast<std::uint32_t>(header[2]) << 8) |
                                         static_cast<std::uint32_t>(header[3])};
        if (replyLength == 0 || replyLength > 1024U * 1024U) {
            error = "the session daemon returned an invalid reply";
            return false;
        }
        reply.resize(replyLength);
        return receive(reply.data(), reply.size());
    }
} // namespace DaemonRpcClient
