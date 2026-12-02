//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SessionAction.cpp
//

#include "profiles/SessionAction.h"

#include "Log.h"
#include "profiles/PasscodeHash.h"
#include "utils/PlatformUtil.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <system_error>
#include <vector>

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
            case Kind::DeleteUser:
                return "delete-user";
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
        if (request.hasClearPasscode) {
            out += ",\"clearPasscode\":";
            out += request.clearPasscode ? "true" : "false";
        }
        if (!request.passcode.empty()) {
            out += ",\"passcode\":";
            appendJsonString(out, request.passcode);
        }
        if (!request.powerAction.empty()) {
            out += ",\"powerAction\":";
            appendJsonString(out, request.powerAction);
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
        out += ",\"sessionNonce\":";
        appendJsonString(out, nonce);
        out += ",\"sourceProfileId\":";
        appendJsonString(out, sourceId);
        if (!request.targetUserId.empty()) {
            out += ",\"targetUserId\":";
            appendJsonString(out, request.targetUserId);
        }
        out += ",\"version\":" + std::to_string(sActionVersion);
        out += "}\n";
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
        const auto requireValue = [&error](const std::string& value, const char* field) {
            if (value.empty()) {
                error = std::string {"the session request field "} + field + " is required";
                return false;
            }
            return true;
        };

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

    bool publish(const Request& request, std::string& error)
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
        const std::string bytes {buildRequest(request, requestId, sNonce, source())};
        if (!publishAtomically(bytes, error))
            return false;

        if (sQuitHandler)
            sQuitHandler();
        else
            Utils::Platform::quitES(Utils::Platform::QuitMode::SWITCH_PROFILE);
        return true;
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
