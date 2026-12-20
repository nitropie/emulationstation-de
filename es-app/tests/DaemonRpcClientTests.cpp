//  SPDX-License-Identifier: MIT

#include "TestHarness.h"

#include "profiles/DaemonRpcClient.h"

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using namespace std::chrono_literals;

    constexpr auto sTestBudget {200ms};
    constexpr const char* sTestBudgetText {"within 200 ms"};

    bool send_all(const int fd, const void* data, const std::size_t size)
    {
        const char* bytes {static_cast<const char*>(data)};
        std::size_t sent {0};
        while (sent < size) {
            const ssize_t written {::send(fd, bytes + sent, size - sent, MSG_NOSIGNAL)};
            if (written <= 0)
                return false;
            sent += static_cast<std::size_t>(written);
        }
        return true;
    }

    bool read_all(const int fd, void* data, const std::size_t size)
    {
        char* bytes {static_cast<char*>(data)};
        std::size_t got {0};
        while (got < size) {
            const ssize_t count {::recv(fd, bytes + got, size - got, 0)};
            if (count <= 0)
                return false;
            got += static_cast<std::size_t>(count);
        }
        return true;
    }

    bool read_request(const int fd)
    {
        unsigned char header[4] {};
        if (!read_all(fd, header, sizeof(header)))
            return false;
        const std::uint32_t length {(static_cast<std::uint32_t>(header[0]) << 24) |
                                    (static_cast<std::uint32_t>(header[1]) << 16) |
                                    (static_cast<std::uint32_t>(header[2]) << 8) |
                                    static_cast<std::uint32_t>(header[3])};
        if (length == 0 || length > 1024U * 1024U)
            return false;
        std::string body(length, '\0');
        return read_all(fd, body.data(), body.size());
    }

    std::string frame(const std::string& body)
    {
        std::string bytes;
        const std::uint32_t length {static_cast<std::uint32_t>(body.size())};
        for (int shift {24}; shift >= 0; shift -= 8)
            bytes.push_back(static_cast<char>((length >> shift) & 0xffU));
        bytes += body;
        return bytes;
    }

    bool write_frame(const int fd, const std::string& body)
    {
        const std::string bytes {frame(body)};
        return send_all(fd, bytes.data(), bytes.size());
    }

    void trickle(const int fd, const std::string& bytes, const std::chrono::milliseconds delay)
    {
        for (const char byte : bytes) {
            if (!send_all(fd, &byte, 1))
                return;
            std::this_thread::sleep_for(delay);
        }
    }

    class SocketServer
    {
    public:
        explicit SocketServer(std::function<void(int)> handler)
        {
            mRoot = fs::path {"/tmp"} /
                    ("esde-rpc-" + std::to_string(::getpid()) + "-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(mRoot);
            mPath = (mRoot / "socket").string();
            mListen = ::socket(AF_UNIX, SOCK_STREAM, 0);
            sockaddr_un address {};
            address.sun_family = AF_UNIX;
#if defined(__APPLE__)
            address.sun_len = static_cast<unsigned char>(sizeof(address));
#endif
            std::memcpy(address.sun_path, mPath.c_str(), mPath.size() + 1);
            EXPECT(::bind(mListen, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) ==
                   0);
            EXPECT(::listen(mListen, 1) == 0);
            mThread = std::thread([this, handler = std::move(handler)] {
                const int connection {::accept(mListen, nullptr, nullptr)};
                if (connection >= 0) {
                    handler(connection);
                    ::close(connection);
                }
            });
        }

        ~SocketServer()
        {
            ::close(mListen);
            if (mThread.joinable())
                mThread.join();
            fs::remove_all(mRoot);
        }

        SocketServer(const SocketServer&) = delete;
        SocketServer& operator=(const SocketServer&) = delete;

        const std::string& path() const { return mPath; }

    private:
        fs::path mRoot;
        std::string mPath;
        int mListen {-1};
        std::thread mThread;
    };

    class CountingServer
    {
    public:
        CountingServer()
        {
            mRoot = fs::path {"/tmp"} /
                    ("esde-rpc-count-" + std::to_string(::getpid()) + "-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            fs::create_directories(mRoot);
            mPath = (mRoot / "socket").string();
            mListen = ::socket(AF_UNIX, SOCK_STREAM, 0);
            sockaddr_un address {};
            address.sun_family = AF_UNIX;
#if defined(__APPLE__)
            address.sun_len = static_cast<unsigned char>(sizeof(address));
#endif
            std::memcpy(address.sun_path, mPath.c_str(), mPath.size() + 1);
            EXPECT(::bind(mListen, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) ==
                   0);
            EXPECT(::listen(mListen, 8) == 0);
            mThread = std::thread([this] { acceptLoop(); });
        }

        ~CountingServer()
        {
            mStop.store(true);
            ::shutdown(mListen, SHUT_RDWR);
            ::close(mListen);
            if (mThread.joinable())
                mThread.join();
            std::vector<std::thread> handlers;
            {
                std::lock_guard<std::mutex> lock {mMutex};
                handlers.swap(mHandlers);
            }
            for (std::thread& handler : handlers) {
                if (handler.joinable())
                    handler.join();
            }
            fs::remove_all(mRoot);
        }

        CountingServer(const CountingServer&) = delete;
        CountingServer& operator=(const CountingServer&) = delete;

        const std::string& path() const { return mPath; }
        int connectionCount() const { return mCount.load(); }

    private:
        void acceptLoop()
        {
            while (!mStop.load()) {
                pollfd descriptor {mListen, POLLIN, 0};
                const int ready {::poll(&descriptor, 1, 5)};
                if (ready < 0 && errno == EINTR)
                    continue;
                if (ready <= 0)
                    continue;
                const int connection {::accept(mListen, nullptr, nullptr)};
                if (connection < 0)
                    continue;
                mCount.fetch_add(1);
                std::lock_guard<std::mutex> lock {mMutex};
                mHandlers.emplace_back([this, connection] {
                    while (!mStop.load())
                        std::this_thread::sleep_for(5ms);
                    ::close(connection);
                });
            }
        }

        fs::path mRoot;
        std::string mPath;
        int mListen {-1};
        std::atomic<bool> mStop {false};
        std::atomic<int> mCount {0};
        std::mutex mMutex;
        std::vector<std::thread> mHandlers;
        std::thread mThread;
    };

    std::chrono::milliseconds elapsed(const std::chrono::steady_clock::time_point started)
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started);
    }
} // namespace

