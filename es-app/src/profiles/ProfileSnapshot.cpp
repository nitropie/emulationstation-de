//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSnapshot.cpp
//
//  Creates one verified, private pre-upgrade snapshot beside the live profile database. The
//  source is read through SQLite's online backup API, so committed WAL frames are included
//  without changing the source connection or its journal mode. Work is anchored to a directory
//  descriptor whose path components are checked without symlinks; the private sibling is
//  created, verified, synced and atomically renamed through that descriptor, and cleanup only
//  removes entries that still belong to this attempt.
//

#include "profiles/ProfileSnapshot.h"

#include "Log.h"
#include "profiles/ProfileSchema.h"
#include "profiles/ProfileSqlite.h"
#include "profiles/RevisionStore.h"
#include "profiles/TemporaryFile.h"
#include "utils/FileSystemUtil.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <string>

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace
{
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
    using Hooks = ProfileSnapshot::TestHooks;
#else
    struct Hooks {
    };
#endif

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
    constexpr int kBackupPagesPerStep {1};
    constexpr int kBackupTimeoutMs {2000};
    constexpr int kBackupRetrySleepMs {25};
    constexpr int kMaxBackupStalledSteps {8};

    class FdGuard
    {
    public:
        explicit FdGuard(const int descriptor = -1, const char* description = "")
            : mFd {descriptor}
            , mDescription {description}
        {
        }
        ~FdGuard()
        {
            if (mFd >= 0) {
                if (::close(mFd) != 0) {
                    const int savedErrno {errno};
                    LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): cannot close "
                                  << mDescription << ": " << std::strerror(savedErrno);
                }
                mFd = -1;
            }
        }
        FdGuard(const FdGuard&) = delete;
        FdGuard& operator=(const FdGuard&) = delete;

        int get() const { return mFd; }

        void reset(const int descriptor)
        {
            if (mFd >= 0 && mFd != descriptor)
                ::close(mFd);
            mFd = descriptor;
        }

        bool closeChecked(std::string& error, const char* what)
        {
            if (mFd < 0)
                return true;
            const int status {::close(mFd)};
            const int savedErrno {errno};
            mFd = -1;
            if (status != 0) {
                error = std::string {"cannot close "} + what + ": " + std::strerror(savedErrno);
                return false;
            }
            return true;
        }

    private:
        int mFd {-1};
        const char* mDescription {""};
    };

    struct SnapshotFiles {
        std::string tempName;
        std::string tempPath;
        std::string targetName;
        std::string targetPath;
    };

    enum class PublishOutcome {
        success,
        failedBeforePublish,
        failedAfterPublish
    };

    std::string pathError(const std::string& path)
    {
        if (path.empty())
            return "the profile database path is empty";
        if (path.find('\0') != std::string::npos)
            return "the profile database path contains a NUL byte";
        const std::string fileName {Utils::FileSystem::getFileName(path)};
        if (fileName.empty() || fileName == "." || fileName == "..")
            return "the profile database path has no safe file name";
        for (const std::filesystem::path& component : std::filesystem::path {path}) {
            if (component == "." || component == "..")
                return "the profile database path contains an unsafe component";
        }
        return {};
    }

    bool openAnchoredDirectory(const std::string& databasePath, FdGuard& dirFd, std::string& error)
    {
        const std::filesystem::path parent {std::filesystem::path {databasePath}.parent_path()};
        int current {::open(parent.is_absolute() ? "/" : ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
        if (current < 0) {
            error =
                "cannot open the profile database directory: " + std::string {std::strerror(errno)};
            return false;
        }
        for (const std::filesystem::path& component : parent) {
            if (component == "/")
                continue;
            if (component == "." || component == "..") {
                ::close(current);
                error = "the profile database path contains an unsafe component";
                return false;
            }
            const std::string name {component.string()};
            const int next {
                ::openat(current, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
            const int savedErrno {errno};
            ::close(current);
            if (next < 0) {
                error = "the profile database path contains a symlinked or unsafe directory "
                        "component: " +
                        name + " (" + std::strerror(savedErrno) + ")";
                return false;
            }
            current = next;
        }
        dirFd.reset(current);
        return true;
    }

    bool trustedSnapshotDirectoryStatus(const struct stat& status, const uid_t effectiveUid)
    {
        return S_ISDIR(status.st_mode) && status.st_uid == effectiveUid &&
               (status.st_mode & (S_IWGRP | S_IWOTH)) == 0;
    }

    bool validateSnapshotDirectory(const int dirFd, std::string& error)
    {
        struct stat status {};
        if (::fstat(dirFd, &status) != 0) {
            error = "cannot inspect the profile snapshot directory: " +
                    std::string {std::strerror(errno)};
            return false;
        }
        const uid_t effectiveUid {::geteuid()};
        if (!trustedSnapshotDirectoryStatus(status, effectiveUid)) {
            if (!S_ISDIR(status.st_mode)) {
                error = "the profile snapshot directory is not a directory";
            }
            else if (status.st_uid != effectiveUid) {
                error = "the profile snapshot directory is not owned by the current user";
            }
            else {
                error = "the profile snapshot directory permits group or other writes";
            }
            return false;
        }
        return true;
    }

    bool ensureNoSidecars(const int dirFd,
                          const std::string& name,
                          const std::string& label,
                          std::string& error)
    {
        for (const char* suffix : {"-wal", "-shm", "-journal"}) {
            const std::string sidecar {name + suffix};
            struct stat status {};
            if (::fstatat(dirFd, sidecar.c_str(), &status, AT_SYMLINK_NOFOLLOW) == 0) {
                error =
                    "the pre-upgrade snapshot " + label + " has a conflicting sidecar: " + sidecar;
                return false;
            }
            if (errno != ENOENT) {
                error = "cannot inspect the pre-upgrade snapshot " + label + ": " +
                        std::strerror(errno);
                return false;
            }
        }
        return true;
    }

    bool validateSourcePath(const int dirFd, const std::string& baseName, std::string& error)
    {
        struct stat status {};
        if (::fstatat(dirFd, baseName.c_str(), &status, AT_SYMLINK_NOFOLLOW) != 0) {
            error =
                "cannot inspect the profile database path: " + std::string {std::strerror(errno)};
            return false;
        }
        if (S_ISLNK(status.st_mode)) {
            error = "the profile database path is a symlink";
            return false;
        }
        if (!S_ISREG(status.st_mode)) {
            error = "the profile database is not a regular file";
            return false;
        }
        return true;
    }

    bool validateTarget(const int dirFd, const std::string& targetName, std::string& error)
    {
        struct stat status {};
        if (::fstatat(dirFd, targetName.c_str(), &status, AT_SYMLINK_NOFOLLOW) == 0) {
            if (S_ISLNK(status.st_mode)) {
                error = "the pre-upgrade snapshot target is a symlink";
                return false;
            }
            if (!S_ISREG(status.st_mode)) {
                error = "the pre-upgrade snapshot target is not a regular file";
                return false;
            }
        }
        else if (errno != ENOENT) {
            error = "cannot inspect the pre-upgrade snapshot target: " +
                    std::string {std::strerror(errno)};
            return false;
        }
        return ensureNoSidecars(dirFd, targetName, "target", error);
    }

    bool validateOwnedPrivateFile(const int dirFd,
                                  const std::string& name,
                                  const ProfileTempFile::TemporaryFile& temporary,
                                  const std::string& description,
                                  std::string& error)
    {
        struct stat status {};
        if (::fstatat(dirFd, name.c_str(), &status, AT_SYMLINK_NOFOLLOW) != 0) {
            error = "cannot inspect " + description + ": " + std::string {std::strerror(errno)};
            return false;
        }
        if (!temporary.ownsEntry(status)) {
            error = description + " was replaced or is not the owned snapshot file";
            return false;
        }
        if ((status.st_mode & 0777) != 0600) {
            error = description + " does not have private 0600 permissions";
            return false;
        }
        return true;
    }

    bool validatePathIdentity(const std::string& path,
                              const ProfileTempFile::TemporaryFile& temporary,
                              const std::string& description,
                              std::string& error)
    {
        struct stat status {};
        if (::lstat(path.c_str(), &status) != 0 || !temporary.ownsEntry(status)) {
            error = description + " is not the owned snapshot file";
            return false;
        }
        return true;
    }

    bool validatePublishedTarget(const int dirFd,
                                 const std::string& targetName,
                                 const ProfileTempFile::TemporaryFile& temporary,
                                 std::string& error)
    {
        struct stat status {};
        if (::fstatat(dirFd, targetName.c_str(), &status, AT_SYMLINK_NOFOLLOW) != 0) {
            error = "cannot inspect the published pre-upgrade snapshot: " +
                    std::string {std::strerror(errno)};
            return false;
        }
        if (!temporary.ownsEntry(status)) {
            error = "the published pre-upgrade snapshot is not the verified file";
            return false;
        }
        if ((status.st_mode & 0777) != 0600) {
            error = "the published pre-upgrade snapshot does not have private 0600 permissions";
            return false;
        }
        return true;
    }

    void removeOwnedTemporary(const int dirFd,
                              const std::string& tempName,
                              ProfileTempFile::TemporaryFile& temporary)
    {
        // The destination connection uses journal_mode=OFF, so this attempt creates only the
        // main snapshot file. Anything named like a sidecar is not owned by the attempt and is
        // deliberately left untouched even after an ownership match on the main entry.
        struct stat status {};
        if (::fstatat(dirFd, tempName.c_str(), &status, AT_SYMLINK_NOFOLLOW) == 0 &&
            temporary.ownsEntry(status)) {
            if (::unlinkat(dirFd, tempName.c_str(), 0) != 0 && errno != ENOENT) {
                LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): cannot remove "
                                 "private snapshot "
                              << tempName << ": " << std::strerror(errno);
            }
        }
        temporary.release();
    }

    std::string immutableUri(const std::string& path)
    {
        std::string uri {"file:"};
        for (const char character : path) {
            if (character == '%')
                uri += "%25";
            else if (character == '?')
                uri += "%3F";
            else if (character == '#')
                uri += "%23";
            else
                uri.push_back(character);
        }
        uri += "?immutable=1";
        return uri;
    }

    void closeSqliteDatabase(sqlite3*& database, const char* description, std::string& primaryError)
    {
        if (database == nullptr)
            return;
        const int status {sqlite3_close(database)};
        database = nullptr;
        if (status == SQLITE_OK)
            return;
        if (primaryError.empty()) {
            primaryError = std::string {"cannot close "} + description +
                           ": SQLite close returned " + std::to_string(status);
        }
        else {
            LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): cannot close "
                          << description << ": SQLite close returned " << status;
        }
    }

    bool verifyIntegrity(sqlite3* database, std::string& error)
    {
        ProfileSqlite::Statement integrity;
        std::string integrityError;
        if (!integrity.prepare(database, "PRAGMA integrity_check", integrityError)) {
            error = "cannot verify the pre-upgrade snapshot integrity: " +
                    (integrityError.empty() ? std::string {"SQLite error"} : integrityError);
            return false;
        }
        int rowCount {0};
        bool firstRowOk {true};
        while (true) {
            const int status {integrity.step(integrityError)};
            if (status == SQLITE_DONE)
                break;
            if (status != SQLITE_ROW) {
                error = "cannot verify the pre-upgrade snapshot integrity: " +
                        (integrityError.empty() ? std::string {"SQLite error"} : integrityError);
                return false;
            }
            ++rowCount;
            if (rowCount == 1)
                firstRowOk = integrity.columnText(0) == "ok";
        }
        if (rowCount != 1 || !firstRowOk) {
            error = "the pre-upgrade snapshot integrity check did not return exactly one ok result";
            return false;
        }
        return true;
    }

    bool verifyClosedCopy(const int dirFd,
                          const std::string& tempName,
                          const SnapshotFiles& files,
                          const ProfileTempFile::TemporaryFile& temporary,
                          const int startingVersion,
                          std::string& error)
    {
        if (!ensureNoSidecars(dirFd, tempName, "copy", error) ||
            !validateOwnedPrivateFile(dirFd, tempName, temporary, "the pre-upgrade snapshot copy",
                                      error) ||
            !validatePathIdentity(files.tempPath, temporary, "the pre-upgrade snapshot copy",
                                  error)) {
            return false;
        }
        sqlite3* verifyDb {nullptr};
        const std::string uri {immutableUri(files.tempPath)};
        const int openStatus {sqlite3_open_v2(
            uri.c_str(), &verifyDb, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_NOFOLLOW,
            nullptr)};
        if (openStatus != SQLITE_OK) {
            const std::string reason {verifyDb != nullptr ? sqlite3_errmsg(verifyDb) :
                                                            "cannot open the snapshot"};
            error = "cannot open the pre-upgrade snapshot read-only: " + reason;
            closeSqliteDatabase(verifyDb, "the snapshot verification connection", error);
            return false;
        }
        int verifiedVersion {-1};
        std::string validationError;
        if (!ProfileSchema::validateDatabase(verifyDb, verifiedVersion, validationError)) {
            error = "the pre-upgrade snapshot failed schema verification: " + validationError;
        }
        else if (verifiedVersion != startingVersion) {
            error = "the pre-upgrade snapshot has schema version " +
                    std::to_string(verifiedVersion) + ", expected " +
                    std::to_string(startingVersion);
        }
        if (error.empty())
            verifyIntegrity(verifyDb, error);
        const int closeStatus {sqlite3_close(verifyDb)};
        if (closeStatus != SQLITE_OK) {
            if (error.empty()) {
                error = "cannot close the pre-upgrade snapshot verification connection: SQLite "
                        "close returned " +
                        std::to_string(closeStatus);
            }
            else {
                LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): cannot close the "
                                 "snapshot verification connection: SQLite close returned "
                              << closeStatus;
            }
        }
        if (!error.empty())
            return false;
        return ensureNoSidecars(dirFd, tempName, "copy", error) &&
               validateOwnedPrivateFile(dirFd, tempName, temporary, "the pre-upgrade snapshot copy",
                                        error) &&
               validatePathIdentity(files.tempPath, temporary, "the pre-upgrade snapshot copy",
                                    error);
    }

    bool openOwnedFile(const int dirFd,
                       const std::string& tempName,
                       const ProfileTempFile::TemporaryFile& temporary,
                       FdGuard& ownedFd,
                       std::string& error)
    {
        const int fd {::openat(dirFd, tempName.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC)};
        if (fd < 0) {
            error =
                "cannot open the private profile snapshot: " + std::string {std::strerror(errno)};
            return false;
        }
        struct stat status {};
        if (::fstat(fd, &status) != 0 || !temporary.ownsEntry(status) ||
            (status.st_mode & 0777) != 0600) {
            ::close(fd);
            error = "the private profile snapshot changed before it could be anchored";
            return false;
        }
        ownedFd.reset(fd);
        return true;
    }

    bool fileDigest(const int fd, std::string& digest, std::string& error)
    {
        if (::lseek(fd, 0, SEEK_SET) < 0) {
            error =
                "cannot seek the private profile snapshot: " + std::string {std::strerror(errno)};
            return false;
        }
        ProfileRevision::Sha256 hash;
        char buffer[65536];
        while (true) {
            const ssize_t count {::read(fd, buffer, sizeof(buffer))};
            if (count > 0) {
                hash.update(reinterpret_cast<const unsigned char*>(buffer),
                            static_cast<std::size_t>(count));
                continue;
            }
            if (count == 0)
                break;
            if (errno == EINTR)
                continue;
            error =
                "cannot read the private profile snapshot: " + std::string {std::strerror(errno)};
            return false;
        }
        digest = hash.hex();
        return true;
    }

    bool sealVerifiedCopy(const int dirFd,
                          const SnapshotFiles& files,
                          const ProfileTempFile::TemporaryFile& temporary,
                          const FdGuard& ownedFd,
                          const std::string& verifiedDigest,
                          std::string& error)
    {
        if (!validateOwnedPrivateFile(dirFd, files.tempName, temporary,
                                      "the pre-upgrade snapshot copy", error) ||
            !validatePathIdentity(files.tempPath, temporary, "the pre-upgrade snapshot copy",
                                  error)) {
            return false;
        }
        std::string currentDigest;
        if (!fileDigest(ownedFd.get(), currentDigest, error))
            return false;
        if (currentDigest != verifiedDigest) {
            error = "the pre-upgrade snapshot changed after verification";
            return false;
        }
        struct stat status {};
        if (::fstat(ownedFd.get(), &status) != 0 || !temporary.ownsEntry(status)) {
            error = "the private profile snapshot changed before durability sync";
            return false;
        }
        if (::fsync(ownedFd.get()) != 0) {
            error =
                "cannot sync the private profile snapshot: " + std::string {std::strerror(errno)};
            return false;
        }
        return ensureNoSidecars(dirFd, files.tempName, "copy", error) &&
               validateOwnedPrivateFile(dirFd, files.tempName, temporary,
                                        "the pre-upgrade snapshot copy", error) &&
               validatePathIdentity(files.tempPath, temporary, "the pre-upgrade snapshot copy",
                                    error) &&
               validateSnapshotDirectory(dirFd, error);
    }

    bool runOnlineBackup(sqlite3* sourceDb,
                         sqlite3* destinationDb,
                         std::string& error,
                         const Hooks* hooks)
    {
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
        const auto backupTimeout {hooks != nullptr ? hooks->backupTimeout :
                                                     std::chrono::milliseconds {kBackupTimeoutMs}};
#else
        (void)hooks;
        const auto backupTimeout {std::chrono::milliseconds {kBackupTimeoutMs}};
#endif
        sqlite3_backup* backup {sqlite3_backup_init(destinationDb, "main", sourceDb, "main")};
        if (backup == nullptr) {
            error = "cannot start the pre-upgrade snapshot backup: " +
                    std::string {sqlite3_errmsg(destinationDb)};
            return false;
        }
        const auto deadline {std::chrono::steady_clock::now() + backupTimeout};
        int stepStatus {SQLITE_OK};
        int lastRemaining {-1};
        int stalledSteps {0};
        while (true) {
            if (std::chrono::steady_clock::now() >= deadline) {
                error = "cannot copy the profile database for the pre-upgrade snapshot: the "
                        "bounded wait timed out";
                break;
            }
            stepStatus = sqlite3_backup_step(backup, kBackupPagesPerStep);
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
            if (hooks != nullptr && hooks->afterBackupStep) {
                if (!hooks->afterBackupStep(stepStatus)) {
                    error = "the pre-upgrade snapshot backup was aborted by the test hook";
                    break;
                }
            }
#endif
            if (stepStatus == SQLITE_DONE)
                break;
            if (std::chrono::steady_clock::now() >= deadline) {
                error = "cannot copy the profile database for the pre-upgrade snapshot: the "
                        "bounded wait timed out";
                break;
            }
            if (stepStatus == SQLITE_OK) {
                const int remaining {sqlite3_backup_remaining(backup)};
                if (lastRemaining >= 0 && remaining >= lastRemaining) {
                    ++stalledSteps;
                    if (stalledSteps > kMaxBackupStalledSteps) {
                        error = "cannot copy the profile database for the pre-upgrade snapshot: "
                                "the database changed repeatedly or made no progress";
                        break;
                    }
                }
                else {
                    stalledSteps = 0;
                }
                lastRemaining = remaining;
                continue;
            }
            if (stepStatus == SQLITE_BUSY || stepStatus == SQLITE_LOCKED) {
                sqlite3_sleep(kBackupRetrySleepMs);
                continue;
            }
            const char* message {sqlite3_errmsg(destinationDb)};
            error =
                "cannot copy the profile database for the pre-upgrade snapshot: " +
                std::string {message != nullptr && message[0] != '\0' ? message :
                                                                        sqlite3_errstr(stepStatus)};
            break;
        }
        const int finishStatus {sqlite3_backup_finish(backup)};
        if (error.empty()) {
            if (stepStatus != SQLITE_DONE) {
                error = "cannot finish the pre-upgrade snapshot backup: SQLite returned " +
                        std::to_string(stepStatus);
            }
            else if (finishStatus != SQLITE_OK) {
                error = "cannot finish the pre-upgrade snapshot backup: SQLite returned " +
                        std::to_string(finishStatus);
            }
        }
        else if (finishStatus != SQLITE_OK) {
            LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): backup finish after "
                             "failure returned "
                          << finishStatus;
        }
        return error.empty();
    }

    bool copyDatabaseToSnapshot(sqlite3* sourceDb,
                                const int dirFd,
                                const std::string& directory,
                                const std::string& baseName,
                                ProfileTempFile::TemporaryFile& temporary,
                                FdGuard& ownedFd,
                                SnapshotFiles& files,
                                std::string& error,
                                const Hooks* hooks)
    {
        if (!validateSnapshotDirectory(dirFd, error) ||
            !temporary.createAt(dirFd, directory, baseName + ".pre-upgrade.tmp-",
                                "the private profile snapshot", error)) {
            return false;
        }
        files.tempPath = temporary.path();
        files.tempName = Utils::FileSystem::getFileName(files.tempPath);
        if (!validateOwnedPrivateFile(dirFd, files.tempName, temporary,
                                      "the pre-upgrade snapshot copy", error) ||
            !validatePathIdentity(files.tempPath, temporary, "the pre-upgrade snapshot copy",
                                  error) ||
            !openOwnedFile(dirFd, files.tempName, temporary, ownedFd, error)) {
            return false;
        }
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
        if (hooks != nullptr && hooks->beforeDestinationOpen)
            hooks->beforeDestinationOpen(files.tempPath);
#endif
        if (!ensureNoSidecars(dirFd, files.tempName, "copy", error))
            return false;

        sqlite3* destinationDb {nullptr};
        const int openStatus {sqlite3_open_v2(
            files.tempPath.c_str(), &destinationDb,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOFOLLOW, nullptr)};
        if (openStatus != SQLITE_OK) {
            const std::string reason {destinationDb != nullptr ? sqlite3_errmsg(destinationDb) :
                                                                 "cannot open the snapshot copy"};
            error = "cannot create the private profile snapshot: " + reason;
            closeSqliteDatabase(destinationDb, "the private profile snapshot", error);
            return false;
        }
        bool journalOff {false};
        {
            ProfileSqlite::Statement mode;
            if (!mode.prepare(destinationDb, "PRAGMA journal_mode = OFF", error) ||
                mode.step(error) != SQLITE_ROW) {
                if (error.empty())
                    error = "cannot disable journaling for the private profile snapshot";
            }
            else {
                journalOff = mode.columnText(0) == "off";
                if (!journalOff)
                    error = "cannot disable journaling for the private profile snapshot";
            }
        }
        if (!journalOff) {
            closeSqliteDatabase(destinationDb, "the private profile snapshot", error);
            return false;
        }
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
        if (hooks != nullptr && hooks->beforeBackup)
            hooks->beforeBackup(files.tempPath);
#endif
        const bool backedUp {runOnlineBackup(sourceDb, destinationDb, error, hooks)};
        closeSqliteDatabase(destinationDb, "the private profile snapshot", error);
        if (!backedUp || !error.empty())
            return false;
        return ensureNoSidecars(dirFd, files.tempName, "copy", error) &&
               validateOwnedPrivateFile(dirFd, files.tempName, temporary,
                                        "the pre-upgrade snapshot copy", error) &&
               validatePathIdentity(files.tempPath, temporary, "the pre-upgrade snapshot copy",
                                    error);
    }

    PublishOutcome publishSnapshot(const int dirFd,
                                   const SnapshotFiles& files,
                                   const ProfileTempFile::TemporaryFile& temporary,
                                   const FdGuard& ownedFd,
                                   const std::string& verifiedDigest,
                                   std::string& error,
                                   const Hooks* hooks)
    {
        (void)hooks;
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
        if (hooks != nullptr && hooks->beforePublication) {
            if (!hooks->beforePublication(files.tempPath)) {
                error = "the pre-upgrade snapshot publication was aborted by the test hook";
                return PublishOutcome::failedBeforePublish;
            }
        }
#endif
        // POSIX snapshot trust policy: the caller supplies a stable, session-provisioned path to
        // the profile directory whose ancestors are trusted. File mode 0600 alone does not protect
        // directory entries, so the actual final directory descriptor is checked to be owned by
        // geteuid() with neither S_IWGRP nor S_IWOTH before staging and again here. The unique
        // 0600 exclusive sibling then passes a contiguous seal of pinned identity, content digest,
        // durability sync and temporary-sidecar absence, followed by target checks and renameat.
        // The helper trusts stable ancestors, the effective UID and privileged processes. It does
        // not promise atomic exclusion of a hostile same-UID writer, or protection when platform
        // ACLs or mounts defeat the session's access policy.
        if (!sealVerifiedCopy(dirFd, files, temporary, ownedFd, verifiedDigest, error) ||
            !validateTarget(dirFd, files.targetName, error)) {
            return PublishOutcome::failedBeforePublish;
        }
        if (::renameat(dirFd, files.tempName.c_str(), dirFd, files.targetName.c_str()) != 0) {
            error =
                "cannot publish the pre-upgrade snapshot: " + std::string {std::strerror(errno)};
            return PublishOutcome::failedBeforePublish;
        }

        std::string postError;
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
        if (hooks != nullptr && hooks->afterPublication) {
            if (!hooks->afterPublication(files.targetPath)) {
                postError = "the pre-upgrade snapshot was published but its directory "
                            "durability check failed";
            }
        }
#endif
        if (postError.empty() &&
            !validatePublishedTarget(dirFd, files.targetName, temporary, postError)) {
            error = postError;
        }
        if (postError.empty() && ::fsync(dirFd) != 0) {
            postError = "the pre-upgrade snapshot was published but the profile directory could "
                        "not be synced: " +
                        std::string {std::strerror(errno)};
        }
        if (!postError.empty()) {
            error = postError;
            return PublishOutcome::failedAfterPublish;
        }
        error.clear();
        return PublishOutcome::success;
    }

    bool createPosixSnapshot(sqlite3* sourceDb,
                             const std::string& databasePath,
                             const int startingVersion,
                             std::string& error,
                             const Hooks* hooks)
    {
        if (sourceDb == nullptr) {
            error = "the profile database is not open";
            return false;
        }
        if (startingVersion < 1 || startingVersion > ProfileSchema::latestVersion()) {
            error = "the starting schema version " + std::to_string(startingVersion) +
                    " is not supported for a pre-upgrade snapshot";
            return false;
        }
        if (sqlite3_get_autocommit(sourceDb) == 0) {
            error = "cannot create a pre-upgrade snapshot during a transaction";
            return false;
        }
        const std::string pathIssue {pathError(databasePath)};
        if (!pathIssue.empty()) {
            error = pathIssue;
            return false;
        }

        const std::string parent {Utils::FileSystem::getParent(databasePath)};
        const std::string directory {parent.empty() ? std::string {"."} : parent};
        const std::string baseName {Utils::FileSystem::getFileName(databasePath)};
        SnapshotFiles files;
        files.targetName = baseName + ".pre-upgrade";
        files.targetPath = databasePath + ".pre-upgrade";
        FdGuard dirFd {-1, "the profile directory"};
        if (!openAnchoredDirectory(databasePath, dirFd, error) ||
            !validateSourcePath(dirFd.get(), baseName, error) ||
            !validateTarget(dirFd.get(), files.targetName, error)) {
            return false;
        }

        FdGuard ownedFd {-1, "the pre-upgrade snapshot file"};
        ProfileTempFile::TemporaryFile temporary;
        if (!copyDatabaseToSnapshot(sourceDb, dirFd.get(), directory, baseName, temporary, ownedFd,
                                    files, error, hooks)) {
            if (!files.tempName.empty())
                removeOwnedTemporary(dirFd.get(), files.tempName, temporary);
            return false;
        }
#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
        if (hooks != nullptr && hooks->beforeVerification)
            hooks->beforeVerification(files.tempPath);
#endif
        if (!validateOwnedPrivateFile(dirFd.get(), files.tempName, temporary,
                                      "the pre-upgrade snapshot copy", error) ||
            !validatePathIdentity(files.tempPath, temporary, "the pre-upgrade snapshot copy",
                                  error)) {
            removeOwnedTemporary(dirFd.get(), files.tempName, temporary);
            return false;
        }
        std::string digestBefore;
        std::string digestAfter;
        if (!fileDigest(ownedFd.get(), digestBefore, error) ||
            !verifyClosedCopy(dirFd.get(), files.tempName, files, temporary, startingVersion,
                              error) ||
            !fileDigest(ownedFd.get(), digestAfter, error)) {
            removeOwnedTemporary(dirFd.get(), files.tempName, temporary);
            return false;
        }
        if (digestAfter != digestBefore) {
            error = "the pre-upgrade snapshot changed during verification";
            removeOwnedTemporary(dirFd.get(), files.tempName, temporary);
            return false;
        }

        const PublishOutcome outcome {
            publishSnapshot(dirFd.get(), files, temporary, ownedFd, digestAfter, error, hooks)};
        if (outcome == PublishOutcome::failedBeforePublish) {
            removeOwnedTemporary(dirFd.get(), files.tempName, temporary);
            std::string closeError;
            if (!ownedFd.closeChecked(closeError, "the pre-upgrade snapshot file")) {
                LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): " << closeError;
            }
            return false;
        }
        temporary.release();
        std::string fileCloseError;
        const bool fileClosed {
            ownedFd.closeChecked(fileCloseError, "the pre-upgrade snapshot file")};
        std::string dirCloseError;
        const bool dirClosed {dirFd.closeChecked(dirCloseError, "the profile directory")};
        if (outcome == PublishOutcome::failedAfterPublish) {
            if (!fileClosed) {
                LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): " << fileCloseError;
            }
            if (!dirClosed) {
                LOG(LogDebug) << "ProfileSnapshot::createPreUpgradeSnapshot(): " << dirCloseError;
            }
            return false;
        }
        if (!fileClosed) {
            error = "the pre-upgrade snapshot was published but its file could not be closed: " +
                    fileCloseError;
            return false;
        }
        if (!dirClosed) {
            error = "the pre-upgrade snapshot was published but the profile directory could not "
                    "be closed: " +
                    dirCloseError;
            return false;
        }
        error.clear();
        return true;
    }
