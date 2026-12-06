//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SessionAction.cpp
//

#include "profiles/SessionAction.h"

#include "Log.h"
#include "profiles/KioskExit.h"
#include "profiles/PasscodeHash.h"
#include "utils/PlatformUtil.h"

#include "rapidjson/document.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sActionSchema {"nitropie.session-request"};
    constexpr int sActionVersion {1};
    constexpr const char* sChooserSource {"chooser"};
    constexpr const char* sOnboardingSource {"onboarding"};

    bool sEnabled {false};
    bool sEnabledResolved {false};
    std::string sReason;
    std::string sNonce;
    std::string sRequestPath;
    std::string sMode;
    bool sOnboarding {false};
    std::string sProfileId;
    std::string sSocketPath;
    std::string sRequestIdOverride;

    ProfileState::FileOperations* sFiles {nullptr};
    std::function<void()> sQuitHandler;

    const char* envOrEmpty(const char* name)
    {
        const char* value {std::getenv(name)};
        return value != nullptr ? value : "";
    }

    bool isLowerHex(const std::string& value, const std::size_t length)
    {
        if (value.size() != length)
            return false;
        return std::all_of(value.cbegin(), value.cend(), [](const char character) {
            return (character >= '0' && character <= '9') ||
                   (character >= 'a' && character <= 'f');
        });
    }

    bool isUuidV4(const std::string& value)
    {
        if (value.size() != 36)
            return false;
        for (std::size_t index {0}; index < value.size(); ++index) {
            const char character {value[index]};
            if (index == 8 || index == 13 || index == 18 || index == 23) {
                if (character != '-')
                    return false;
            }
            else if (!((character >= '0' && character <= '9') ||
                       (character >= 'a' && character <= 'f'))) {
                return false;
            }
        }
        return value[14] == '4' &&
               (value[19] == '8' || value[19] == '9' || value[19] == 'a' || value[19] == 'b');
    }

    bool isScope(const std::string& scope)
    {
        return scope == "global_unprivileged" || scope == "global_privileged" ||
               scope == "defaults";
    }

    bool isSummary(const std::string& summary)
    {
        if (summary.empty() || summary.size() > 120)
            return false;
        for (const unsigned char character : summary) {
            if (character < 0x20 || character == 0x7f)
                return false;
        }
        return true;
    }

    bool isKey(const std::string& key)
    {
        if (key.empty() || key.size() > 128)
            return false;
        for (const unsigned char character : key) {
            if (character < 0x20 || character == 0x7f)
                return false;
        }
        return true;
    }

    bool isValue(const std::string& type, const std::string& value)
    {
        if (type == "bool")
            return value == "true" || value == "false";
        if (type == "int") {
            std::size_t consumed {0};
            try {
                (void)std::stoll(value, &consumed);
            }
            catch (...) {
                return false;
            }
            return consumed == value.size();
        }
        if (type == "float") {
            std::size_t consumed {0};
            try {
                const double parsed {std::stod(value, &consumed)};
                return consumed == value.size() && std::isfinite(parsed);
            }
            catch (...) {
                return false;
            }
        }
        if (type == "string") {
            for (const unsigned char character : value) {
                if (character < 0x20 || character == 0x7f)
                    return false;
            }
            return true;
        }
        return false;
    }

    bool isImmutableKey(const std::string& key)
    {
        return key == "ROMDirectory" || key == "MediaDirectory" ||
               key == "SplashScreenProgressBarColor" || key == "ShowQuitMenu";
    }

    bool isPrivilegedKey(const std::string& key)
    {
        return key == "EnableGuestProfile" || key == "GuestRequirePasscode" ||
               key == "GuestPasscodeHash" || key == "AllowSelfSignup";
    }

    bool isPrivilegedBooleanKey(const std::string& key)
    {
        return key == "EnableGuestProfile" || key == "GuestRequirePasscode" ||
               key == "AllowSelfSignup";
    }

    std::string randomHex(const std::size_t bytes)
    {
        std::random_device device;
        static const char* digits {"0123456789abcdef"};
        std::string out;
        out.reserve(bytes * 2);
        for (std::size_t index {0}; index < bytes; ++index) {
            const unsigned int value {device() & 0xffU};
            out.push_back(digits[value >> 4]);
            out.push_back(digits[value & 0x0fU]);
        }
        return out;
    }

    void appendJsonString(std::string& out, const std::string& text)
    {
        out.push_back('"');
        for (const char character : text) {
            switch (character) {
                case '"':
                    out += "\\\"";
                    break;
                case '\\':
                    out += "\\\\";
                    break;
                case '\b':
                    out += "\\b";
                    break;
                case '\f':
                    out += "\\f";
                    break;
                case '\n':
                    out += "\\n";
                    break;
                case '\r':
                    out += "\\r";
                    break;
                case '\t':
                    out += "\\t";
                    break;
                default:
                    if (static_cast<unsigned char>(character) < 0x20) {
                        char escaped[7];
                        std::snprintf(escaped, sizeof(escaped), "\\u%04x",
                                      static_cast<unsigned char>(character));
                        out += escaped;
                    }
                    else {
                        out.push_back(character);
                    }
            }
        }
        out.push_back('"');
    }

    ProfileState::FileOperations& files()
    {
        return sFiles != nullptr ? *sFiles : ProfileState::systemFileOperations();
    }

    void resolve()
    {
        if (sEnabledResolved)
            return;
        sEnabledResolved = true;
        sNonce = envOrEmpty("NITROPIE_SESSION_NONCE");
        sRequestPath = envOrEmpty("NITROPIE_SWITCH_REQUEST");
        sSocketPath = envOrEmpty("NITROPIE_DAEMON_SOCKET");
        sMode = envOrEmpty("NITROPIE_SESSION_MODE");
        sOnboarding = std::string {envOrEmpty("NITROPIE_ONBOARDING")} == "1";
        sProfileId = envOrEmpty("NITROPIE_PROFILE_ID");

        if (sRequestPath.empty()) {
            sReason = "the session request path is not set";
            return;
        }
        if (!isLowerHex(sNonce, 32)) {
            sReason = "the session nonce is not a 128-bit hex value";
            return;
        }
        sEnabled = true;
    }

    bool publishAtomically(const std::string& bytes, std::string& error)
    {
        ProfileState::FileOperations& ops {files()};
        const std::string request {sRequestPath};
        const std::string temporary {request + ".tmp"};
        std::error_code ec;
        fs::path parent {fs::path(request).parent_path()};
        if (parent.empty())
            parent = ".";

        // A leftover temp file from a crashed writer is never reused: the create
        // is exclusive, so a race fails instead of truncating someone else's file.
        ops.removeFile(temporary);
        if (!ops.writeNewFile(temporary, bytes)) {
            error = "cannot create the session request temp file";
            return false;
        }
        if (!ops.syncFile(temporary)) {
            ops.removeFile(temporary);
            error = "cannot sync the session request temp file";
            return false;
        }
        if (!ops.renameFile(temporary, request)) {
            ops.removeFile(temporary);
            error = "cannot publish the session request";
            return false;
        }
        if (!ops.syncDirectory(parent.string())) {
            // The rename is visible but not durable; report failure and remove it
            // so the supervisor cannot act on a request the frontend called failed.
            ops.removeFile(request);
            error = "cannot sync the session directory";
            return false;
        }
        return true;
    }
    bool isLiveKind(const SessionAction::Kind kind,
                    const SessionAction::Request& request,
                    const std::string& sourceId)
    {
        switch (kind) {
            case SessionAction::Kind::SetPasscode:
            case SessionAction::Kind::UpdateProfile:
            case SessionAction::Kind::UpdateDeviceSettings:
            case SessionAction::Kind::RollbackDeviceSettings:
            case SessionAction::Kind::UpdateUserRole:
                return true;
            case SessionAction::Kind::DeleteUser:
                return !request.targetUserId.empty() && request.targetUserId != sourceId;
            default:
                return false;
        }
    }

    std::string stringMember(const rapidjson::Value& object, const char* name)
    {
        if (!object.IsObject() || !object.HasMember(name) || !object[name].IsString())
            return "";
        return object[name].GetString();
    }

    bool boolMember(const rapidjson::Value& object, const char* name)
    {
        return object.IsObject() && object.HasMember(name) && object[name].IsBool() &&
               object[name].GetBool();
    }

    // One framed request to the live daemon. Every wait is bounded by the
    // three-second socket timeout: this runs on the UI thread.
    bool sendRpc(const std::string& socketPath,
                 const std::string& body,
                 std::string& reply,
                 std::string& error)
    {
        if (socketPath.empty()) {
            error = "the session daemon socket is not set";
            return false;
        }
        sockaddr_un address {};
        address.sun_family = AF_UNIX;
#if defined(__APPLE__)
        address.sun_len = static_cast<unsigned char>(sizeof(address));
#endif
        if (socketPath.size() >= sizeof(address.sun_path)) {
            error = "the session daemon socket path is too long";
            return false;
        }
        std::memcpy(address.sun_path, socketPath.c_str(), socketPath.size() + 1);

        const int fd {::socket(AF_UNIX, SOCK_STREAM, 0)};
        if (fd < 0) {
            error = "cannot create the session client socket";
            return false;
        }
        struct CloseFd {
            int fd;
            ~CloseFd() { ::close(fd); }
        } guard {fd};
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);

        const int flags {::fcntl(fd, F_GETFL, 0)};
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int status {::connect(fd, reinterpret_cast<const sockaddr*>(&address),
                              sizeof(address))};
        if (status != 0 && errno != EINPROGRESS) {
            error = "cannot connect to the session daemon";
            return false;
        }
        if (status != 0) {
            pollfd descriptor {fd, POLLOUT, 0};
            if (::poll(&descriptor, 1, 3000) <= 0) {
                error = "the session daemon did not answer within 3 seconds";
                return false;
            }
            int socketError {0};
            socklen_t length {sizeof(socketError)};
            if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socketError, &length) != 0 ||
                socketError != 0) {
                error = "cannot connect to the session daemon";
                return false;
            }
        }
        ::fcntl(fd, F_SETFL, flags);
        const timeval timeout {3, 0};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

        const std::uint32_t length {static_cast<std::uint32_t>(body.size())};
        std::string frame;
        frame.reserve(4 + body.size());
        for (int shift {24}; shift >= 0; shift -= 8)
            frame.push_back(static_cast<char>((length >> shift) & 0xffU));
        frame += body;

        std::size_t sent {0};
        while (sent < frame.size()) {
            const ssize_t written {
                ::send(fd, frame.data() + sent, frame.size() - sent, MSG_NOSIGNAL)};
            if (written < 0) {
                if (errno == EINTR)
                    continue;
                error = (errno == EAGAIN || errno == EWOULDBLOCK) ?
                            "the session daemon did not answer within 3 seconds" :
                            "cannot send the session request";
                return false;
            }
            sent += static_cast<std::size_t>(written);
        }

        const auto receive = [&](char* into, const std::size_t count) {
            std::size_t got {0};
            while (got < count) {
                const ssize_t read {::recv(fd, into + got, count - got, 0)};
                if (read == 0) {
                    error = "the session daemon closed the connection";
                    return false;
                }
                if (read < 0) {
                    if (errno == EINTR)
                        continue;
                    error = (errno == EAGAIN || errno == EWOULDBLOCK) ?
                                "the session daemon did not answer within 3 seconds" :
                                "cannot read the session reply";
                    return false;
                }
                got += static_cast<std::size_t>(read);
            }
            return true;
        };

        unsigned char header[4] {};
        if (!receive(reinterpret_cast<char*>(header), sizeof(header)))
            return false;
        const std::uint32_t replyLength {(static_cast<std::uint32_t>(header[0]) << 24) |
                                         (static_cast<std::uint32_t>(header[1]) << 16) |
                                         (static_cast<std::uint32_t>(header[2]) << 8) |
                                         static_cast<std::uint32_t>(header[3])};
        if (replyLength == 0 || replyLength > 1024U * 1024U) {
            error = "the session daemon returned an invalid reply";
            return false;
        }
        reply.resize(replyLength);
        return receive(reply.data(), reply.size());
    }

    bool parseRpcReply(const std::string& reply,
                       const std::string& requestId,
                       SessionAction::Result& result,
                       std::string& error)
    {
        rapidjson::Document document;
        document.Parse(reply.c_str(), reply.size());
        if (document.HasParseError() || !document.IsObject()) {
            error = "the session daemon returned an unreadable reply";
            return false;
        }
        if (!document.HasMember("requestId") || !document["requestId"].IsString() ||
            requestId != document["requestId"].GetString()) {
            error = "the session daemon reply does not match the request";
            return false;
        }
        if (!document.HasMember("status") || !document["status"].IsString()) {
            error = "the session daemon reply has no status";
            return false;
        }
        const std::string status {document["status"].GetString()};
        if (status != "ok") {
            if (document.HasMember("error") && document["error"].IsString())
                error = document["error"].GetString();
            else
                error = status == "fatal" ? "the session daemon failed" :
                                            "the session request was refused";
            return false;
        }
        if (!document.HasMember("result") || !document["result"].IsObject()) {
            error = "the session daemon returned no result";
            return false;
        }
        const rapidjson::Value& value {document["result"]};
        if (value.HasMember("profile") && value["profile"].IsObject()) {
            const rapidjson::Value& profile {value["profile"]};
            result.hasProfile = true;
            result.profileId = stringMember(profile, "id");
            result.displayName = stringMember(profile, "displayName");
            result.role = stringMember(profile, "role");
            result.profileRequireForLogin = boolMember(profile, "requireForLogin");
            result.profileRequireForKiosk = boolMember(profile, "requireForKiosk");
            result.profileHasPasscode = boolMember(profile, "hasPasscode");
        }
        if (value.HasMember("gates") && value["gates"].IsObject()) {
            const rapidjson::Value& gates {value["gates"]};
            result.hasGates = true;
            result.gateRequireForLogin = boolMember(gates, "requireForLogin");
            result.gateRequireForKiosk = boolMember(gates, "requireForKiosk");
            result.gateHasPasscode = boolMember(gates, "hasPasscode");
            if (gates.HasMember("passcodeHash") && gates["passcodeHash"].IsString())
                result.passcodeHash = gates["passcodeHash"].GetString();
        }
        return true;
    }
} // namespace

