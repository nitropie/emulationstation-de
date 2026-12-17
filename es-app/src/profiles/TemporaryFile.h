//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  TemporaryFile.h
//
//  Shared RAII temporary file and full-write helper for the launch-preset and snapshot code.
//  Files are created 0600 with FD_CLOEXEC and are only unlinked while the entry still belongs
//  to this object.
//

#ifndef ES_APP_PROFILES_TEMPORARY_FILE_H
#define ES_APP_PROFILES_TEMPORARY_FILE_H

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#if !defined(_WIN64)
#include <atomic>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace ProfileTempFile
{
#if !defined(_WIN64)
    // Writes all of `bytes` to `fd`, retrying on EINTR. Returns false with errno set on failure.
    inline bool writeAll(const int fd, const std::string& bytes)
    {
        std::size_t written {0};
        while (written < bytes.size()) {
            const ssize_t result {::write(fd, bytes.data() + written, bytes.size() - written)};
            if (result > 0) {
                written += static_cast<std::size_t>(result);
                continue;
            }
            if (result < 0 && errno == EINTR)
                continue;
            if (result == 0)
                errno = EIO;
            return false;
        }
        return true;
    }

    // A unique 0600 file in the given directory that is removed when the object is destroyed.
    class TemporaryFile
    {
    public:
        TemporaryFile() = default;
        ~TemporaryFile() { remove(); }
        TemporaryFile(const TemporaryFile&) = delete;
        TemporaryFile& operator=(const TemporaryFile&) = delete;

        // Creates an empty unique 0600 file in `directory` with `prefix` + "XXXXXX", sets
        // FD_CLOEXEC, checks fchmod and closes the descriptor. On failure `error` describes the
        // failing step and no file is left behind.
        bool create(const std::string& directory,
                    const std::string& prefix,
                    const std::string& description,
                    std::string& error)
        {
            int fd {-1};
            if (!createDescriptor(directory, prefix, description, fd, error))
                return false;
            if (::close(fd) != 0) {
                const int savedErrno {errno};
                remove();
                error = "cannot close " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            return true;
        }

        // Creates an empty unique 0600 file relative to an already anchored directory
        // descriptor with `prefix` + PID + counter, sets FD_CLOEXEC, checks fchmod and closes the
        // descriptor. `directory` is used only to construct the stored path for callers that need
        // one; cleanup through the object only unlinks the entry while its identity matches.
        bool createAt(const int directoryFd,
                      const std::string& directory,
                      const std::string& prefix,
                      const std::string& description,
                      std::string& error)
        {
            remove();
            error.clear();
            static std::atomic<unsigned long> counter {0};
            for (int attempt {0}; attempt < 128; ++attempt) {
                const std::string name {
                    prefix + std::to_string(static_cast<unsigned long>(::getpid())) + "-" +
                    std::to_string(counter.fetch_add(1, std::memory_order_relaxed) + 1)};
                const int fd {::openat(directoryFd, name.c_str(),
                                       O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
                if (fd < 0) {
                    if (errno == EEXIST)
                        continue;
                    error = "cannot create " + description + ": " + std::strerror(errno);
                    return false;
                }
                mPath = (std::filesystem::path {directory} / name).string();
                if (!finishDescriptor(directoryFd, name, fd, description, error)) {
                    mPath.clear();
                    mDevice = 0;
                    mInode = 0;
                    return false;
                }
                return true;
            }
            error = "cannot create " + description + ": too many temporary name collisions";
            return false;
        }

        // Creates `prefix` + "XXXXXX" in `directory`, sets FD_CLOEXEC, checks fchmod, writes
        // `contents` and closes the file. On failure `error` describes the failing step and no
        // file is left behind.
        bool write(const std::string& directory,
                   const std::string& prefix,
                   const std::string& contents,
                   const std::string& description,
                   std::string& error)
        {
            int fd {-1};
            if (!createDescriptor(directory, prefix, description, fd, error))
                return false;
            if (!writeAll(fd, contents)) {
                const int savedErrno {errno};
                ::close(fd);
                removeOwned();
                error = "cannot write " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            if (::close(fd) != 0) {
                const int savedErrno {errno};
                removeOwned();
                error = "cannot close " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            return true;
        }

        void remove() { removeOwned(); }

        // Transfers ownership of the path to the caller without unlinking it.
        std::string release()
        {
            std::string path {std::move(mPath)};
            mPath.clear();
            mDevice = 0;
            mInode = 0;
            return path;
        }

        const std::string& path() const { return mPath; }

        // True when `status` describes the regular file created by this object.
        bool ownsEntry(const struct stat& status) const
        {
            return S_ISREG(status.st_mode) && status.st_dev == mDevice && status.st_ino == mInode;
        }

    private:
        bool finishDescriptor(const int directoryFd,
                              const std::string& name,
                              const int fd,
                              const std::string& description,
                              std::string& error)
        {
            if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
                const int savedErrno {errno};
                ::close(fd);
                ::unlinkat(directoryFd, name.c_str(), 0);
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            if (::fchmod(fd, 0600) != 0) {
                const int savedErrno {errno};
                ::close(fd);
                ::unlinkat(directoryFd, name.c_str(), 0);
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            struct stat info {};
            if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
                const int savedErrno {errno != 0 ? errno : EIO};
                ::close(fd);
                ::unlinkat(directoryFd, name.c_str(), 0);
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            mDevice = info.st_dev;
            mInode = info.st_ino;
            if (::close(fd) != 0) {
                const int savedErrno {errno};
                ::unlinkat(directoryFd, name.c_str(), 0);
                error = "cannot close " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            return true;
        }

        bool createDescriptor(const std::string& directory,
                              const std::string& prefix,
                              const std::string& description,
                              int& descriptor,
                              std::string& error)
        {
            removeOwned();
            error.clear();
            const std::string pattern {
                (std::filesystem::path {directory} / (prefix + "XXXXXX")).string()};
            std::vector<char> buffer {pattern.begin(), pattern.end()};
            buffer.push_back('\0');
            const int fd {::mkstemp(buffer.data())};
            if (fd < 0) {
                error = "cannot create " + description + ": " + std::strerror(errno);
                return false;
            }
            mPath = buffer.data();
            struct stat info {};
            if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
                const int savedErrno {errno};
                ::close(fd);
                ::unlink(mPath.c_str());
                mPath.clear();
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            mDevice = info.st_dev;
            mInode = info.st_ino;
            if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
                const int savedErrno {errno};
                ::close(fd);
                ::unlink(mPath.c_str());
                mPath.clear();
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            if (::fchmod(fd, 0600) != 0) {
                const int savedErrno {errno};
                ::close(fd);
                ::unlink(mPath.c_str());
                mPath.clear();
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            descriptor = fd;
            return true;
        }

        void removeOwned()
        {
            if (mPath.empty())
                return;
            struct stat status {};
            if (::lstat(mPath.c_str(), &status) == 0 && ownsEntry(status))
                ::unlink(mPath.c_str());
            mPath.clear();
            mDevice = 0;
            mInode = 0;
        }

        std::string mPath;
        dev_t mDevice {0};
        ino_t mInode {0};
    };
#endif
} // namespace ProfileTempFile

#endif // ES_APP_PROFILES_TEMPORARY_FILE_H
