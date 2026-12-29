//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  HttpReqTests.cpp
//
//  Test cases for the request registration and teardown of HttpReq while the poll thread runs.
//  The requests go to a server on the loopback interface, so no external network is used.
//

#include "TestHarness.h"

#include "HttpReq.h"
#include "Log.h"

#if !defined(_WIN64)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN64)

namespace
{
    constexpr const char* kStrayError {"Cannot find easy handle!"};
    constexpr const char* kRemoveError {"Error removing curl easy handle"};

#if defined(MSG_NOSIGNAL)
    constexpr int kSendFlags {MSG_NOSIGNAL};
#else
    constexpr int kSendFlags {0};
#endif

    // Answers every request on the loopback interface with a fixed body. The responses can be
    // held back until the test releases them, which keeps the requests in flight.
    class LoopbackServer
    {
    public:
        explicit LoopbackServer(std::size_t bodySize)
            : mBody(bodySize, 'x')
        {
            mListener = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in address {};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            const int reuse {1};
            setsockopt(mListener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            if (bind(mListener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
                listen(mListener, 256) != 0) {
                close(mListener);
                mListener = -1;
                return;
            }
            socklen_t length {sizeof(address)};
            getsockname(mListener, reinterpret_cast<sockaddr*>(&address), &length);
            mPort = ntohs(address.sin_port);
            mThread = std::thread {&LoopbackServer::serve, this};
        }

        ~LoopbackServer()
        {
            mStop = true;
            if (mThread.joinable())
                mThread.join();
            if (mListener >= 0)
                close(mListener);
        }

        bool listening() const { return mListener >= 0; }
        std::string url() const { return "http://127.0.0.1:" + std::to_string(mPort) + "/"; }
        const std::string& body() const { return mBody; }

        // The number of requests that were read completely.
        std::size_t requestsRead() const { return mRequestsRead; }
        // The number of connections that were answered or found closed.
        std::size_t finished() const { return mFinished; }

        void hold(bool held) { mHeld = held; }

    private:
        struct Client {
            int fd {-1};
            std::string received;
            bool requestRead {false};
        };

        void serve()
        {
            std::vector<Client> clients;
            while (!mStop) {
                std::vector<pollfd> fds {{mListener, POLLIN, 0}};
                for (const Client& client : clients) {
                    const short events {client.requestRead ? short {0} : short {POLLIN}};
                    fds.push_back({client.fd, events, 0});
                }
                poll(fds.data(), fds.size(), 5);

                if (fds[0].revents & POLLIN) {
                    const int fd {accept(mListener, nullptr, nullptr)};
                    if (fd >= 0)
                        clients.push_back({fd, "", false});
                }

                for (std::size_t i {0}; i < clients.size(); ++i)
                    readRequest(clients[i]);
                for (auto it {clients.begin()}; it != clients.end();) {
                    if (it->requestRead && !mHeld) {
                        respond(*it);
                        it = clients.erase(it);
                    }
                    else {
                        ++it;
                    }
                }
            }
            for (const Client& client : clients)
                close(client.fd);
        }

        void readRequest(Client& client)
        {
            if (client.requestRead)
                return;
            char buffer[1024];
            const ssize_t count {recv(client.fd, buffer, sizeof(buffer), MSG_DONTWAIT)};
            if (count > 0)
                client.received.append(buffer, static_cast<std::size_t>(count));
            if (client.received.find("\r\n\r\n") != std::string::npos) {
                client.requestRead = true;
                ++mRequestsRead;
            }
        }

        void respond(Client& client)
        {
            std::string response {"HTTP/1.1 200 OK\r\nContent-Length: " +
                                  std::to_string(mBody.size()) + "\r\nConnection: close\r\n\r\n"};
            response.append(mBody);
            std::size_t sent {0};
            while (sent < response.size()) {
                const ssize_t count {
                    send(client.fd, response.data() + sent, response.size() - sent, kSendFlags)};
                if (count <= 0)
                    break;
                sent += static_cast<std::size_t>(count);
            }
            close(client.fd);
            ++mFinished;
        }

        int mListener {-1};
        unsigned short mPort {0};
        std::string mBody;
        std::thread mThread;
        std::atomic<bool> mStop {false};
        std::atomic<bool> mHeld {false};
        std::atomic<std::size_t> mRequestsRead {0};
        std::atomic<std::size_t> mFinished {0};
    };

    // Collects what the poll thread logs. The poll thread is joined before the output is read.
    class LogCapture
    {
    public:
        LogCapture() { mPrevious = std::cerr.rdbuf(mOutput.rdbuf()); }
        ~LogCapture() { finish(); }

        std::string finish()
        {
            if (mPrevious != nullptr) {
                HttpReq::cleanupCurlMulti();
                std::cerr.rdbuf(mPrevious);
                mPrevious = nullptr;
            }
            return mOutput.str();
        }

    private:
        std::ostringstream mOutput;
        std::streambuf* mPrevious {nullptr};
    };

    template <typename Condition> bool waitUntil(std::chrono::seconds limit, Condition condition)
    {
        const auto deadline {std::chrono::steady_clock::now() + limit};
        while (!condition()) {
            if (std::chrono::steady_clock::now() >= deadline)
                return false;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        return true;
    }

    bool allFinished(const std::vector<std::unique_ptr<HttpReq>>& requests)
    {
        for (const auto& request : requests) {
            if (request->status() == HttpReq::REQ_IN_PROGRESS)
                return false;
        }
        return true;
    }

    // Keeps every core busy, so the thread that creates the requests is preempted at random
    // points while the poll thread is working.
    class BusyThreads
    {
    public:
        BusyThreads()
        {
            const unsigned int count {std::max(2U, std::thread::hardware_concurrency())};
            for (unsigned int i {0}; i < count; ++i) {
                mThreads.emplace_back([this]() {
                    while (!mStop)
                        std::this_thread::yield();
                });
            }
        }

        ~BusyThreads()
        {
            mStop = true;
            for (std::thread& thread : mThreads)
                thread.join();
        }

    private:
        std::atomic<bool> mStop {false};
        std::vector<std::thread> mThreads;
    };

} // namespace

TEST_CASE(HttpReqRapidRequestsAllCompleteWithoutStrayErrors)
{
    LoopbackServer server {64};
    EXPECT(server.listening());
    if (!server.listening())
        return;

    LogCapture capture;
    constexpr int kRounds {60};
    constexpr int kRequests {25};
    std::size_t completed {0};
    std::size_t total {0};
    {
        BusyThreads busy;
        for (int round {0}; round < kRounds; ++round) {
            std::vector<std::unique_ptr<HttpReq>> requests;
            for (int i {0}; i < kRequests; ++i)
                requests.push_back(std::make_unique<HttpReq>(server.url(), false));
            total += requests.size();

            if (!waitUntil(std::chrono::seconds(20), [&]() { return allFinished(requests); }))
                break;
            for (const auto& request : requests) {
                if (request->status() == HttpReq::REQ_SUCCESS &&
                    request->getContent() == server.body())
                    ++completed;
            }
        }
    }
    const std::string output {capture.finish()};

    EXPECT(total == static_cast<std::size_t>(kRounds) * kRequests);
    EXPECT(completed == total);
    EXPECT(output.find(kStrayError) == std::string::npos);
    EXPECT(output.find(kRemoveError) == std::string::npos);
}

TEST_CASE(HttpReqDestroyedMidFlightLeavesNoStrayErrors)
{
    LoopbackServer server {40000};
    EXPECT(server.listening());
    if (!server.listening())
        return;

    LogCapture capture;
    constexpr int kRounds {40};
    constexpr int kRequests {40};
    bool inFlight {true};
    {
        BusyThreads busy;
        for (int round {0}; round < kRounds && inFlight; ++round) {
            server.hold(true);
            std::vector<std::unique_ptr<HttpReq>> requests;
            const std::size_t readBefore {server.requestsRead()};
            const std::size_t finishedBefore {server.finished()};
            for (int i {0}; i < kRequests; ++i)
                requests.push_back(std::make_unique<HttpReq>(server.url(), false));

            // Every request is in flight once the server has read it. Releasing the responses
            // and destroying the requests then race, which is what a cancelled request does.
            inFlight = waitUntil(std::chrono::seconds(20), [&]() {
                return server.requestsRead() - readBefore == static_cast<std::size_t>(kRequests);
            });
            server.hold(false);
            while (!requests.empty())
                requests.pop_back();

            inFlight = inFlight && waitUntil(std::chrono::seconds(20), [&]() {
                           return server.finished() - finishedBefore ==
                                  static_cast<std::size_t>(kRequests);
                       });
        }
    }
    const std::string output {capture.finish()};

    EXPECT(inFlight);
    EXPECT(output.find(kStrayError) == std::string::npos);
    EXPECT(output.find(kRemoveError) == std::string::npos);
}

TEST_CASE(HttpReqFailedTransfersAreReportedOnce)
{
    // A port that nothing listens on, so the connection is refused.
    unsigned short closedPort {0};
    {
        LoopbackServer probe {0};
        EXPECT(probe.listening());
        const std::string url {probe.url()};
        closedPort = static_cast<unsigned short>(std::stoi(url.substr(url.rfind(':') + 1)));
    }

    LogCapture capture;
    std::vector<std::unique_ptr<HttpReq>> requests;
    for (int i {0}; i < 20; ++i) {
        requests.push_back(std::make_unique<HttpReq>(
            "http://127.0.0.1:" + std::to_string(closedPort) + "/", false));
    }
    requests.push_back(std::make_unique<HttpReq>("nosuchprotocol://127.0.0.1/", false));

    EXPECT(waitUntil(std::chrono::seconds(20), [&]() { return allFinished(requests); }));
    for (const auto& request : requests) {
        EXPECT(request->status() == HttpReq::REQ_IO_ERROR);
        EXPECT(!request->getErrorMsg().empty());
    }
    requests.clear();
    const std::string output {capture.finish()};

    EXPECT(output.find(kStrayError) == std::string::npos);
    EXPECT(output.find(kRemoveError) == std::string::npos);
}

#endif // !defined(_WIN64)
