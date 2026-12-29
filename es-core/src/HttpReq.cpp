//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  HttpReq.cpp
//
//  HTTP requests using libcurl.
//  Used by the scraper and application updater.
//

#include "HttpReq.h"

#include "ApplicationVersion.h"
#include "Log.h"
#include "Settings.h"
#include "resources/ResourceManager.h"
#include "utils/FileSystemUtil.h"
#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"

#include <algorithm>
#include <assert.h>

std::string HttpReq::urlEncode(const std::string& s)
{
    const std::string unreserved {
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~"};

    std::string escaped {""};
    for (size_t i {0}; i < s.length(); ++i) {
        if (unreserved.find_first_of(s[i]) != std::string::npos) {
            escaped.push_back(s[i]);
        }
        else {
            escaped.append("%");
            char buf[3];
            snprintf(buf, 3, "%.2X", static_cast<unsigned char>(s[i]));
            escaped.append(buf);
        }
    }
    return escaped;
}

HttpReq::HttpReq(const std::string& url, bool scraperRequest)
    : mStatus {REQ_IN_PROGRESS}
    , mHandle {nullptr}
    , mTotalBytes {0}
    , mDownloadedBytes {0}
    , mScraperRequest {scraperRequest}
{
    // The multi-handle is cleaned up via an explicit call to cleanupCurlMulti() from any object
    // that uses HttpReq. For example from GuiScraperSearch after scraping has been completed.
    if (!sMultiHandle)
        sMultiHandle = curl_multi_init();

    mHandle = curl_easy_init();

    if (mHandle == nullptr) {
        mStatus = REQ_IO_ERROR;
        onError("curl_easy_init failed");
        return;
    }

    if (!mPollThread) {
        sStopPoll = false;
        mPollThread = std::make_unique<std::thread>(&HttpReq::pollCurl);
    }

    if (!configureHandle(url)) {
        // The handle was never queued, so nothing else refers to it.
        curl_easy_cleanup(mHandle);
        mHandle = nullptr;
        return;
    }

    // The request has to be registered before its handle is queued, as the poll thread can add
    // the handle and report its completion as soon as it has been woken up.
    std::unique_lock<std::mutex> requestLock {sRequestMutex};
    sRequests[mHandle] = this;
    requestLock.unlock();

    // Add the handle to the multi. This is done in pollCurl(), running in a separate thread.
    std::unique_lock<std::mutex> handleLock {sHandleMutex};
    sAddHandleQueue.push(mHandle);
    handleLock.unlock();

    curl_multi_wakeup(sMultiHandle);
}

bool HttpReq::configureHandle(const std::string& url)
{
#if defined(USE_BUNDLED_CERTIFICATES)
    // Use the bundled curl TLS/SSL certificates (which come from the Mozilla project).
    // This is used on Windows and also on Android as there is no way for curl to access
    // the system certificates on this OS.
    curl_easy_setopt(mHandle, CURLOPT_CAINFO,
                     ResourceManager::getInstance()
                         .getResourcePath(":/certificates/curl-ca-bundle.crt")
                         .c_str());
#endif

    // Set the URL.
    if (!setOption(CURLOPT_URL, url.c_str()))
        return false;

    // Set User-Agent.
    std::string userAgent {"ES-DE Frontend/"};
    userAgent.append(PROGRAM_VERSION_STRING).append(" (");
#if defined(__FreeBSD__)
    userAgent.append("FreeBSD");
#elif defined(__HAIKU__)
    userAgent.append("Haiku");
#elif defined(__ANDROID__)
    userAgent.append("Android");
#elif defined(_WIN64)
    userAgent.append("Windows");
#elif defined(__IOS__)
    userAgent.append("iOS");
#elif defined(__APPLE__)
    userAgent.append("macOS");
#elif defined(__linux__)
    userAgent.append("Linux");
#elif defined(__unix__)
    userAgent.append("Unix");
#else
    userAgent.append("Unknown");
#endif
    userAgent.append("; ").append(sPlatformIdentifier).append(")");
    if (!setOption(CURLOPT_USERAGENT, userAgent.c_str()))
        return false;

    long connectionTimeout;

    if (mScraperRequest) {
        connectionTimeout =
            static_cast<long>(Settings::getInstance()->getInt("ScraperConnectionTimeout"));

        if (connectionTimeout < 0 || connectionTimeout > 300)
            connectionTimeout = static_cast<long>(
                Settings::getInstance()->getDefaultInt("ScraperConnectionTimeout"));
    }
    else {
        connectionTimeout = 30;
    }

    // Set connection timeout (default is 30 seconds).
    if (!setOption(CURLOPT_CONNECTTIMEOUT, connectionTimeout))
        return false;

    long transferTimeout;

    if (mScraperRequest) {
        transferTimeout =
            static_cast<long>(Settings::getInstance()->getInt("ScraperTransferTimeout"));

        if (transferTimeout < 0 || transferTimeout > 300)
            transferTimeout =
                static_cast<long>(Settings::getInstance()->getDefaultInt("ScraperTransferTimeout"));
    }
    else {
        transferTimeout = 0;
    }

    // Set transfer timeout (default is 120 seconds for the scraper and infinite otherwise).
    if (!setOption(CURLOPT_TIMEOUT, transferTimeout))
        return false;

    // Set curl to handle redirects.
    if (!setOption(CURLOPT_FOLLOWLOCATION, 1L))
        return false;

    // Set curl max redirects.
    if (!setOption(CURLOPT_MAXREDIRS, 2L))
        return false;

    // Set curl restrict redirect protocols.
#if defined(__APPLE__) || LIBCURL_VERSION_MAJOR < 7 ||                                             \
    (LIBCURL_VERSION_MAJOR == 7 && LIBCURL_VERSION_MINOR < 85)
    if (!setOption(CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS))
        return false;
#else
    if (!setOption(CURLOPT_REDIR_PROTOCOLS_STR, "http,https"))
        return false;
#endif

    // Tell curl how to write the data.
    if (!setOption(CURLOPT_WRITEFUNCTION, &HttpReq::writeContent))
        return false;

    // Pass curl a pointer to this HttpReq so we know where to write the data to in our
    // write function.
    if (!setOption(CURLOPT_WRITEDATA, this))
        return false;

    // Enable the curl progress meter.
    if (!setOption(CURLOPT_NOPROGRESS, mScraperRequest ? 1 : 0))
        return false;

    // Pass curl a pointer to HttpReq to provide access to the counter variables.
    if (!setOption(CURLOPT_XFERINFODATA, this))
        return false;

    // Progress meter callback.
    if (!mScraperRequest && !setOption(CURLOPT_XFERINFOFUNCTION, HttpReq::transferProgress))
        return false;

    // Fail on HTTP status codes >= 400.
    if (!setOption(CURLOPT_FAILONERROR, 1L))
        return false;

#if defined(__APPLE__)
    // HTTP2 is broken in the curl build that Apple supplies so it's necessary to use HTTP/1.1
    // instead or there can be strange behaviors like 404 errors not being handled correctly.
    if (!setOption(CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1))
        return false;
#endif

    return true;
}

HttpReq::~HttpReq()
{
    if (!mHandle)
        return;

    if (!sMultiHandle) {
        // The multi handle has been cleaned up, so there is no poll thread that could own the
        // handle any more.
        std::unique_lock<std::mutex> requestLock {sRequestMutex};
        sRequests.erase(mHandle);
        requestLock.unlock();
        curl_easy_cleanup(mHandle);
        return;
    }

    // The handle is recorded as cancelled before the request is unregistered. A finished transfer
    // that the poll thread finds without a request can then tell it was cancelled.
    std::unique_lock<std::mutex> handleLock {sHandleMutex};
    sCancelledHandles.insert(mHandle);
    sRemoveHandleQueue.push(mHandle);
    handleLock.unlock();

    curl_multi_wakeup(sMultiHandle);

    // Once the entry is gone, no callback can reach this object any more. The entry is only erased
    // if it is still ours, as curl may hand the address of a cleaned up handle to a new request.
    std::unique_lock<std::mutex> requestLock {sRequestMutex};
    auto entry {sRequests.find(mHandle)};
    if (entry != sRequests.end() && entry->second == this)
        sRequests.erase(entry);
}

void HttpReq::cleanupCurlMulti()
{
    if (sMultiHandle != nullptr) {
        sStopPoll = true;
        curl_multi_wakeup(sMultiHandle);
        mPollThread->join();
        mPollThread.reset();
        curl_multi_cleanup(sMultiHandle);
        sMultiHandle = nullptr;
        std::unique_lock<std::mutex> handleLock {sHandleMutex};
        sActiveHandles.clear();
    }
}

std::string HttpReq::getContent() const
{
    assert(mStatus == REQ_SUCCESS);
    return mContent.str();
}

int HttpReq::transferProgress(
    void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
    if (dltotal == 0 && dlnow == 0)
        return CURLE_OK;

    // We need all the check logic below to make sure we're not attempting to write into
    // a request that has just been removed by the main thread.
    bool validEntry {false};

    std::unique_lock<std::mutex> requestLock {sRequestMutex};
    if (std::find_if(sRequests.cbegin(), sRequests.cend(), [&clientp](auto&& entry) {
            return entry.second == clientp;
        }) != sRequests.cend())
        validEntry = true;

    if (validEntry) {
        // Note that it's not guaranteed that the server will actually provide the total size.
        if (dltotal > 0)
            static_cast<HttpReq*>(clientp)->mTotalBytes = static_cast<long>(dltotal);
        if (dlnow > 0)
            static_cast<HttpReq*>(clientp)->mDownloadedBytes = static_cast<long>(dlnow);
    }

    requestLock.unlock();

    return CURLE_OK;
}

size_t HttpReq::writeContent(void* buff, size_t size, size_t nmemb, void* req_ptr)
{
    // We need all the check logic below to make sure we're not attempting to write into
    // a request that has just been removed by the main thread.
    bool validEntry {false};

    std::unique_lock<std::mutex> requestLock {sRequestMutex};
    if (std::find_if(sRequests.cbegin(), sRequests.cend(), [&req_ptr](auto&& entry) {
            return entry.second == req_ptr;
        }) != sRequests.cend())
        validEntry = true;

    if (validEntry) {
        // size = size of an element, nmemb = number of elements.
        std::stringstream& ss {static_cast<HttpReq*>(req_ptr)->mContent};
        ss.write(static_cast<char*>(buff), size * nmemb);
    }

    requestLock.unlock();

    // Return value is number of elements successfully read.
    return nmemb;
}

void HttpReq::addQueuedHandles()
{
    while (!sAddHandleQueue.empty()) {
        CURL* handle {sAddHandleQueue.front()};
        sAddHandleQueue.pop();

        // The request was destroyed before its handle was added, which is cleaned up by the
        // removal below.
        if (sCancelledHandles.count(handle) > 0)
            continue;

        // Add the handle to our multi.
        const CURLMcode merr {curl_multi_add_handle(sMultiHandle, handle)};
        if (merr == CURLM_OK)
            sActiveHandles.insert(handle);

        std::unique_lock<std::mutex> requestLock {sRequestMutex};
        const auto entry {sRequests.find(handle)};
        if (entry == sRequests.end())
            continue;

        if (merr != CURLM_OK) {
            entry->second->mStatus = REQ_IO_ERROR;
            entry->second->onError(curl_multi_strerror(merr));
            LOG(LogError) << "onError(): " << curl_multi_strerror(merr);
        }
        else {
            entry->second->mStatus = REQ_IN_PROGRESS;
        }
    }
}

void HttpReq::removeQueuedHandles()
{
    while (!sRemoveHandleQueue.empty()) {
        CURL* handle {sRemoveHandleQueue.front()};
        sRemoveHandleQueue.pop();

        // Remove the handle from our multi, unless it was never added to it.
        if (sActiveHandles.erase(handle) > 0) {
            const CURLMcode merr {curl_multi_remove_handle(sMultiHandle, handle)};
            if (merr != CURLM_OK) {
                LOG(LogError) << "Error removing curl easy handle from curl multi: "
                              << curl_multi_strerror(merr);
            }
        }
        curl_easy_cleanup(handle);
        sCancelledHandles.erase(handle);
    }
}

void HttpReq::completeRequests()
{
    int msgsLeft;
    CURLMsg* msg;
    while (!sStopPoll && (msg = curl_multi_info_read(sMultiHandle, &msgsLeft)) != nullptr) {
        if (msg->msg != CURLMSG_DONE)
            continue;

        std::unique_lock<std::mutex> requestLock {sRequestMutex};
        const auto entry {sRequests.find(msg->easy_handle)};

        if (entry == sRequests.end()) {
            requestLock.unlock();
            // A request that was destroyed while its transfer was running has no entry any more.
            std::unique_lock<std::mutex> handleLock {sHandleMutex};
            if (sCancelledHandles.count(msg->easy_handle) == 0) {
                LOG(LogError) << "Cannot find easy handle!";
            }
            continue;
        }

        HttpReq* req {entry->second};

        if (msg->data.result == CURLE_OK) {
            req->mStatus = REQ_SUCCESS;
        }
        else if (msg->data.result == CURLE_PEER_FAILED_VERIFICATION) {
            req->mStatus = REQ_FAILED_VERIFICATION;
            req->onError(curl_easy_strerror(msg->data.result));
        }
        else if (msg->data.result == CURLE_HTTP_RETURNED_ERROR) {
            long responseCode;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_RESPONSE_CODE, &responseCode);

            if (responseCode == 429 &&
                Settings::getInstance()->getString("Scraper") != "screenscraper") {
                req->mContent << _("You have exceeded your daily scrape quota");
                req->mStatus = REQ_QUOTA_REACHED;
            }
            else if (responseCode == 430 &&
                     Settings::getInstance()->getString("Scraper") == "screenscraper") {
                req->mContent << _("You have exceeded your daily scrape quota");
                req->mStatus = REQ_SUCCESS;
            }
            else if (responseCode == 404 && req->mScraperRequest &&
                     Settings::getInstance()->getBool("ScraperIgnoreHTTP404Errors")) {
                req->mStatus = REQ_RESOURCE_NOT_FOUND;
            }
            else {
                req->mStatus = REQ_BAD_STATUS_CODE;
                req->onError(Utils::String::format(_("Server returned HTTP error code %s"),
                                                   std::to_string(responseCode).c_str()));
            }
        }
        else {
            req->mStatus = REQ_IO_ERROR;
            req->onError(curl_easy_strerror(msg->data.result));
        }
    }
}

void HttpReq::pollCurl()
{
    int numfds {0};
    bool keepPolling {true};

    do {
        if (!sStopPoll)
            curl_multi_poll(sMultiHandle, nullptr, 0, 2000, &numfds);

        // Check if any easy handles should be added or removed. Every queued handle is handled
        // before the transfers are performed.
        std::unique_lock<std::mutex> handleLock {sHandleMutex};
        addQueuedHandles();
        removeQueuedHandles();

        if (sMultiHandle != nullptr && !sStopPoll) {
            int handleCount {0};
            const CURLMcode merr {curl_multi_perform(sMultiHandle, &handleCount)};
            handleLock.unlock();
            if (merr != CURLM_OK && merr != CURLM_CALL_MULTI_PERFORM) {
                LOG(LogError) << "Error reading data from multi: " << curl_multi_strerror(merr);
            }

            completeRequests();
            handleLock.lock();
        }

        keepPolling = !sStopPoll || !sAddHandleQueue.empty() || !sRemoveHandleQueue.empty();
    } while (keepPolling);
}