namespace SessionAction
{
    const char* actionName(const Kind kind)
    {
        switch (kind) {
            case Kind::SelectProfile:
                return "select-profile";
            case Kind::SelectGuest:
                return "select-guest";
            case Kind::CreateAdmin:
                return "create-admin";
            case Kind::CreateUser:
                return "create-user";
            case Kind::SetPasscode:
                return "set-passcode";
            case Kind::UpdateProfile:
                return "update-profile";
            case Kind::UpdateDeviceSettings:
                return "update-device-settings";
            case Kind::RollbackDeviceSettings:
                return "rollback-device-settings";
            case Kind::DeleteUser:
                return "delete-user";
            case Kind::UpdateUserRole:
                return "update-user-role";
            case Kind::FactoryReset:
                return "factory-reset";
            case Kind::Logout:
                return "logout";
            case Kind::Power:
                return "power";
        }
        return "";
    }

    bool isAvailable()
    {
        resolve();
        return sEnabled;
    }

    std::string unavailableReason()
    {
        resolve();
        return sReason;
    }

    std::string source()
    {
        resolve();
        if (sOnboarding)
            return sOnboardingSource;
        if (sMode == "chooser")
            return sChooserSource;
        return sProfileId;
    }

    std::string buildRequest(const Request& request,
                             const std::string& requestId,
                             const std::string& nonce,
                             const std::string& sourceId)
    {
        std::string out {"{"};
        out += "\"action\":";
        appendJsonString(out, actionName(request.kind));
        if (!request.avatar.empty()) {
            out += ",\"avatar\":";
            appendJsonString(out, request.avatar);
        }
        if (!request.displayName.empty()) {
            out += ",\"displayName\":";
            appendJsonString(out, request.displayName);
        }
        if (!request.guestPasscode.empty()) {
            out += ",\"guestPasscode\":";
            appendJsonString(out, request.guestPasscode);
        }
        if (request.hasClearPasscode) {
            out += ",\"clearPasscode\":";
            out += request.clearPasscode ? "true" : "false";
        }
        if (request.enforced)
            out += *request.enforced ? ",\"enforced\":true" : ",\"enforced\":false";
        if (!request.passcode.empty()) {
            out += ",\"passcode\":";
            appendJsonString(out, request.passcode);
        }
        if (!request.powerAction.empty()) {
            out += ",\"powerAction\":";
            appendJsonString(out, request.powerAction);
        }
        if (!request.role.empty()) {
            out += ",\"role\":";
            appendJsonString(out, request.role);
        }
        out += ",\"requestId\":";
        appendJsonString(out, requestId);
        if (request.hasRequireForKiosk) {
            out += ",\"requireForKiosk\":";
            out += request.requireForKiosk ? "true" : "false";
        }
        if (request.hasRequireForLogin) {
            out += ",\"requireForLogin\":";
            out += request.requireForLogin ? "true" : "false";
        }
        out += ",\"schema\":";
        appendJsonString(out, sActionSchema);
        if (!request.scope.empty()) {
            out += ",\"scope\":";
            appendJsonString(out, request.scope);
        }
        out += ",\"sessionNonce\":";
        appendJsonString(out, nonce);
        if (!request.settings.empty()) {
            out += ",\"settings\":[";
            for (std::size_t index {0}; index < request.settings.size(); ++index) {
                if (index != 0)
                    out += ",";
                out += "{\"name\":";
                appendJsonString(out, request.settings[index].name);
                out += ",\"type\":";
                appendJsonString(out, request.settings[index].type);
                out += ",\"value\":";
                appendJsonString(out, request.settings[index].value);
                out += "}";
            }
            out += "]";
        }
        out += ",\"sourceProfileId\":";
        appendJsonString(out, sourceId);
        if (!request.summary.empty()) {
            out += ",\"summary\":";
            appendJsonString(out, request.summary);
        }
        if (!request.targetUserId.empty()) {
            out += ",\"targetUserId\":";
            appendJsonString(out, request.targetUserId);
        }
        if (request.hasTargetRevision) {
            out += ",\"targetRevisionId\":" + std::to_string(request.targetRevisionId);
        }
        if (!request.unsetKeys.empty()) {
            out += ",\"unsetKeys\":[";
            for (std::size_t index {0}; index < request.unsetKeys.size(); ++index) {
                if (index != 0)
                    out += ",";
                appendJsonString(out, request.unsetKeys[index]);
            }
            out += "]";
        }
        out += ",\"version\":" + std::to_string(sActionVersion);
        out += "}\n";
        return out;
    }

