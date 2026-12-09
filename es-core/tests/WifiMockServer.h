//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiMockServer.h
//
//  A nitropied.sock server for the Wi-Fi manager tests. It speaks the real line protocol:
//  length-prefixed nitropie.rpc-request frames, a subscribe reply carrying a snapshot, pushed
//  nitropie.rpc-event frames, and one-shot command replies. The manager under test connects with
//  the production code; nothing here is mocked above the socket.
//

#ifndef ES_CORE_TESTS_WIFI_MOCK_SERVER_H
#define ES_CORE_TESTS_WIFI_MOCK_SERVER_H

#if defined(WIFI_MANAGER_NITROPIED) || defined(WIFI_MANAGER_WPASUPPLICANT)

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class WifiMockServer
{
public:
    struct Request {
        std::string action;
        std::string sourceProfileId;
        std::string sessionNonce;
        std::string ssid;
        std::string passphrase;
        bool powered {false};
        bool hasPowered {false};
        std::vector<std::string> topics;
    };

    explicit WifiMockServer(std::string initialSnapshot);
    ~WifiMockServer();

    WifiMockServer(const WifiMockServer&) = delete;
    WifiMockServer& operator=(const WifiMockServer&) = delete;

    // Binds the socket and starts the accept thread.
    void start();

    const std::string& socketPath() const { return mSocketPath; }

    // The snapshot every subscribe reply carries, and the refusal/malformation applied to it.
    void setInitialSnapshot(std::string snapshot);
    void setSubscribeError(std::string error);
    void setMalformedReply(bool malformed);
    void setCommandRefusal(std::string error);

    // Pushes one event. pushSnapshot takes the snapshot object; pushEvent takes a complete
    // canonical event document, which is how the golden fixture is replayed.
    void pushSnapshot(const std::string& snapshot);
    void pushEvent(const std::string& eventDocument);
    void pushMalformedEvent();

    // Drops the subscriber as a daemon restart would; the manager must reconnect.
    void closeSubscriber();

    std::size_t requestCount();
    std::size_t requestCount(const std::string& action);
    Request requestAt(const std::string& action, const std::size_t index = 0);
    bool waitForRequest(const std::string& action,
                        const std::size_t count = 1,
                        std::chrono::milliseconds timeout = std::chrono::milliseconds {3000});
    bool waitForSubscriber(std::chrono::milliseconds timeout = std::chrono::milliseconds {3000});
    bool waitForSubscriberClosed(
        std::chrono::milliseconds timeout = std::chrono::milliseconds {3000});

private:
    bool readFrame(const int fd, std::string& body);
    void handleConnection(const int fd);
    bool writeFrame(const int fd, const std::string& body);
    std::string subscribeReply(const std::string& requestId) const;
    std::string commandReply(const std::string& requestId) const;
    void acceptLoop();
    void notifyRequests();

    std::string mSocketPath;
    std::string mDirectory;
    int mListenFd {-1};
    int mStopFd {-1};
    std::thread mThread;
    std::atomic<bool> mStopping {false};

    mutable std::mutex mMutex;
    std::condition_variable mRequestCondition;
    std::condition_variable mSubscriberCondition;
    std::vector<Request> mRequests;
    int mSubscriberFd {-1};
    bool mSubscriberConnected {false};
    bool mSubscriberClosed {false};

    // Guarded by mConfigMutex: tests may change the reply between reconnects.
    mutable std::mutex mConfigMutex;
    std::string mInitialSnapshot;
    std::string mSubscribeError;
    std::string mCommandRefusal;
    bool mMalformedReply {false};
};

#endif // WIFI_MANAGER_NITROPIED || WIFI_MANAGER_WPASUPPLICANT

#endif // ES_CORE_TESTS_WIFI_MOCK_SERVER_H