TEST_CASE(daemonRpcClientSucceedsWithinTheBudget)
{
    SocketServer server {[](const int fd) {
        read_request(fd);
        std::this_thread::sleep_for(30ms);
        write_frame(fd, R"({"status":"ok"})");
    }};
    const auto started {std::chrono::steady_clock::now()};
    std::string reply;
    std::string error;
    EXPECT(DaemonRpcClient::send(server.path(), "{\"request\":true}", reply, error, sTestBudget));
    EXPECT(error.empty());
    EXPECT(reply == R"({"status":"ok"})");
    EXPECT(elapsed(started) < 600ms);
}

TEST_CASE(daemonRpcClientFailsAStalledPeerWithinTheBudget)
{
    SocketServer server {[](const int) { std::this_thread::sleep_for(300ms); }};
    const auto started {std::chrono::steady_clock::now()};
    std::string reply;
    std::string error;
    EXPECT(!DaemonRpcClient::send(server.path(), "{}", reply, error, sTestBudget));
    EXPECT(error.find(sTestBudgetText) != std::string::npos);
    EXPECT(elapsed(started) >= 150ms);
    EXPECT(elapsed(started) < 1200ms);
}

TEST_CASE(daemonRpcClientSharesTheBudgetAcrossATrickledHeader)
{
    SocketServer server {[](const int fd) {
        read_request(fd);
        const std::string body {"ok!"};
        const std::string bytes {frame(body)};
        trickle(fd, bytes.substr(0, 4), 25ms);
        trickle(fd, bytes.substr(4), 60ms);
    }};
    const auto started {std::chrono::steady_clock::now()};
    std::string reply;
    std::string error;
    EXPECT(!DaemonRpcClient::send(server.path(), "{}", reply, error, sTestBudget));
    EXPECT(error.find(sTestBudgetText) != std::string::npos);
    EXPECT(elapsed(started) >= 150ms);
    EXPECT(elapsed(started) < 1200ms);
}

TEST_CASE(daemonRpcClientFailsContinuedProgressPastTheBudget)
{
    SocketServer server {[](const int fd) {
        read_request(fd);
        const std::string body {"okay!"};
        const std::string bytes {frame(body)};
        trickle(fd, bytes.substr(0, 4), 25ms);
        trickle(fd, bytes.substr(4), 60ms);
    }};
    const auto started {std::chrono::steady_clock::now()};
    std::string reply;
    std::string error;
    EXPECT(!DaemonRpcClient::send(server.path(), "{}", reply, error, sTestBudget));
    EXPECT(error.find(sTestBudgetText) != std::string::npos);
    EXPECT(elapsed(started) >= 150ms);
    EXPECT(elapsed(started) < 1200ms);
}

TEST_CASE(daemonRpcClientSharesTheBudgetAcrossATrickledBody)
{
    SocketServer server {[](const int fd) {
        read_request(fd);
        const std::string body {"1234567890"};
        const std::string bytes {frame(body)};
        trickle(fd, bytes.substr(0, 4), 15ms);
        trickle(fd, bytes.substr(4), 30ms);
    }};
    const auto started {std::chrono::steady_clock::now()};
    std::string reply;
    std::string error;
    EXPECT(!DaemonRpcClient::send(server.path(), "{}", reply, error, sTestBudget));
    EXPECT(error.find(sTestBudgetText) != std::string::npos);
    EXPECT(elapsed(started) >= 150ms);
    EXPECT(elapsed(started) < 1200ms);
}

TEST_CASE(daemonRpcClientBudgetsAStalledSend)
{
    SocketServer server {[](const int) { std::this_thread::sleep_for(300ms); }};
    const std::string body(32U * 1024U * 1024U, 'x');
    const auto started {std::chrono::steady_clock::now()};
    std::string reply;
    std::string error;
    EXPECT(!DaemonRpcClient::send(server.path(), body, reply, error, sTestBudget));
    EXPECT(error.find(sTestBudgetText) != std::string::npos);
    EXPECT(elapsed(started) >= 150ms);
    EXPECT(elapsed(started) < 1200ms);
}

TEST_CASE(daemonRpcClientDoesNotRetryAStalledSend)
{
    CountingServer server;
    const std::string body(32U * 1024U * 1024U, 'x');
    const auto started {std::chrono::steady_clock::now()};
    std::string reply;
    std::string error;
    EXPECT(!DaemonRpcClient::send(server.path(), body, reply, error, sTestBudget));
    EXPECT(error.find(sTestBudgetText) != std::string::npos);
    EXPECT(elapsed(started) >= 150ms);
    EXPECT(elapsed(started) < 1200ms);
    std::this_thread::sleep_for(100ms);
    EXPECT(server.connectionCount() == 1);
}
