//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  TemporaryFile.h
//
//  Shared RAII temporary file and full-write helper for the launch-preset code. Files are
//  created 0600 with FD_CLOEXEC and removed on destruction.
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
#include <fcntl.h>
#include <sys/stat.h>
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

        // Creates `prefix` + "XXXXXX" in `directory`, sets FD_CLOEXEC, checks fchmod, writes
        // `contents` and closes the file. On failure `error` describes the failing step and no
        // file is left behind.
        bool write(const std::string& directory,
                   const std::string& prefix,
                   const std::string& contents,
                   const std::string& description,
                   std::string& error)
        {
            remove();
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
            if (::fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
                const int savedErrno {errno};
                ::close(fd);
                remove();
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            if (::fchmod(fd, 0600) != 0) {
                const int savedErrno {errno};
                ::close(fd);
                remove();
                error = "cannot create " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            if (!writeAll(fd, contents)) {
                const int savedErrno {errno};
                ::close(fd);
                remove();
                error = "cannot write " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            if (::close(fd) != 0) {
                const int savedErrno {errno};
                remove();
                error = "cannot close " + description + ": " + std::strerror(savedErrno);
                return false;
            }
            return true;
        }

        void remove()
        {
            if (!mPath.empty()) {
                ::unlink(mPath.c_str());
                mPath.clear();
            }
        }

        // Transfers ownership of the path to the caller without unlinking it.
        std::string release()
        {
            std::string path {std::move(mPath)};
            mPath.clear();
            return path;
        }

        const std::string& path() const { return mPath; }

    private:
        std::string mPath;
    };
#endif
} // namespace ProfileTempFile

#endif // ES_APP_PROFILES_TEMPORARY_FILE_H
