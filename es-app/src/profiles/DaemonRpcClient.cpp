//  SPDX-License-Identifier: MIT

#include "profiles/DaemonRpcClient.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>

namespace DaemonRpcClient
{
    bool send(const std::string& socketPath,
              const std::string& body,
              std::string& reply,
              std::string& error)
    {
        if (socketPath.empty()) {
            error = "the session daemon socket is not set";
            return false;
        }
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
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);

        const int flags {::fcntl(fd, F_GETFL, 0)};
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int status {::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address))};
        if (status != 0 && errno != EINPROGRESS) {
            error = "cannot connect to the session daemon";
            return false;
        }
        if (status != 0) {
            pollfd descriptor {fd, POLLOUT, 0};
            if (::poll(&descriptor, 1, 3000) <= 0) {
                error = "the session daemon did not answer within 3 seconds";
                return false;
            }
            int socketError {0};
            socklen_t length {sizeof(socketError)};
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socketError, &length) != 0 ||
                socketError != 0) {
                error = "cannot connect to the session daemon";
                return false;
            }
        }
        ::fcntl(fd, F_SETFL, flags);
        const timeval timeout {3, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

        const std::uint32_t length {static_cast<std::uint32_t>(body.size())};
        std::string frame;
        frame.reserve(4 + body.size());
        for (int shift {24}; shift >= 0; shift -= 8)
            frame.push_back(static_cast<char>((length >> shift) & 0xffU));
        frame += body;

        std::size_t sent {0};
        while (sent < frame.size()) {
            const ssize_t written {
                ::send(fd, frame.data() + sent, frame.size() - sent, MSG_NOSIGNAL)};
            if (written < 0) {
                if (errno == EINTR)
                    continue;
                error = (errno == EAGAIN || errno == EWOULDBLOCK) ?
                            "the session daemon did not answer within 3 seconds" :
                            "cannot send the session request";
                return false;
            }
            sent += static_cast<std::size_t>(written);
        }

        const auto receive = [&](char* into, const std::size_t count) {
            std::size_t got {0};
            while (got < count) {
                const ssize_t read {::recv(fd, into + got, count - got, 0)};
                if (read == 0) {
                    error = "the session daemon closed the connection";
                    return false;
                }
                if (read < 0) {
                    if (errno == EINTR)
                        continue;
                    error = (errno == EAGAIN || errno == EWOULDBLOCK) ?
                                "the session daemon did not answer within 3 seconds" :
                                "cannot read the session reply";
                    return false;
                }
                got += static_cast<std::size_t>(read);
            }
            return true;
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