    std::string buildRpcRequest(const Request& request,
                                const std::string& requestId,
                                const std::string& nonce,
                                const std::string& sourceId)
    {
        std::string payload;
        const auto comma = [&payload]() {
            if (!payload.empty())
                payload += ",";
        };
        if (!request.avatar.empty()) {
            comma();
            payload += "\"avatar\":";
            appendJsonString(payload, request.avatar);
        }
        if (request.hasClearPasscode) {
            comma();
            payload += "\"clearPasscode\":";
            payload += request.clearPasscode ? "true" : "false";
        }
        if (!request.displayName.empty()) {
            comma();
            payload += "\"displayName\":";
            appendJsonString(payload, request.displayName);
        }
        if (!request.guestPasscode.empty()) {
            comma();
            payload += "\"guestPasscode\":";
            appendJsonString(payload, request.guestPasscode);
        }
        if (!request.passcode.empty()) {
            comma();
            payload += "\"passcode\":";
            appendJsonString(payload, request.passcode);
        }
        if (!request.powerAction.empty()) {
            comma();
            payload += "\"powerAction\":";
            appendJsonString(payload, request.powerAction);
        }
        if (request.hasRequireForKiosk) {
            comma();
            payload += "\"requireForKiosk\":";
            payload += request.requireForKiosk ? "true" : "false";
        }
        if (request.hasRequireForLogin) {
            comma();
            payload += "\"requireForLogin\":";
            payload += request.requireForLogin ? "true" : "false";
        }
        if (!request.role.empty()) {
            comma();
            payload += "\"role\":";
            appendJsonString(payload, request.role);
        }
        if (!request.scope.empty()) {
            comma();
            payload += "\"scope\":";
            appendJsonString(payload, request.scope);
        }
        if (request.enforced) {
            comma();
            payload += *request.enforced ? "\"enforced\":true" : "\"enforced\":false";
        }
        if (!request.settings.empty()) {
            comma();
            payload += "\"settings\":[";
            for (std::size_t index {0}; index < request.settings.size(); ++index) {
                if (index != 0)
                    payload += ",";
                payload += "{\"name\":";
                appendJsonString(payload, request.settings[index].name);
                payload += ",\"type\":";
                appendJsonString(payload, request.settings[index].type);
                payload += ",\"value\":";
                appendJsonString(payload, request.settings[index].value);
                payload += "}";
            }
            payload += "]";
        }
        if (!request.summary.empty()) {
            comma();
            payload += "\"summary\":";
            appendJsonString(payload, request.summary);
        }
        if (request.hasTargetRevision) {
            comma();
            payload += "\"targetRevisionId\":" + std::to_string(request.targetRevisionId);
        }
        if (!request.targetUserId.empty()) {
            comma();
            payload += "\"targetUserId\":";
            appendJsonString(payload, request.targetUserId);
        }
        if (!request.unsetKeys.empty()) {
            comma();
            payload += "\"unsetKeys\":[";
            for (std::size_t index {0}; index < request.unsetKeys.size(); ++index) {
                if (index != 0)
                    payload += ",";
                appendJsonString(payload, request.unsetKeys[index]);
            }
            payload += "]";
        }

        std::string out {"{"};
        out += "\"action\":";
        appendJsonString(out, actionName(request.kind));
        out += ",\"payload\":{" + payload + "}";
        out += ",\"requestId\":";
        appendJsonString(out, requestId);
        out += ",\"schema\":\"nitropie.rpc-request\"";
        out += ",\"sessionNonce\":";
        appendJsonString(out, nonce);
        out += ",\"sourceProfileId\":";
        appendJsonString(out, sourceId);
        out += ",\"version\":1}\n";
        return out;
    }

