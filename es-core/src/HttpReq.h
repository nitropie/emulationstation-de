//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  HttpReq.h
//
//  HTTP requests using libcurl.
//  Used by the scraper and application updater.
//

#ifndef ES_CORE_HTTP_REQ_H
#define ES_CORE_HTTP_REQ_H

#include <curl/curl.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <set>
#include <sstream>
#include <thread>

class HttpReq
{
public:
    HttpReq(const std::string& url, bool scraperRequest);
    ~HttpReq();

    enum Status {
        // clang-format off
        REQ_IN_PROGRESS,         // Request is in progress.
        REQ_SUCCESS,             // Request completed successfully.
        REQ_IO_ERROR,            // An error occured.
        REQ_FAILED_VERIFICATION, // Peer's certificate or fingerprint wasn't verified correctly.
        REQ_BAD_STATUS_CODE,     // HTTP error response >= 400.
        REQ_RESOURCE_NOT_FOUND,  // HTTP error code 404 specifically.
        REQ_QUOTA_REACHED,       // API quota reached on scraper service.
        REQ_INVALID_RESPONSE,    // The HTTP response was invalid.
        REQ_UNDEFINED_ERROR
        // clang-format on
    };

    Status status() { return mStatus; }

    std::string getErrorMsg() { return mErrorMsg; }
    std::string getContent() const;
    long getTotalBytes() { return mTotalBytes; }
    long getDownloadedBytes() { return mDownloadedBytes; }

    static std::string urlEncode(const std::string& s);

    // Called explicitly from any object that uses HttpReq.
    static void cleanupCurlMulti();

#if defined(__FreeBSD__)
    const static inline std::string sPlatformIdentifier {"B"};
#elif defined(__HAIKU__)
    const static inline std::string sPlatformIdentifier {"H"};
#elif defined(STEAM_DECK)
    const static inline std::string sPlatformIdentifier {"S"};
#elif defined(RETRODECK)
    const static inline std::string sPlatformIdentifier {"R"};
#elif defined(__ANDROID__)
    const static inline std::string sPlatformIdentifier {"G"};
#elif defined(APPIMAGE_BUILD)
    const static inline std::string sPlatformIdentifier {"A"};
#elif defined(__linux__)
    const static inline std::string sPlatformIdentifier {"L"};
#elif defined(__IOS__)
    const static inline std::string sPlatformIdentifier {"I"};
#elif defined(__APPLE__)
    const static inline std::string sPlatformIdentifier {"M"};
#elif defined(_WIN64)
    const static inline std::string sPlatformIdentifier {"W"};
#else
    const static inline std::string sPlatformIdentifier {"O"};
#endif

private:
    // Callbacks.
    static int transferProgress(
        void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow);
    static size_t writeContent(void* buff, size_t size, size_t nmemb, void* req_ptr);

    void onError(const std::string& msg) { mErrorMsg = msg; }

    // Sets one option on the easy handle. A failure is recorded as an I/O error of the request.
    template <typename T> bool setOption(CURLoption option, T value)
    {
        const CURLcode err {curl_easy_setopt(mHandle, option, value)};
        if (err != CURLE_OK) {
            mStatus = REQ_IO_ERROR;
            onError(curl_easy_strerror(err));
            return false;
        }
        return true;
    }

    bool configureHandle(const std::string& url);

    // Poll constantly to maintain network throughput even during VSyncs and other waiting states.
    // The poll thread only uses static state, so it does not depend on the lifetime of any request.
    static void pollCurl();

    // These two are called from pollCurl() with sHandleMutex held.
    static void addQueuedHandles();
    static void removeQueuedHandles();

    // Applies the result of every transfer that curl reports as finished.
    static void completeRequests();

    // Lock ordering: sHandleMutex is always taken before sRequestMutex when both are held, as
    // curl_multi_perform() runs the write and progress callbacks (which take sRequestMutex) with
    // sHandleMutex held. Never take sHandleMutex while holding sRequestMutex.
    static inline CURLM* sMultiHandle;
    // Guarded by sRequestMutex. A request is registered before its handle is queued for adding,
    // so the poll thread never sees a handle that has no entry here.
    static inline std::map<CURL*, HttpReq*> sRequests;
    // The three below are guarded by sHandleMutex.
    static inline std::queue<CURL*> sAddHandleQueue;
    static inline std::queue<CURL*> sRemoveHandleQueue;
    // Handles that are part of the multi handle.
    static inline std::set<CURL*> sActiveHandles;
    // Handles of destroyed requests that the poll thread has not cleaned up yet. A transfer that
    // finishes in the meantime is expected and has no request to report to.
    static inline std::set<CURL*> sCancelledHandles;

    std::atomic<Status> mStatus;
    CURL* mHandle;

    static inline std::unique_ptr<std::thread> mPollThread;
    static inline std::mutex sHandleMutex;
    static inline std::mutex sRequestMutex;

    std::stringstream mContent;
    std::string mErrorMsg;
    static inline std::atomic<bool> sStopPoll = false;
    std::atomic<long> mTotalBytes;
    std::atomic<long> mDownloadedBytes;
    bool mScraperRequest;
};

#endif // ES_CORE_HTTP_REQ_H
