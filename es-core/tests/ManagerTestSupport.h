//  SPDX-License-Identifier: MIT

#ifndef ES_CORE_TESTS_MANAGER_TEST_SUPPORT_H
#define ES_CORE_TESTS_MANAGER_TEST_SUPPORT_H

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <unistd.h>

template <typename Manager, typename Snapshot, typename Accessor, typename Predicate>
bool waitForSnapshot(const Manager& manager,
                     Accessor accessor,
                     Predicate predicate,
                     const std::chrono::milliseconds timeout = std::chrono::milliseconds {3000})
{
    const auto deadline {std::chrono::steady_clock::now() + timeout};
    while (std::chrono::steady_clock::now() < deadline) {
        const std::shared_ptr<const Snapshot> snapshot {accessor(manager)};
        if (snapshot != nullptr && predicate(*snapshot))
            return true;
        std::this_thread::yield();
    }
    return false;
}

template <typename Manager, typename Predicate>
bool waitFor(const Manager& manager,
             Predicate predicate,
             const std::chrono::milliseconds timeout = std::chrono::milliseconds {3000})
{
    using Snapshot = std::decay_t<decltype(*manager.getSnapshot())>;
    return waitForSnapshot<Manager, Snapshot>(
        manager, [](const Manager& value) { return value.getSnapshot(); }, predicate, timeout);
}

class StderrCapture
{
public:
    StderrCapture()
    {
        char pattern[] {"/tmp/es-de-test-stderr-XXXXXX"};
        const int fd {mkstemp(pattern)};
        if (fd < 0)
            return;
        mPath = pattern;
        mSaved = dup(STDERR_FILENO);
        if (mSaved >= 0 && dup2(fd, STDERR_FILENO) >= 0)
            mActive = true;
        ::close(fd);
    }

    ~StderrCapture()
    {
        restore();
        if (!mPath.empty())
            ::unlink(mPath.c_str());
    }

    void restore()
    {
        if (!mActive)
            return;
        ::dup2(mSaved, STDERR_FILENO);
        ::close(mSaved);
        mSaved = -1;
        mActive = false;
    }

    std::string read()
    {
        std::ifstream file {mPath, std::ios::binary};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
    }

private:
    std::string mPath;
    int mSaved {-1};
    bool mActive {false};
};

#endif
