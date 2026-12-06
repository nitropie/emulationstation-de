//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  MigrationProfile.cpp
//
//  The zp2.4a per-profile migration and bundle validator. Linux-only for profile-db; every write
//  happens below the inherited staging descriptor.
//

#include "MigrationProfile.h"

#include "MetaData.h"
#include "Settings.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileJson.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileRecordKey.h"
#include "profiles/ProfileSession.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/ProfileStateJson.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/RevisionStore.h"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace
{
    using rapidjson::Value;

    constexpr std::size_t kMaxRequestBytes {64u << 10};
    constexpr std::size_t kMaxReportBytes {1u << 20};
    constexpr std::size_t kMaxMetadataBytes {64u << 10};
    constexpr std::size_t kMaxStateFileBytes {16u << 20};
    constexpr std::size_t kMaxStateTotalBytes {128u << 20};
    constexpr std::size_t kMaxStateEntries {1024};
    constexpr std::size_t kMaxSettingsXmlBytes {1u << 20};
    constexpr std::size_t kMaxPathBytes {4096};
    constexpr const char* kMigrationSummary {"Migrated from Phase 1 files"};
    constexpr RevisionSource kMigrationSource {RevisionSource::migration};
    constexpr const char* kSeedSummary {"Initial profile seed"};

    std::string toHex(const std::string& bytes)
    {
        return ProfileRevision::sha256Hex(bytes);
    }

    bool fail(std::string& error, const std::string& reason)
    {
        error = reason;
        return false;
    }

    bool duplicateKeys(const Value& object, std::string& duplicate)
    {
        std::set<std::string> seen;
        for (Value::ConstMemberIterator member {object.MemberBegin()}; member != object.MemberEnd();
             ++member) {
            const std::string name {member->name.GetString(), member->name.GetStringLength()};
            if (!seen.insert(name).second) {
                duplicate = name;
                return true;
            }
        }
        return false;
    }

    bool exactKeys(const Value& object,
                   std::initializer_list<const char*> required,
                   std::string& error)
    {
        if (!object.IsObject())
            return fail(error, "the object is not a JSON object");
        std::string duplicate;
        if (duplicateKeys(object, duplicate))
            return fail(error, "duplicate key \"" + duplicate + "\"");
        std::set<std::string> allowed;
        for (const char* key : required)
            allowed.insert(key);
        for (Value::ConstMemberIterator member {object.MemberBegin()}; member != object.MemberEnd();
             ++member) {
            const std::string name {member->name.GetString()};
            if (allowed.count(name) == 0)
                return fail(error, "unknown key \"" + name + "\"");
        }
        for (const char* key : required) {
            if (object.FindMember(key) == object.MemberEnd())
                return fail(error, std::string {"missing key \""} + key + "\"");
        }
        return true;
    }

    bool stringMember(const Value& object, const char* name, std::string& value, std::string& error)
    {
        const Value::ConstMemberIterator member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsString())
            return fail(error, std::string {"\""} + name + "\" is not a string");
        value.assign(member->value.GetString(), member->value.GetStringLength());
        return true;
    }

    bool cleanAbsolute(const std::string& path, std::string& error)
    {
        std::string problem;
        std::string noop;
        if (path.empty() || path.front() != '/') {
            problem = "is not absolute";
        }
        else if (path.size() > kMaxPathBytes) {
            problem = "is longer than 4096 bytes";
        }
        else if (path.size() > 1 && path.back() == '/') {
            problem = "has a trailing slash";
        }
        else if (path.find("//") != std::string::npos) {
            problem = "contains //";
        }
        else {
            std::size_t start {1};
            while (start <= path.size() && problem.empty()) {
                const std::size_t slash {path.find('/', start)};
                const std::string component {
                    path.substr(start, slash == std::string::npos ? std::string::npos
                                                                  : slash - start)};
                if (component.empty()) {
                    // A trailing slash is handled above; an interior empty component is "//".
                    break;
                }
                if (component == "." || component == "..")
                    problem = "contains a . or .. component";
                if (slash == std::string::npos)
                    break;
                start = slash + 1;
            }
        }
        if (!problem.empty())
            return fail(error, "the path \"" + path + "\" " + problem);
        return true;
    }

    std::vector<std::string> pathComponents(const std::string& path)
    {
        std::vector<std::string> components;
        std::size_t start {(!path.empty() && path.front() == '/') ? 1 : 0};
        while (start < path.size()) {
            const std::size_t slash {path.find('/', start)};
            if (slash == std::string::npos) {
                components.push_back(path.substr(start));
                break;
            }
            components.push_back(path.substr(start, slash - start));
            start = slash + 1;
        }
        return components;
    }

    std::vector<std::string> relativeComponents(const std::string& path, const std::string& root)
    {
        std::vector<std::string> components;
        if (path.size() <= root.size() + 1 || path.compare(0, root.size(), root) != 0 ||
            path[root.size()] != '/')
            return components;
        return pathComponents(path.substr(root.size() + 1));
    }

    bool validUuid(const std::string& id)
    {
        return ProfileSession::isUuidV4(id);
    }

    bool validCreatedAt(const std::string& text)
    {
        if (text.size() != 20 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
            text[13] != ':' || text[16] != ':' || text[19] != 'Z')
            return false;
        for (std::size_t index : {0, 1, 2, 3, 5, 6, 8, 9, 11, 12, 14, 15, 17, 18}) {
            if (text[index] < '0' || text[index] > '9')
                return false;
        }
        const int year {std::stoi(text.substr(0, 4))};
        const int month {std::stoi(text.substr(5, 2))};
        const int day {std::stoi(text.substr(8, 2))};
        const int hour {std::stoi(text.substr(11, 2))};
        const int minute {std::stoi(text.substr(14, 2))};
        const int second {std::stoi(text.substr(17, 2))};
        if (year < 1970 || month < 1 || month > 12 || hour > 23 || minute > 59 || second > 59)
            return false;
        static const int days[12] {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        int maxDay {days[month - 1]};
        if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0))
            maxDay = 29;
        return day >= 1 && day <= maxDay;
    }

    std::string compactTimestamp(const std::string& createdAt)
    {
        std::string compact;
        for (const char character : createdAt) {
            if (character != '-' && character != ':' && character != 'Z')
                compact.push_back(character);
        }
        return compact;
    }

    struct CwdGuard {
        explicit CwdGuard(int fd) : mFd(fd) {}
        ~CwdGuard()
        {
            if (mFd >= 0) {
                ::fchdir(mFd);
                ::close(mFd);
            }
        }
        int mFd;
    };

    struct RequestClock final : public ProfileState::Clock {
        explicit RequestClock(std::string value) : compact(std::move(value)) {}
        std::string compact;
        std::string utcTimestamp() override { return compact; }
    };

    struct ReasonList {
        std::vector<std::string> reasons;
        void add(const std::string& text) { reasons.push_back(text); }
    };

    struct InputRecord {
        std::string path;
        std::string sha256;
        long long size {0};
    };

    struct Warning {
        std::string file;
        std::string key;
        std::string reason;
    };

    struct Request {
        std::string profileId;
        std::string profilesRoot;
        std::string metadataPath;
        std::string appdataPath;
        std::string databasePath;
        std::string bundlePath;
        std::string createdAt;
    };

    bool parseRequest(const std::string& bytes, Request& request, std::string& error)
    {
        rapidjson::Document document;
        if (document.Parse(bytes.c_str(), bytes.size()).HasParseError())
            return fail(error, "the request is not valid JSON");
        if (!exactKeys(document,
                        {"schema", "version", "profileId", "profilesRoot", "metadataPath",
                         "appdataPath", "databasePath", "bundlePath", "createdAt"},
                        error))
            return false;
        std::string schema;
        if (!stringMember(document, "schema", schema, error))
            return false;
        if (schema != "nitropie.profile-db-request")
            return fail(error, "the request schema is not nitropie.profile-db-request");
        const Value& version {document["version"]};
        if (!version.IsInt() || version.GetInt() != 1)
            return fail(error, "the request version is not 1");

        const std::pair<const char*, std::string*> fields[] {
            {"profileId", &request.profileId},
            {"profilesRoot", &request.profilesRoot},
            {"metadataPath", &request.metadataPath},
            {"appdataPath", &request.appdataPath},
            {"databasePath", &request.databasePath},
            {"bundlePath", &request.bundlePath},
            {"createdAt", &request.createdAt},
        };
        for (const auto& field : fields) {
            if (!stringMember(document, field.first, *field.second, error))
                return false;
        }

        if (!validUuid(request.profileId))
            return fail(error, "profileId is not a canonical lowercase UUIDv4");
        for (const std::string* path :
             {&request.profilesRoot, &request.metadataPath, &request.appdataPath,
              &request.databasePath, &request.bundlePath}) {
            if (!cleanAbsolute(*path, error))
                return false;
        }
        const std::string expectedMetadata {request.profilesRoot + "/" + request.profileId +
                                            "/profile.json"};
        const std::string expectedDatabase {request.profilesRoot + "/" + request.profileId +
                                            "/profile.db"};
        if (request.metadataPath != expectedMetadata)
            return fail(error, "metadataPath is not <profilesRoot>/<profileId>/profile.json");
        if (request.databasePath != expectedDatabase)
            return fail(error, "databasePath is not <profilesRoot>/<profileId>/profile.db");
        const std::string profileDir {request.profilesRoot + "/" + request.profileId};
        if (relativeComponents(request.appdataPath, profileDir).empty())
            return fail(error, "appdataPath is not strictly below <profilesRoot>/<profileId>/");
        if (!validCreatedAt(request.createdAt))
            return fail(error, "createdAt is not a valid YYYY-MM-DDTHH:MM:SSZ timestamp");
        error.clear();
        return true;
    }

    // ------------------------------------------------------------------ file and fd helpers

    bool readAll(int fd, std::size_t cap, std::string& bytes, std::string& error)
    {
        bytes.clear();
        char buffer[4096];
        while (true) {
            const ssize_t count {::read(fd, buffer, sizeof(buffer))};
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                return fail(error, "cannot read the file");
            }
            if (count == 0)
                break;
            bytes.append(buffer, static_cast<std::size_t>(count));
            if (bytes.size() > cap)
                return fail(error, "the file is larger than the cap");
        }
        error.clear();
        return true;
    }

    // Opens a name relative to a directory fd as a regular file: O_PATH | O_NOFOLLOW, fstat, then
    // reopen through /proc/self/fd and verify dev/ino. Returns 0 for success, 1 for absent (only
    // when `optional`), -1 for a refusal.
    int readRegularAt(int dirFd,
                      const std::string& name,
                      std::size_t cap,
                      bool optional,
                      std::string& bytes,
                      std::string& error)
    {
        const int pathFd {::openat(dirFd, name.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC)};
        if (pathFd < 0) {
            if (errno == ENOENT && optional)
                return 1;
            error = "cannot open \"" + name + "\": " + std::strerror(errno);
            return -1;
        }
        struct stat pathInfo {};
        if (::fstat(pathFd, &pathInfo) != 0 || !S_ISREG(pathInfo.st_mode)) {
            ::close(pathFd);
            error = "\"" + name + "\" is not a regular file";
            return -1;
        }
        if (static_cast<std::size_t>(pathInfo.st_size) > cap) {
            ::close(pathFd);
            error = "\"" + name + "\" is larger than the " + std::to_string(cap) + "-byte cap";
            return -1;
        }
        const std::string procPath {"/proc/self/fd/" + std::to_string(pathFd)};
        const int readFd {::open(procPath.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
        if (readFd < 0) {
            ::close(pathFd);
            error = "cannot reopen \"" + name + "\": " + std::strerror(errno);
            return -1;
        }
        struct stat readInfo {};
        const bool same {::fstat(readFd, &readInfo) == 0 && readInfo.st_dev == pathInfo.st_dev &&
                         readInfo.st_ino == pathInfo.st_ino};
        ::close(pathFd);
        if (!same) {
            ::close(readFd);
            error = "\"" + name + "\" changed while opening";
            return -1;
        }
        const bool read {readAll(readFd, cap, bytes, error)};
        ::close(readFd);
        return read ? 0 : -1;
    }

    constexpr int kAbsent {-2};

    // Opens a directory chain below baseFd without following any symlink. Returns -1 on refusal,
    // an fd on success and kAbsent when an optional final directory is absent.
    int openDirChain(int baseFd,
                     const std::vector<std::string>& components,
                     bool optionalFinal,
                     std::string& error)
    {
        int current {::dup(baseFd)};
        if (current < 0)
            return fail(error, "cannot duplicate a directory fd") ? 0 : -1;
        for (std::size_t index {0}; index < components.size(); ++index) {
            const std::string& name {components[index]};
            if (name.empty() || name == "." || name == "..") {
                ::close(current);
                error = "invalid path component \"" + name + "\"";
                return -1;
            }
            const bool last {index + 1 == components.size()};
            const int next {::openat(current, name.c_str(),
                                     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
            if (next < 0) {
                const bool absent {errno == ENOENT && last && optionalFinal};
                ::close(current);
                if (absent)
                    return kAbsent;
                error = "cannot open directory \"" + name + "\": " + std::strerror(errno);
                return -1;
            }
            ::close(current);
            current = next;
        }
        return current;
    }

    bool readFollowAbs(const std::string& path,
                       std::size_t cap,
                       std::string& bytes,
                       std::string& error)
    {
        const int fd {::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
        if (fd < 0)
            return fail(error, "cannot open \"" + path + "\": " + std::strerror(errno));
        struct stat info {};
        if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
            ::close(fd);
            return fail(error, "\"" + path + "\" is not a regular file");
        }
        if (static_cast<std::size_t>(info.st_size) > cap) {
            ::close(fd);
            return fail(error, "\"" + path + "\" is larger than the cap");
        }
        const bool read {readAll(fd, cap, bytes, error)};
        ::close(fd);
        return read;
    }

    bool readRegularAbs(const std::string& path,
                        std::size_t cap,
                        bool optional,
                        std::string& bytes,
                        std::string& error)
    {
        const std::string parent {path.substr(0, path.rfind('/'))};
        const std::string name {path.substr(path.rfind('/') + 1)};
        const int parentFd {::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
        if (parentFd < 0)
            return fail(error, "cannot open \"" + parent + "\": " + std::strerror(errno));
        const int status {readRegularAt(parentFd, name, cap, optional, bytes, error)};
        ::close(parentFd);
        return status == 0;
    }

    int tracingOpenAt(const MigrationProfile::Hooks& hooks,
                      int dirfd,
                      const char* path,
                      int flags,
                      mode_t mode = 0);
    int tracingFstatAt(const MigrationProfile::Hooks& hooks,
                       int dirfd,
                       const char* path,
                       struct stat* info,
                       int flags);
    int tracingRenameAt(const MigrationProfile::Hooks& hooks,
                        int olddirfd,
                        const char* oldpath,
                        int newdirfd,
                        const char* newpath);

    bool entryExists(int dirFd,
                     const std::string& name,
                     bool& exists,
                     const MigrationProfile::Hooks* hooks = nullptr)
    {
        struct stat info {};
        const int status {hooks != nullptr
                              ? tracingFstatAt(*hooks, dirFd, name.c_str(), &info,
                                               AT_SYMLINK_NOFOLLOW)
                              : ::fstatat(dirFd, name.c_str(), &info, AT_SYMLINK_NOFOLLOW)};
        if (status == 0) {
            exists = true;
            return true;
        }
        if (errno == ENOENT) {
            exists = false;
            return true;
        }
        exists = false;
        return false;
    }

    bool sameInode(const struct stat& left, const struct stat& right)
    {
        return left.st_dev == right.st_dev && left.st_ino == right.st_ino;
    }

    int tracingOpenAt(const MigrationProfile::Hooks& hooks,
                      int dirfd,
                      const char* path,
                      int flags,
                      mode_t mode)
    {
        if (hooks.pathCall)
            hooks.pathCall("openat", dirfd, path);
        return ::openat(dirfd, path, flags, mode);
    }

    int tracingFstatAt(const MigrationProfile::Hooks& hooks,
                       int dirfd,
                       const char* path,
                       struct stat* info,
                       int flags)
    {
        if (hooks.pathCall)
            hooks.pathCall("fstatat", dirfd, path);
        return ::fstatat(dirfd, path, info, flags);
    }

    int tracingRenameAt(const MigrationProfile::Hooks& hooks,
                        int olddirfd,
                        const char* oldpath,
                        int newdirfd,
                        const char* newpath)
    {
        if (hooks.pathCall) {
            hooks.pathCall("renameat-old", olddirfd, oldpath);
            hooks.pathCall("renameat-new", newdirfd, newpath);
        }
        return ::renameat(olddirfd, oldpath, newdirfd, newpath);
    }

    bool fsyncFd(int fd)
    {
        return ::fsync(fd) == 0;
    }

    // ------------------------------------------------------------------ report

    struct Report {
        std::string result {"refused"};
        int exitCode {2};
        std::vector<std::string> reasons;
        std::vector<InputRecord> inputs;
        std::map<std::string, long long> rows;
        std::map<std::string, long long> revisions;
        std::vector<Warning> warnings;
    };

    std::string reportJson(Report report)
    {
        auto build = [&report]() {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer {buffer};
            writer.StartObject();
            writer.Key("schema");
            writer.String("nitropie.profile-db-report");
            writer.Key("version");
            writer.Int(1);
            writer.Key("result");
            writer.String(report.result.c_str());
            writer.Key("exitCode");
            writer.Int(report.exitCode);
            writer.Key("reasons");
            writer.StartArray();
            for (const std::string& reason : report.reasons)
                writer.String(reason.c_str());
            writer.EndArray();
            writer.Key("inputs");
            writer.StartArray();
            for (const InputRecord& input : report.inputs) {
                writer.StartObject();
                writer.Key("path");
                writer.String(input.path.c_str());
                writer.Key("sha256");
                writer.String(input.sha256.c_str());
                writer.Key("size");
                writer.Int64(input.size);
                writer.EndObject();
            }
            writer.EndArray();
            writer.Key("counts");
            writer.StartObject();
            writer.Key("rows");
            writer.StartObject();
            for (const auto& row : report.rows) {
                writer.Key(row.first.c_str());
                writer.Int64(row.second);
            }
            writer.EndObject();
            writer.Key("revisions");
            writer.StartObject();
            for (const auto& scope : report.revisions) {
                writer.Key(scope.first.c_str());
                writer.Int64(scope.second);
            }
            writer.EndObject();
            writer.EndObject();
            writer.Key("warnings");
            writer.StartArray();
            for (const Warning& warning : report.warnings) {
                writer.StartObject();
                writer.Key("file");
                writer.String(warning.file.c_str());
                writer.Key("key");
                writer.String(warning.key.c_str());
                writer.Key("reason");
                writer.String(warning.reason.c_str());
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return std::string {buffer.GetString(), buffer.GetSize()};
        };

        std::string json {build()};
        bool truncated {false};
        // Drop warnings in halves (then reasons) so a large warning set costs O(log n) rebuilds.
        while (json.size() > kMaxReportBytes) {
            truncated = true;
            if (!report.warnings.empty())
                report.warnings.resize(report.warnings.size() / 2);
            else if (!report.reasons.empty())
                report.reasons.resize(report.reasons.size() / 2);
            else
                break;
            json = build();
        }
        if (truncated) {
            // Insert the truncated flag before the closing brace.
            json.insert(json.size() - 1, ",\"truncated\":true");
        }
        return json;
    }

    // Writes report.json with O_EXCL, 0600, fsync. Returns false with a reason on failure.
    bool writeReport(int stagingFd,
                     const Report& report,
                     const MigrationProfile::Hooks& hooks,
                     std::string& error)
    {
        const std::string json {reportJson(report)};
        const int fd {tracingOpenAt(hooks, stagingFd, "report.json",
                                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                                    0600)};
        if (fd < 0)
            return fail(error, std::string {"cannot create report.json: "} + std::strerror(errno));
        std::size_t written {0};
        while (written < json.size()) {
            const ssize_t count {::write(fd, json.data() + written, json.size() - written)};
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                ::close(fd);
                return fail(error, std::string {"cannot write report.json: "} +
                                       std::strerror(errno));
            }
            written += static_cast<std::size_t>(count);
        }
        ::fchmod(fd, 0600);
        const bool synced {::fsync(fd) == 0};
        ::close(fd);
        if (!synced)
            return fail(error, "cannot fsync report.json");
        if (hooks.orderLog)
            hooks.orderLog("report-fsync");
        error.clear();
        return true;
    }

    bool fsyncStaging(int stagingFd, const MigrationProfile::Hooks& hooks)
    {
        if (!fsyncFd(stagingFd))
            return false;
        if (hooks.orderLog)
            hooks.orderLog("dir-fsync");
        return true;
    }

    void printReasons(const std::vector<std::string>& reasons)
    {
        for (const std::string& reason : reasons)
            std::fprintf(stderr, "es-de-migration: %s\n", reason.c_str());
    }

    // ------------------------------------------------------------------ staging and request

    bool checkStagingFd(int stagingFd, std::string& error)
    {
        struct stat info {};
        if (::fstat(stagingFd, &info) != 0 || !S_ISDIR(info.st_mode))
            return fail(error, "the staging fd is not a directory");
        if (info.st_uid != ::geteuid())
            return fail(error, "the staging directory is not owned by the effective user");
        if ((info.st_mode & (S_IWGRP | S_IWOTH)) != 0)
            return fail(error, "the staging directory is group- or world-writable");
        error.clear();
        return true;
    }

    bool validRequestName(const std::string& name, std::string& error)
    {
        if (name.empty() || name == "." || name.find('/') != std::string::npos ||
            name == "..")
            return fail(error, "the request name is not a bare file name");
        error.clear();
        return true;
    }

    // The staging precondition: exactly the request file, nothing else.
    bool stagingHoldsOnlyRequest(int stagingFd, const std::string& name, std::string& error)
    {
        const int dupFd {::dup(stagingFd)};
        if (dupFd < 0)
            return fail(error, "cannot inspect the staging directory");
        DIR* dir {::fdopendir(dupFd)};
        if (dir == nullptr) {
            ::close(dupFd);
            return fail(error, "cannot inspect the staging directory");
        }
        std::vector<std::string> entries;
        while (const dirent* entry = ::readdir(dir)) {
            const std::string entryName {entry->d_name};
            if (entryName == "." || entryName == "..")
                continue;
            entries.push_back(entryName);
        }
        ::closedir(dir);
        if (entries.size() != 1 || entries.front() != name) {
            std::string listed;
            for (const std::string& entry : entries)
                listed += (listed.empty() ? "" : ", ") + entry;
            return fail(error, "the staging directory must contain exactly the request file, "
                               "found: " + listed);
        }
        struct stat info {};
        if (::fstatat(stagingFd, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0 ||
            !S_ISREG(info.st_mode))
            return fail(error, "the request is not a regular file");
        error.clear();
        return true;
    }

    bool readRequest(int stagingFd, const std::string& name, std::string& bytes, std::string& error)
    {
        const int fd {::openat(stagingFd, name.c_str(),
                               O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
        if (fd < 0)
            return fail(error, "cannot open the request: " + std::string {std::strerror(errno)});
        struct stat info {};
        if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
            ::close(fd);
            return fail(error, "the request is not a regular file");
        }
        if (static_cast<std::size_t>(info.st_size) > kMaxRequestBytes) {
            ::close(fd);
            return fail(error, "the request is larger than the 64 KiB cap");
        }
        const bool read {readAll(fd, kMaxRequestBytes, bytes, error)};
        ::close(fd);
        return read;
    }

    // ------------------------------------------------------------------ Phase 1 metadata reader

    struct Metadata {
        std::string displayName;
        std::string avatar;
        bool present {false};
        std::string warning;
        std::string avatarWarning;
    };

    bool readMetadataJson(const std::string& bytes, const std::string& profileId,
                          Metadata& metadata, std::string& error)
    {
        rapidjson::Document document;
        if (!ProfileJson::parseObject(bytes, document, error))
            return false;
        std::string duplicate;
        if (ProfileJson::hasDuplicateKeys(document, duplicate))
            return fail(error, "duplicate key \"" + duplicate + "\"");
        if (!exactKeys(document, {"schema", "version", "id", "displayName", "avatar"}, error))
            return false;
        std::string schema;
        if (!stringMember(document, "schema", schema, error))
            return false;
        if (schema != "nitropie.profile")
            return fail(error, "the schema is not \"nitropie.profile\"");
        const Value& version {document["version"]};
        if (!version.IsInt() || version.GetInt() != 1)
            return fail(error, "the version is not 1");
        std::string id;
        if (!stringMember(document, "id", id, error))
            return false;
        if (id != profileId)
            return fail(error, "the id \"" + id + "\" does not match the profile directory \"" +
                                   profileId + "\"");
        if (!stringMember(document, "displayName", metadata.displayName, error) ||
            !stringMember(document, "avatar", metadata.avatar, error))
            return false;
        metadata.present = true;
        // The Phase 1 reader reported name and avatar problems but kept the values; a migration
        // keeps them the same way and lists them as warnings.
        bool control {false};
        std::size_t points {0};
        for (const unsigned char character : metadata.displayName) {
            if ((character & 0xC0) != 0x80)
                ++points;
            if (character < 0x20 || character == 0x7F)
                control = true;
        }
        if (points < 1 || points > 32 || control)
            metadata.warning = "the display name is not 1 to 32 printable characters";
        if (!ProfileAvatars::isAvatarId(metadata.avatar))
            metadata.avatarWarning = "the avatar is not a known avatar id";
        error.clear();
        return true;
    }

    // ------------------------------------------------------------------ conversion expectations

    struct ExpectedRecord {
        std::string system;
        ProfileRecordType type {ProfileRecordType::game};
        std::string path;
        // Personal values after applyJsonFields.
        std::map<std::string, std::string> values;
    };

    struct ExpectedSystemPrefs {
        std::string system;
        bool hasAlternative {false};
        std::string alternative;
        bool hasLaunch {false};
        bool launch {true};
    };

    struct Expectations {
        Metadata metadata;
        bool seedOnly {false};
        std::vector<ExpectedRecord> records;
        std::vector<ExpectedSystemPrefs> systems;
        bool hasUi {false};
        std::string uiPayload;
        std::string uiSettingsXmlPath;
        bool settingsXmlPresent {false};
    };

    // ------------------------------------------------------------------ profile-db

    struct ProfileDbRun {
        Request request;
        ProfileSettings::Bundle bundle;
        Expectations expected;
        Report report;
        std::vector<InputRecord>& inputs {report.inputs};
        std::vector<Warning>& warnings {report.warnings};
        ReasonList refusals;
    };

    void collectUnrepresentable(const ProfileState::JsonDocument& document,
                                const std::string& file,
                                std::vector<Warning>& warnings,
                                ReasonList& refusals)
    {
        for (const ProfileState::JsonField& field : document.extraPreferences) {
            refusals.add(file + ": system preference \"" + field.key + "\" is not representable");
        }
        for (const ProfileState::JsonField& field : document.extraTop) {
            refusals.add(file + ": top-level key \"" + field.key + "\" is not representable");
        }
        for (const ProfileState::JsonEntry& entry : document.entries) {
            const std::string record {entry.path};
            if (!entry.keyValid)
                refusals.add(file + ": record \"" + record + "\" has an invalid key");
            for (const ProfileState::JsonField& extra : entry.extraKeys)
                refusals.add(file + ": record \"" + record + "\" has unrepresentable key \"" +
                             extra.key + "\"");
            for (const ProfileState::JsonField& field : entry.fields) {
                if (!field.typeValid)
                    refusals.add(file + ": record \"" + record + "\" field \"" + field.key +
                                 "\" has a type mismatch");
            }
        }
        (void)warnings;
    }

    bool addInput(ProfileDbRun& run,
                  const std::string& path,
                  const std::string& bytes,
                  std::string& error)
    {
        run.inputs.push_back({path, toHex(bytes), static_cast<long long>(bytes.size())});
        error.clear();
        return true;
    }

    std::string joinReason(const std::vector<std::string>& reasons)
    {
        std::string joined;
        for (const std::string& reason : reasons)
            joined += (joined.empty() ? "" : "; ") + reason;
        return joined;
    }
} // namespace

// -------------------------------------------------------------------------------------------------
// Public entry points.

bool MigrationProfile::platformSupported()
{
#if defined(__linux__)
    return true;
#else
    return false;
#endif
}

const char* MigrationProfile::helpText()
{
    return
        "usage: es-de-migration <command> [options]\n"
        "\n"
        "Commands:\n"
        "  split --staging-fd N --request REL\n"
        "  verify --staging-fd N --request REL\n"
        "  merge --staging-fd N --request REL\n"
        "  verify-merge --staging-fd N --request REL\n"
        "  profile-db --staging-fd N --request NAME    (Linux only, staging only)\n"
        "  validate-bundle --bundle ABS [--catalog ABS]   (read-only)\n"
        "\n"
        "profile-db exit codes (the boundary is whether profile.db was ever created):\n"
        "  0  profile.db built, verified, checkpointed, no sidecars; profile.db + report.json\n"
        "  2  REFUSED before profile.db was created; report.json when the staging fd is valid\n"
        "     and staging held only the request, otherwise stderr only; never a profile.db\n"
        "  1  profile.db was created, then a later step failed; profile.db.failed (and\n"
        "     <sidecar>.failed) + report.json\n"
        "\n"
        "validate-bundle exit codes:\n"
        "  0  bundle valid (and, with --catalog, ids match exactly)\n"
        "  1  both documents well-formed and valid but their profile id sets differ\n"
        "  2  refused: bad arguments, unreadable/oversized input, malformed JSON, schema or\n"
        "     version mismatch, or any other validation failure\n"
        "\n"
        "The tool prepares; the caller publishes. profile-db fsyncs profile.db and report.json\n"
        "(mode 0600) and the staging directory, then exits. Publication is a no-replace rename by\n"
        "the caller under its lock; stale staging and evidence directories are cleaned only by the\n"
        "caller. See bad-penguin-zp2.4 / zp2.4c.\n";
}

int MigrationProfile::runValidateBundle(const std::string& bundlePath,
                                        const std::string& catalogPath)
{
    std::string bytes;
    std::string error;
    if (!ProfileSettings::readFile(bundlePath, bytes, error)) {
        std::fprintf(stderr, "es-de-migration: %s\n", error.c_str());
        return 2;
    }
    ProfileSettings::Bundle bundle;
    if (!ProfileSettings::parse(bytes, "", bundle, error)) {
        // The bundle has no selected profile here; parse validates every profile. Re-parse the
        // structure directly with a profile-independent walk is not available, so use the first
        // profile id from the document.
        rapidjson::Document document;
        document.Parse(bytes.c_str(), bytes.size());
        std::string firstId;
        if (document.IsObject()) {
            const Value::ConstMemberIterator profiles {document.FindMember("profiles")};
            if (profiles != document.MemberEnd() && profiles->value.IsArray() &&
                !profiles->value.Empty() && profiles->value[0].IsObject()) {
                const Value::ConstMemberIterator id {profiles->value[0].FindMember("id")};
                if (id != profiles->value[0].MemberEnd() && id->value.IsString())
                    firstId = id->value.GetString();
            }
        }
        if (firstId.empty() || !ProfileSettings::parse(bytes, firstId, bundle, error)) {
            std::fprintf(stderr, "es-de-migration: %s\n", error.c_str());
            return 2;
        }
    }

    if (catalogPath.empty())
        return 0;

    std::string catalogBytes;
    if (!readFollowAbs(catalogPath, 1u << 20, catalogBytes, error)) {
        std::fprintf(stderr, "es-de-migration: %s\n", error.c_str());
        return 2;
    }
    ProfileSession::Catalog catalog;
    if (!ProfileSession::readCatalog(catalogBytes, catalog, error)) {
        std::fprintf(stderr, "es-de-migration: %s\n", error.c_str());
        return 2;
    }

    rapidjson::Document document;
    document.Parse(bytes.c_str(), bytes.size());
    std::set<std::string> bundleIds;
    const Value::ConstMemberIterator profiles {document.FindMember("profiles")};
    if (profiles != document.MemberEnd() && profiles->value.IsArray()) {
        for (const Value& profile : profiles->value.GetArray()) {
            const Value::ConstMemberIterator id {profile.FindMember("id")};
            if (id != profile.MemberEnd() && id->value.IsString())
                bundleIds.insert(id->value.GetString());
        }
    }
    std::set<std::string> catalogIds;
    for (const ProfileSession::CatalogEntry& entry : catalog.profiles)
        catalogIds.insert(entry.id);
    if (bundleIds != catalogIds) {
        std::fprintf(stderr,
                     "es-de-migration: the catalog and bundle profile id sets differ\n");
        return 1;
    }
    return 0;
}

int MigrationProfile::runProfileDb(int stagingFd, const std::string& requestName,
                                   const Hooks& hooks)
{
    if (!platformSupported()) {
        std::fprintf(stderr, "es-de-migration: unsupported platform\n");
        return 2;
    }

    ProfileDbRun run;
    std::string error;
    const bool fdValid {checkStagingFd(stagingFd, error)};
    if (!fdValid) {
        std::fprintf(stderr, "es-de-migration: %s\n", error.c_str());
        return 2;
    }
    if (!validRequestName(requestName, error)) {
        std::fprintf(stderr, "es-de-migration: %s\n", error.c_str());
        return 2;
    }
    if (!stagingHoldsOnlyRequest(stagingFd, requestName, error)) {
        std::fprintf(stderr, "es-de-migration: %s\n", error.c_str());
        return 2;
    }
    bool preconditionHolds {true};
    auto refuse = [&](const std::string& reason) {
        run.refusals.add(reason);
    };

    std::string requestBytes;
    if (!readRequest(stagingFd, requestName, requestBytes, error)) {
        refuse(error);
    }
    else {
        addInput(run, requestName, requestBytes, error);
        if (!parseRequest(requestBytes, run.request, error))
            refuse(error);
    }

    std::string bundleBytes;
    bool bundleOk {false};
    if (run.refusals.reasons.empty()) {
        if (!ProfileSettings::readFile(run.request.bundlePath, bundleBytes, error)) {
            refuse(error);
        }
        else if (!ProfileSettings::parse(bundleBytes, run.request.profileId, run.bundle, error)) {
            refuse(error);
        }
        else {
            bundleOk = true;
            addInput(run, run.request.bundlePath, bundleBytes, error);
        }
    }

    // Phase 1 profile directory chain.
    int rootFd {-1};
    int profileFd {-1};
    if (run.refusals.reasons.empty()) {
        rootFd = ::open(run.request.profilesRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (rootFd < 0) {
            refuse("cannot open profilesRoot: " + std::string {std::strerror(errno)});
        }
        else {
            profileFd = ::openat(rootFd, run.request.profileId.c_str(),
                                 O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (profileFd < 0)
                refuse("cannot open the profile directory: " + std::string {std::strerror(errno)});
        }
    }

    bool databaseExists {false};
    if (run.refusals.reasons.empty()) {
        if (!entryExists(profileFd, "profile.db", databaseExists))
            refuse("cannot check databasePath");
        else if (databaseExists)
            refuse("databasePath already exists");
    }

    // Metadata / seed decision.
    bool metadataPresent {false};
    bool metadataBackup {false};
    bool stateDirPresent {false};
    bool settingsPresent {false};
    if (run.refusals.reasons.empty()) {
        std::string metadataBytes;
        const int status {readRegularAt(profileFd, "profile.json", kMaxMetadataBytes, true,
                                        metadataBytes, error)};
        if (status < 0)
            refuse(error);
        else if (status == 0) {
            metadataPresent = true;
            if (!readMetadataJson(metadataBytes, run.request.profileId, run.expected.metadata,
                                  error)) {
                refuse("profile.json: " + error);
                bool corruptBackup {false};
                if (entryExists(profileFd, "profile.json.bak", corruptBackup) &&
                    corruptBackup)
                    refuse("profile.json is corrupt but a backup exists; the converter never "
                           "reads .bak data");
            }
            else {
                addInput(run, run.request.metadataPath, metadataBytes, error);
                if (!run.expected.metadata.warning.empty())
                    run.warnings.push_back({"profile.json", "displayName",
                                            run.expected.metadata.warning});
                if (!run.expected.metadata.avatarWarning.empty())
                    run.warnings.push_back({"profile.json", "avatar",
                                            run.expected.metadata.avatarWarning});
            }
        }
        if (run.refusals.reasons.empty() && !metadataPresent) {
            if (!entryExists(profileFd, "profile.json.bak", metadataBackup))
                refuse("cannot check profile.json.bak");
            else if (metadataBackup)
                refuse("profile.json is missing but a backup exists at profile.json.bak; the "
                       "converter never reads .bak data");
        }
    }

    // appdata subtree: state and settings.
    int appdataFd {-1};
    if (run.refusals.reasons.empty()) {
        const std::string profileDir {run.request.profilesRoot + "/" + run.request.profileId};
        const std::vector<std::string> appdataComponents {
            relativeComponents(run.request.appdataPath, profileDir)};
        const int opened {openDirChain(profileFd, appdataComponents, true, error)};
        if (opened == kAbsent)
            appdataFd = -1;
        else if (opened < 0)
            refuse(error);
        else
            appdataFd = opened;
    }

    std::vector<std::string> stateEntries;
    int stateFd {-1};
    if (run.refusals.reasons.empty() && appdataFd >= 0) {
        std::vector<std::string> components {"profile-state"};
        const int opened {openDirChain(appdataFd, components, true, error)};
        if (opened == kAbsent) {
            stateFd = -1;
        }
        else if (opened < 0) {
            refuse(error);
        }
        else {
            stateFd = opened;
            stateDirPresent = true;
        }
    }
    if (run.refusals.reasons.empty() && stateFd >= 0) {
        const int dupFd {::dup(stateFd)};
        DIR* dir {dupFd >= 0 ? ::fdopendir(dupFd) : nullptr};
        if (dir == nullptr)
            refuse("cannot enumerate profile-state");
        else {
            std::size_t count {0};
            while (const dirent* entry = ::readdir(dir)) {
                const std::string name {entry->d_name};
                if (name == "." || name == "..")
                    continue;
                ++count;
                if (count > kMaxStateEntries) {
                    refuse("profile-state has more than 1024 entries");
                    break;
                }
                struct stat info {};
                if (::fstatat(stateFd, name.c_str(), &info, AT_SYMLINK_NOFOLLOW) != 0 ||
                    !S_ISREG(info.st_mode)) {
                    refuse("profile-state/" + name + " is not a regular file");
                    continue;
                }
                stateEntries.push_back(name);
            }
            ::closedir(dir);
        }
    }
    // The state files themselves.
    if (run.refusals.reasons.empty() && stateFd >= 0) {
        std::size_t total {0};
        std::set<std::string> primaries;
        std::set<std::string> backups;
        for (const std::string& name : stateEntries) {
            if (name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0)
                primaries.insert(name);
            else if (name.size() > 9 &&
                     name.compare(name.size() - 9, 9, ".json.bak") == 0)
                backups.insert(name);
            else
                run.warnings.push_back({"profile-state/" + name, "", "ignored non-state file"});
        }
        for (const std::string& name : primaries) {
            const std::string system {name.substr(0, name.size() - 5)};
            std::string bytes;
            const int status {readRegularAt(stateFd, name, kMaxStateFileBytes, false, bytes, error)};
            if (status < 0) {
                refuse("profile-state/" + name + ": " + error);
                continue;
            }
            total += bytes.size();
            if (total > kMaxStateTotalBytes) {
                refuse("profile-state total exceeds the 128 MiB cap");
                break;
            }
            addInput(run, run.request.appdataPath + "/profile-state/" + name, bytes, error);
            ProfileState::JsonDocument document;
            const ProfileState::LoadResult result {
                ProfileState::loadDocument(bytes, system, document, error)};
            if (result == ProfileState::LoadResult::invalid) {
                refuse("profile-state/" + name + ": " + error);
                if (backups.count(name + ".bak"))
                    refuse("profile-state/" + name +
                           " is corrupt but a backup exists; the converter never reads .bak data");
                continue;
            }
            if (result == ProfileState::LoadResult::empty)
                continue;
            if (document.unresolved) {
                refuse("profile-state/" + name + " was written by a newer version");
                continue;
            }
            collectUnrepresentable(document, "profile-state/" + name, run.warnings,
                                   run.refusals);
            if (!run.refusals.reasons.empty())
                continue;
            if (document.hasAlternativeEmulator && document.alternativeEmulatorValid) {
                ExpectedSystemPrefs prefs;
                prefs.system = system;
                prefs.hasAlternative = true;
                prefs.alternative = document.alternativeEmulator;
                run.expected.systems.push_back(prefs);
            }
            if (document.hasLaunchOnOtherScreen && document.launchOnOtherScreenValid) {
                if (run.expected.systems.empty() ||
                    run.expected.systems.back().system != system) {
                    ExpectedSystemPrefs prefs;
                    prefs.system = system;
                    run.expected.systems.push_back(prefs);
                }
                run.expected.systems.back().hasLaunch = true;
                run.expected.systems.back().launch = document.launchOnOtherScreen;
            }
            for (const ProfileState::JsonEntry& entry : document.entries) {
                const std::optional<ProfileRecordKey> key {
                    ProfileRecordKey::fromPath(system, entry.type, entry.path)};
                if (!key) {
                    refuse("profile-state/" + name + ": record \"" + entry.path +
                           "\" has an invalid key");
                    continue;
                }
                ExpectedRecord record;
                record.system = system;
                record.type = entry.type;
                record.path = entry.path;
                MetaDataList metadata {entry.type == ProfileRecordType::game ? GAME_METADATA
                                                                            : FOLDER_METADATA};
                ProfileState::applyJsonFields(entry, metadata);
                for (const MetaDataDecl& decl : metadata.getMDD()) {
                    if (isPersonalMetadata(decl))
                        record.values[decl.key] = metadata.get(decl.key);
                }
                run.expected.records.push_back(std::move(record));
            }
        }
        // The backup rule: a primary missing while a .bak exists refuses.
        for (const std::string& backup : backups) {
            const std::string primary {backup.substr(0, backup.size() - 4)};
            if (primaries.count(primary) == 0)
                refuse("profile-state/" + primary +
                       " is missing but a backup exists; the converter never reads .bak data");
        }
    }

    // Settings XML.
    std::vector<Settings::XmlEntry> xmlEntries;
    if (run.refusals.reasons.empty() && appdataFd >= 0) {
        int settingsFd {openDirChain(appdataFd, {"settings"}, true, error)};
        if (settingsFd == kAbsent)
            settingsFd = -1;
        else if (settingsFd < 0)
            refuse(error);
        else {
            std::string xmlBytes;
            const int status {readRegularAt(settingsFd, "es_settings.xml", kMaxSettingsXmlBytes,
                                            true, xmlBytes, error)};
            if (status < 0)
                refuse(error);
            else if (status == 0) {
                settingsPresent = true;
                run.expected.settingsXmlPresent = true;
                run.expected.uiSettingsXmlPath =
                    run.request.appdataPath + "/settings/es_settings.xml";
                addInput(run, run.expected.uiSettingsXmlPath, xmlBytes, error);
                if (!Settings::parseXmlEntries(xmlBytes, xmlEntries, error))
                    refuse("es_settings.xml: " + error);
            }
            ::close(settingsFd);
        }
    }

    // Classify the XML before the database is created, so every policy/skip/type decision and
    // every warning exists even when a later refusal fires.
    if (run.expected.settingsXmlPresent) {
        Settings* settings {Settings::getInstance()};
        settings->resetPersistableToDefaults();
        std::set<std::string> policyNames;
        for (const ProfileSettings::BundleEntry& entry : run.bundle.policy)
            policyNames.insert(entry.name);
        settings->setPolicyKeys(policyNames);
        std::map<std::string, ProfileSettings::CarriedRow> carried;
        std::set<std::string> seenXmlNames;
        for (const Settings::XmlEntry& entry : xmlEntries) {
            const std::string file {"es_settings.xml"};
            if (!seenXmlNames.insert(entry.name).second)
                run.warnings.push_back({file, entry.name,
                                        "duplicate name, last occurrence wins"});
            if (settings->isPolicyKey(entry.name)) {
                run.warnings.push_back({file, entry.name, "policy key dropped"});
                continue;
            }
            if (Settings::isSkippedKey(entry.name) || entry.name == "ApplicationRelease") {
                run.warnings.push_back({file, entry.name, "skipped key dropped"});
                continue;
            }
            Settings::Type registered;
            if (!settings->settingType(entry.name, registered)) {
                carried[entry.name] = ProfileSettings::CarriedRow {
                    entry.type == Settings::Type::Bool     ? "bool"
                    : entry.type == Settings::Type::Int    ? "int"
                    : entry.type == Settings::Type::Float  ? "float"
                                                           : "string",
                    entry.value};
                run.warnings.push_back({file, entry.name, "unknown key carried"});
                continue;
            }
            if (registered != entry.type) {
                run.warnings.push_back({file, entry.name, "type mismatch dropped"});
                continue;
            }
            Settings::Value value;
            std::string parseError;
            if (!ProfileSettings::parseValueText(entry.type, entry.value, value, parseError)) {
                run.warnings.push_back({file, entry.name, "unparsable value dropped"});
                continue;
            }
            if (!settings->setValue(entry.name, value))
                run.warnings.push_back({file, entry.name, "value not applied"});
        }
        run.expected.hasUi = true;
        run.expected.uiPayload = ProfileSettings::buildCanonicalPayload(*settings, carried);
    }

    // The seed-only rule: no profile.json, no backup, no state directory content, no XML.
    if (run.refusals.reasons.empty()) {
        const bool anyState {stateDirPresent && !stateEntries.empty()};
        if (!metadataPresent) {
            if (anyState || settingsPresent)
                refuse("profile.json is missing while other Phase 1 files exist");
            else
                run.expected.seedOnly = true;
        }
    }

    if (!run.refusals.reasons.empty()) {
        Report report;
        report.result = "refused";
        report.exitCode = 2;
        report.reasons = run.refusals.reasons;
        report.inputs = run.inputs;
        report.warnings = run.warnings;
        printReasons(report.reasons);
        if (preconditionHolds && writeReport(stagingFd, report, hooks, error))
            fsyncStaging(stagingFd, hooks);
        return 2;
    }

    // Pre-create profile.db: from here every failure is exit 1.
    if (hooks.beforePreCreate)
        hooks.beforePreCreate(stagingFd);
    const int preCreated {::openat(stagingFd, "profile.db",
                                   O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
    if (preCreated < 0) {
        run.refusals.add(std::string {"cannot create profile.db: "} + std::strerror(errno));
        Report report;
        report.result = "refused";
        report.exitCode = 2;
        report.reasons = run.refusals.reasons;
        report.inputs = run.inputs;
        report.warnings = run.warnings;
        printReasons(report.reasons);
        if (writeReport(stagingFd, report, hooks, error))
            fsyncStaging(stagingFd, hooks);
        return 2;
    }
    ::fchmod(preCreated, 0600);
    struct stat preCreatedInfo {};
    const bool havePreCreatedInfo {::fstat(preCreated, &preCreatedInfo) == 0};
    ::close(preCreated);
    if (hooks.afterPreCreate)
        hooks.afterPreCreate(stagingFd);

    auto failExit1 = [&](const std::string& reason) {
        run.refusals.add(reason);
        Report report;
        report.result = "verify-failed";
        report.exitCode = 1;
        report.reasons = run.refusals.reasons;
        report.inputs = run.inputs;
        report.warnings = run.warnings;
        // Rename the DB and any sidecars to .failed.
        const char* names[] {"profile.db", "profile.db-wal", "profile.db-shm",
                             "profile.db-journal"};
        for (const char* name : names) {
            bool exists {false};
            if (!entryExists(stagingFd, name, exists, &hooks) || !exists)
                continue;
            const std::string target {std::string {name} + ".failed"};
            tracingRenameAt(hooks, stagingFd, name, stagingFd, target.c_str());
        }
        printReasons(report.reasons);
        if (writeReport(stagingFd, report, hooks, error))
            fsyncStaging(stagingFd, hooks);
        return 1;
    };

    // Build. SQLite's SQLITE_OPEN_NOFOLLOW cannot traverse the /proc/self/fd symlink, so the tool
    // enters the staging directory and opens the relative name there. Every path stays inside
    // staging, and the descriptor the caller passed is still the only way in.
    const int savedCwd {::open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (savedCwd < 0 || ::fchdir(stagingFd) != 0) {
        if (savedCwd >= 0)
            ::close(savedCwd);
        return failExit1("cannot enter the staging directory");
    }
    CwdGuard cwdGuard {savedCwd};
    if (hooks.afterCwdSwitch) {
        char cwd[4096];
        if (::getcwd(cwd, sizeof(cwd)) != nullptr)
            hooks.afterCwdSwitch(cwd);
    }
    const std::string databasePath {"profile.db"};
    RequestClock clock {compactTimestamp(run.request.createdAt)};
    {
        ProfileDatabase database {databasePath};
        if (!database.isResolved())
            return failExit1("cannot open profile.db: " + database.error());
        RevisionStore revisions {database, clock};
        ProfileMetadata metadata {run.request.profileId, database, revisions,
                                   kMigrationSource, kMigrationSummary};
        if (run.expected.seedOnly) {
            if (!metadata.commitMigrated(run.bundle.seedDisplayName, run.bundle.seedAvatar,
                                         RevisionSource::seed, kSeedSummary, error))
                return failExit1("cannot commit the seed metadata: " + error);
            run.expected.metadata.displayName = run.bundle.seedDisplayName;
            run.expected.metadata.avatar = run.bundle.seedAvatar;
        }
        else if (!metadata.commitMigrated(run.expected.metadata.displayName,
                                          run.expected.metadata.avatar,
                                          kMigrationSource, kMigrationSummary, error))
            return failExit1("cannot commit the metadata: " + error);

        // Personal state.
        for (const ExpectedSystemPrefs& system : run.expected.systems) {
            // The store per system is created below.
            (void)system;
        }
        std::map<std::string, ProfileState::Session> sessions;
        for (const ExpectedRecord& record : run.expected.records) {
            if (sessions.count(record.system) == 0) {
                ProfileState::Session session;
                session.profileId = run.request.profileId;
                session.profileRoot = run.request.profilesRoot + "/" + run.request.profileId;
                session.stateDirectory = run.request.appdataPath + "/profile-state";
                session.system = record.system;
                sessions.emplace(record.system, session);
            }
        }
        for (const ExpectedSystemPrefs& prefs : run.expected.systems) {
            if (sessions.count(prefs.system) == 0) {
                ProfileState::Session session;
                session.profileId = run.request.profileId;
                session.profileRoot = run.request.profilesRoot + "/" + run.request.profileId;
                session.stateDirectory = run.request.appdataPath + "/profile-state";
                session.system = prefs.system;
                sessions.emplace(prefs.system, session);
            }
        }

        std::map<std::string, std::unique_ptr<ProfileState::SqliteStore>> stores;
        for (const auto& session : sessions) {
            stores.emplace(session.first,
                           std::make_unique<ProfileState::SqliteStore>(
                               session.second, database, revisions, kMigrationSource,
                               kMigrationSummary));
            if (!stores[session.first]->isResolved())
                return failExit1("the store for " + session.first + " is unresolved");
        }
        for (const ExpectedRecord& record : run.expected.records) {
            const std::optional<ProfileRecordKey> key {
                ProfileRecordKey::fromPath(record.system, record.type, record.path)};
            MetaDataList metadataList {record.type == ProfileRecordType::game ? GAME_METADATA
                                                                              : FOLDER_METADATA};
            for (const auto& value : record.values)
                metadataList.setApplied(value.first, value.second);
            if (!stores[record.system]->capture(*key, metadataList))
                return failExit1("cannot capture " + record.path);
        }
        for (const ExpectedSystemPrefs& prefs : run.expected.systems) {
            if (prefs.hasAlternative)
                stores[prefs.system]->setAlternativeEmulator(prefs.alternative);
            if (prefs.hasLaunch)
                stores[prefs.system]->setLaunchOnOtherScreen(prefs.launch);
        }
        for (auto& store : stores) {
            const ProfileState::FlushResult result {store.second->flush()};
            if (result.status == ProfileState::FlushStatus::failure)
                return failExit1("cannot flush " + store.first + ": " + result.reason);
        }

        // UI settings (classified before the DB was created).
        if (run.expected.hasUi) {
            if (!ProfileSettings::commitSettingsPayload(revisions, run.expected.uiPayload,
                                                        kMigrationSource,
                                                        kMigrationSummary, error))
                return failExit1("cannot commit ui_settings: " + error);
        }

        if (hooks.failBuild && hooks.failBuild())
            return failExit1("injected build failure");

        std::string checkError;
        sqlite3* handle {database.handle()};
        if (handle != nullptr) {
            sqlite3_stmt* statement {nullptr};
            if (sqlite3_prepare_v2(handle, "PRAGMA quick_check", -1, &statement, nullptr) ==
                SQLITE_OK) {
                const int status {sqlite3_step(statement)};
                const unsigned char* text {
                    status == SQLITE_ROW ? sqlite3_column_text(statement, 0) : nullptr};
                if (text == nullptr || std::string {reinterpret_cast<const char*>(text)} != "ok")
                    return failExit1("PRAGMA quick_check failed");
                sqlite3_finalize(statement);
            }
        }

        if (hooks.failCheckpoint && hooks.failCheckpoint())
            return failExit1("injected checkpoint failure");
        if (!database.checkpointTruncate(checkError))
            return failExit1(checkError);
        if (hooks.orderLog)
            hooks.orderLog("checkpoint");
    }

    // The staging directory's cwd is process-global; prove the SQLite connection wrote the same
    // inode the pre-create captured, so a swapped directory cannot redirect the write.
    {
        struct stat now {};
        if (!havePreCreatedInfo || tracingFstatAt(hooks, stagingFd, "profile.db", &now,
                                                  AT_SYMLINK_NOFOLLOW) != 0 ||
            !sameInode(preCreatedInfo, now))
            return failExit1("profile.db is not the file that was pre-created");
    }
    if (hooks.leaveSidecar && hooks.leaveSidecar()) {
        const int sidecar {::openat(stagingFd, "profile.db-wal",
                                    O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
        if (sidecar >= 0)
            ::close(sidecar);
    }
    // Sidecar assertions.
    for (const char* name : {"profile.db-wal", "profile.db-shm", "profile.db-journal"}) {
        bool exists {false};
        if (!entryExists(stagingFd, name, exists, &hooks))
            return failExit1(std::string {"cannot check "} + name);
        if (exists)
            return failExit1(std::string {name} + " remains after close");
    }

    // Verification on a read-only reopen.
    bool verified {true};
    std::string verifyError;
    {
        ProfileDatabase verifyDatabase {databasePath, ProfileDatabase::OpenMode::readOnly};
        if (!verifyDatabase.isResolved())
            return failExit1("cannot reopen the staged database: " + verifyDatabase.error());
        sqlite3* db {verifyDatabase.handle()};
        auto queryText = [db](const std::string& sql) {
            sqlite3_stmt* statement {nullptr};
            std::string value;
            if (sqlite3_prepare_v2(db, sql.c_str(), -1, &statement, nullptr) != SQLITE_OK)
                return value;
            if (sqlite3_step(statement) == SQLITE_ROW) {
                const unsigned char* text {sqlite3_column_text(statement, 0)};
                if (text != nullptr)
                    value = reinterpret_cast<const char*>(text);
            }
            sqlite3_finalize(statement);
            return value;
        };
        auto count = [&queryText](const std::string& table) {
            const std::string value {queryText("SELECT count(*) FROM " + table)};
            return value.empty() ? 0LL : std::stoll(value);
        };
        const std::string meta {
            queryText("SELECT display_name FROM profile_meta LIMIT 1")};
        if (meta != run.expected.metadata.displayName) {
            verified = false;
            verifyError = "profile_meta display_name does not match";
        }
        for (const ExpectedRecord& record : run.expected.records) {
            const std::string typeText {record.type == ProfileRecordType::game ? "game"
                                                                               : "folder"};
            const std::string favorite {
                queryText("SELECT favorite FROM play_status WHERE system = '" + record.system +
                          "' AND record_type = '" + typeText + "' AND record_path = '" +
                          record.path + "'")};
            const auto favoriteIt {record.values.find("favorite")};
            const std::string expectedFavorite {
                favoriteIt != record.values.end() && favoriteIt->second == "true" ? "1" : "0"};
            if (favoriteIt != record.values.end() && !favorite.empty() &&
                favorite != expectedFavorite) {
                verified = false;
                verifyError = "play_status mismatch for " + record.path;
            }
        }
        for (const auto& revision : run.expected.hasUi
                                      ? std::vector<std::string> {"ui_settings"}
                                      : std::vector<std::string> {}) {
            const std::string payload {
                queryText("SELECT payload_json FROM revisions WHERE scope_type = '" + revision +
                          "' ORDER BY rev_id DESC LIMIT 1")};
            if (payload != run.expected.uiPayload) {
                verified = false;
                verifyError = "ui_settings payload mismatch";
            }
        }
        run.report.rows["profile_meta"] = count("profile_meta");
        run.report.rows["play_status"] = count("play_status");
        run.report.rows["game_prefs"] = count("game_prefs");
        run.report.rows["system_prefs"] = count("system_prefs");
        run.report.rows["ui_settings"] = count("ui_settings");
        run.report.revisions["ui_settings"] =
            count("revisions WHERE scope_type = 'ui_settings'");
    }
    if (hooks.failVerify && hooks.failVerify())
        verified = false;
    if (!verified)
        return failExit1(verifyError.empty() ? "verification failed" : verifyError);

    // Durability: fsync the DB, then the report, then the directory.
    const int dbFd {tracingOpenAt(hooks, stagingFd, "profile.db",
                                  O_RDONLY | O_NOFOLLOW | O_CLOEXEC)};
    if (dbFd < 0) {
        return failExit1("cannot reopen profile.db for fsync");
    }
    struct stat fsyncInfo {};
    const bool fsyncSame {::fstat(dbFd, &fsyncInfo) == 0 && sameInode(preCreatedInfo, fsyncInfo)};
    const bool dbSynced {::fsync(dbFd) == 0};
    ::close(dbFd);
    if (!fsyncSame)
        return failExit1("profile.db changed before the durability fsync");
    if (!dbSynced)
        return failExit1("cannot fsync profile.db");

    Report report;
    report.result = "ok";
    report.exitCode = 0;
    report.inputs = run.inputs;
    report.rows = run.report.rows;
    report.revisions = run.report.revisions;
    report.warnings = run.warnings;
    if (!writeReport(stagingFd, report, hooks, error))
        return failExit1(error);
    if (!fsyncStaging(stagingFd, hooks))
        return failExit1("cannot fsync the staging directory");
    return 0;
}