    bool validate(const Request& request, std::string& error)
    {
        error.clear();
        const auto requireEmpty = [&error](const std::string& value, const char* field) {
            if (!value.empty()) {
                error = std::string {"the session request field "} + field +
                        " is not valid for this action";
                return false;
            }
            return true;
        };
        const auto failField = [&error](const char* field) {
            error = std::string {"the session request field "} + field +
                    " is not valid for this action";
            return false;
        };
        const auto requireValue = [&error](const std::string& value, const char* field) {
            if (value.empty()) {
                error = std::string {"the session request field "} + field + " is required";
                return false;
            }
            return true;
        };

        if (request.kind != Kind::UpdateUserRole && !request.role.empty())
            return failField("role");
        if (request.enforced && (request.kind != Kind::UpdateDeviceSettings ||
                                 request.scope != "defaults" || request.settings.empty()))
            return failField("enforced");
        if (request.kind != Kind::UpdateDeviceSettings &&
            request.kind != Kind::RollbackDeviceSettings) {
            if (!request.scope.empty())
                return failField("scope");
            if (!request.summary.empty())
                return failField("summary");
            if (!request.settings.empty())
                return failField("settings");
            if (!request.unsetKeys.empty())
                return failField("unsetKeys");
            if (!request.guestPasscode.empty())
                return failField("guestPasscode");
            if (request.hasTargetRevision)
                return failField("targetRevisionId");
        }

        switch (request.kind) {
            case Kind::SelectProfile:
                if (!requireValue(request.targetUserId, "targetUserId"))
                    return false;
                if (!isUuidV4(request.targetUserId)) {
                    error = "the session request target is not a canonical UUIDv4";
                    return false;
                }
                if (!request.passcode.empty() &&
                    !PasscodeHash::isValidPasscode(request.passcode)) {
                    error = "the session request passcode must be 6..=64 ASCII digits";
                    return false;
                }
                return requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::SelectGuest:
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.passcode, "passcode") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::CreateAdmin:
                if (!requireValue(request.displayName, "displayName") ||
                    !requireValue(request.avatar, "avatar") ||
                    !requireValue(request.passcode, "passcode"))
                    return false;
                if (!PasscodeHash::isValidPasscode(request.passcode)) {
                    error = "the session request passcode must be 6..=64 ASCII digits";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::CreateUser:
                if (!requireValue(request.displayName, "displayName") ||
                    !requireValue(request.avatar, "avatar"))
                    return false;
                if (!request.passcode.empty() &&
                    !PasscodeHash::isValidPasscode(request.passcode)) {
                    error = "the session request passcode must be 6..=64 ASCII digits";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::SetPasscode: {
                if (!request.passcode.empty() &&
                    !PasscodeHash::isValidPasscode(request.passcode)) {
                    error = "the session request passcode must be 6..=64 ASCII digits";
                    return false;
                }
                if (request.passcode.empty() && !request.hasClearPasscode &&
                    !request.hasRequireForLogin && !request.hasRequireForKiosk) {
                    error = "the session request needs a passcode change";
                    return false;
                }
                if (!request.passcode.empty() && request.hasClearPasscode &&
                    request.clearPasscode) {
                    error = "a passcode cannot be set and cleared at once";
                    return false;
                }
                if (request.hasClearPasscode && request.clearPasscode &&
                    ((request.hasRequireForLogin && request.requireForLogin) ||
                     (request.hasRequireForKiosk && request.requireForKiosk))) {
                    error = "clearing the passcode resets both requirement flags";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.powerAction, "powerAction");
            }
            case Kind::UpdateProfile:
                if (request.displayName.empty() && request.avatar.empty()) {
                    error = "the session request needs displayName or avatar";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.passcode, "passcode") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::UpdateDeviceSettings: {
                if (!isScope(request.scope)) {
                    error = "the session request scope is not a device settings scope";
                    return false;
                }
                if (!isSummary(request.summary)) {
                    error = "the session request summary must be 1..=120 characters";
                    return false;
                }
                const bool hasSettings {!request.settings.empty()};
                const bool hasUnset {!request.unsetKeys.empty()};
                const bool hasGuest {!request.guestPasscode.empty()};
                if (!hasSettings && !hasUnset && !hasGuest) {
                    error = "the session request needs settings, unsetKeys or guestPasscode";
                    return false;
                }
                if (hasGuest && request.scope != "global_privileged") {
                    error = "the session request guestPasscode is only valid for "
                            "global_privileged";
                    return false;
                }
                if (!request.guestPasscode.empty() &&
                    !PasscodeHash::isValidPasscode(request.guestPasscode)) {
                    error = "the session request guestPasscode must be 6..=64 ASCII digits";
                    return false;
                }
                for (const Request::Setting& setting : request.settings) {
                    if (!isKey(setting.name) || !isValue(setting.type, setting.value)) {
                        error = "the session request has an invalid setting";
                        return false;
                    }
                    if (setting.name == "GuestPasscodeHash") {
                        error = "the session request cannot carry GuestPasscodeHash; use "
                                "guestPasscode";
                        return false;
                    }
                    if (request.scope == "global_privileged") {
                        if (!isPrivilegedBooleanKey(setting.name) || setting.type != "bool") {
                            error = "the session request setting is not a writable privileged "
                                    "key";
                            return false;
                        }
                    }
                    else if (isImmutableKey(setting.name)) {
                        error = "the session request setting is an appliance invariant";
                        return false;
                    }
                    else if (request.scope == "global_unprivileged" &&
                             isPrivilegedKey(setting.name)) {
                        error = "the session request setting is not valid for "
                                "global_unprivileged";
                        return false;
                    }
                }
                for (const std::string& key : request.unsetKeys) {
                    if (!isKey(key)) {
                        error = "the session request has an invalid unsetKeys entry";
                        return false;
                    }
                    if (request.scope == "global_privileged" && isPrivilegedKey(key)) {
                        error = "the session request cannot unset a required privileged key";
                        return false;
                    }
                    if (request.scope != "global_privileged" && isImmutableKey(key)) {
                        error = "the session request cannot unset an appliance invariant";
                        return false;
                    }
                    if (request.scope == "global_unprivileged" && isPrivilegedKey(key)) {
                        error = "the session request cannot unset a privileged key from "
                                "global_unprivileged";
                        return false;
                    }
                    for (const Request::Setting& setting : request.settings) {
                        if (setting.name == key) {
                            error = "the session request both sets and unsets a setting";
                            return false;
                        }
                    }
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.passcode, "passcode") &&
                       requireEmpty(request.powerAction, "powerAction");
            }
            case Kind::RollbackDeviceSettings:
                if (!isScope(request.scope)) {
                    error = "the session request scope is not a device settings scope";
                    return false;
                }
                if (!request.hasTargetRevision || request.targetRevisionId <= 0) {
                    error = "the session request needs a positive targetRevisionId";
                    return false;
                }
                if (!request.summary.empty() && !isSummary(request.summary)) {
                    error = "the session request summary must be 1..=120 characters";
                    return false;
                }
                if (!request.settings.empty() || !request.unsetKeys.empty() ||
                    !request.guestPasscode.empty()) {
                    error = "a rollback request carries no settings payload";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.passcode, "passcode") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::DeleteUser:
                if (!requireValue(request.targetUserId, "targetUserId"))
                    return false;
                if (!isUuidV4(request.targetUserId)) {
                    error = "the session request target is not a canonical UUIDv4";
                    return false;
                }
                if (!request.passcode.empty() &&
                    !PasscodeHash::isValidPasscode(request.passcode)) {
                    error = "the session request passcode must be 6..=64 ASCII digits";
                    return false;
                }
                return requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::UpdateUserRole:
                if (!requireValue(request.targetUserId, "targetUserId"))
                    return false;
                if (!isUuidV4(request.targetUserId)) {
                    error = "the session request target is not a canonical UUIDv4";
                    return false;
                }
                if (request.role != "admin" && request.role != "user") {
                    error = "the session request role is not admin or user";
                    return false;
                }
                return requireEmpty(request.passcode, "passcode") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::FactoryReset:
                if (!requireValue(request.passcode, "passcode"))
                    return false;
                if (!PasscodeHash::isValidPasscode(request.passcode)) {
                    error = "the session request passcode must be 6..=64 ASCII digits";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::Logout:
                // Only the Guest exit carries a passcode; the supervisor
                // decides whether it is required and verifies it.
                if (!request.passcode.empty() &&
                    !PasscodeHash::isValidPasscode(request.passcode)) {
                    error = "the session request passcode must be 6..=64 ASCII digits";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.powerAction, "powerAction");
            case Kind::Power:
                if (request.powerAction != "reboot" && request.powerAction != "poweroff" &&
                    request.powerAction != "suspend") {
                    error = "the session request power action is not recognised";
                    return false;
                }
                return requireEmpty(request.targetUserId, "targetUserId") &&
                       requireEmpty(request.displayName, "displayName") &&
                       requireEmpty(request.avatar, "avatar") &&
                       requireEmpty(request.passcode, "passcode");
        }
        error = "unknown session action";
        return false;
    }

    bool publish(const Request& request, std::string& error, Result* result)
    {
        error.clear();
        resolve();
        if (!sEnabled) {
            error = sReason;
            return false;
        }
        if (!validate(request, error))
            return false;

        const std::string requestId {sRequestIdOverride.empty() ? randomHex(16) :
                                                                  sRequestIdOverride};
        const std::string sourceId {source()};
        if (isLiveKind(request.kind, request, sourceId)) {
            std::string reply;
            if (!sendRpc(sSocketPath,
                         buildRpcRequest(request, requestId, sNonce, sourceId), reply, error))
                return false;
            Result parsed;
            if (!parseRpcReply(reply, requestId, parsed, error))
                return false;
            if (parsed.hasGates) {
                std::string gateError;
                KioskExit::applyGate(parsed.gateRequireForKiosk, parsed.passcodeHash,
                                     gateError);
                if (!gateError.empty())
                    LOG(LogError) << "SessionAction: the live kiosk gate was not updated: "
                                  << gateError;
            }
            if (result != nullptr)
                *result = parsed;
            return true;
        }

        const std::string bytes {buildRequest(request, requestId, sNonce, sourceId)};
        if (!publishAtomically(bytes, error))
            return false;

        if (sQuitHandler)
            sQuitHandler();
        else
            Utils::Platform::quitES(Utils::Platform::QuitMode::SWITCH_PROFILE);
        return true;
    }

    void scrubForEmulators()
    {
        // Cache the credentials this process still needs, then drop them so a
        // launched emulator cannot write the request file or speak on the
        // socket as the live child.
        resolve();
        unsetenv("NITROPIE_SESSION_NONCE");
        unsetenv("NITROPIE_DAEMON_SOCKET");
    }

    void resetForTesting()
    {
        sEnabled = false;
        sEnabledResolved = false;
        sReason.clear();
        sNonce.clear();
        sRequestPath.clear();
        sMode.clear();
        sOnboarding = false;
        sProfileId.clear();
        sSocketPath.clear();
        sRequestIdOverride.clear();
        sFiles = nullptr;
        sQuitHandler = nullptr;
    }

    void setFileOperationsForTesting(ProfileState::FileOperations& files)
    {
        sFiles = &files;
    }

    void setQuitHandlerForTesting(std::function<void()> handler)
    {
        sQuitHandler = std::move(handler);
    }

    void setRequestIdForTesting(const std::string& requestId)
    {
        sRequestIdOverride = requestId;
    }
} // namespace SessionAction