#endif
} // namespace

namespace ProfileSnapshot
{
    bool createPreUpgradeSnapshot(sqlite3* sourceDatabase,
                                  const std::string& databasePath,
                                  int startingVersion,
                                  std::string& error)
    {
        error.clear();
#if defined(_WIN64) || defined(__IOS__) || defined(__ANDROID__)
        (void)sourceDatabase;
        (void)databasePath;
        (void)startingVersion;
        error = "pre-upgrade snapshots are not supported on this platform";
        return false;
#else
        return createPosixSnapshot(sourceDatabase, databasePath, startingVersion, error, nullptr);
#endif
    }

#if defined(ES_DE_PROFILE_SNAPSHOT_TEST_HOOKS)
    bool createPreUpgradeSnapshot(sqlite3* sourceDatabase,
                                  const std::string& databasePath,
                                  int startingVersion,
                                  std::string& error,
                                  const TestHooks* hooks)
    {
        error.clear();
#if defined(_WIN64) || defined(__IOS__) || defined(__ANDROID__)
        (void)sourceDatabase;
        (void)databasePath;
        (void)startingVersion;
        (void)hooks;
        error = "pre-upgrade snapshots are not supported on this platform";
        return false;
#else
        return createPosixSnapshot(sourceDatabase, databasePath, startingVersion, error, hooks);
#endif
    }

#if !defined(_WIN64) && !defined(__IOS__) && !defined(__ANDROID__)
    bool isTrustedSnapshotDirectory(const struct stat& status, const uid_t effectiveUid)
    {
        return trustedSnapshotDirectoryStatus(status, effectiveUid);
    }
#endif
#endif
} // namespace ProfileSnapshot
