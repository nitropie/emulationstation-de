//  SPDX-License-Identifier: MIT

#ifndef ES_CORE_TESTS_WIFI_MOCK_SERVER_H
#define ES_CORE_TESTS_WIFI_MOCK_SERVER_H

#if defined(WIFI_MANAGER_NITROPIED)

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

    void start();

    const std::string& socketPath() const { return mSocketPath; }

    void setInitialSnapshot(std::string snapshot);
    void setSubscribeError(std::string error);
    void setMalformedReply(bool malformed);
    void setCommandRefusal(std::string error);

    void pushSnapshot(const std::string& snapshot);
    void pushEvent(const std::string& eventDocument);
    void pushMalformedEvent();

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

    mutable std::mutex mConfigMutex;
    std::string mInitialSnapshot;
    std::string mSubscribeError;
    std::string mCommandRefusal;
    bool mMalformedReply {false};
};

#endif

#endif
