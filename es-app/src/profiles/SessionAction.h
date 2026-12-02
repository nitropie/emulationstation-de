//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SessionAction.h
//
//  Publishing of `nitropie.session-request` actions. The supervisor owns every
//  decision (passcode verification, feature toggles, role authorisation); the
//  frontend only names the action and its fields, publishes the request
//  atomically and exits, so a rejected request is decided by the authority and
//  never by local UI state.
//

#ifndef ES_APP_PROFILES_SESSION_ACTION_H
#define ES_APP_PROFILES_SESSION_ACTION_H

#include "profiles/ProfileStateFile.h"

#include <functional>
#include <string>
#include <vector>

namespace SessionAction
{
    enum class Kind {
        SelectProfile,
        SelectGuest,
        CreateAdmin,
        CreateUser,
        // The first-login self service, the profile security screen and the
        // way back to the chooser. All of them are decided by the supervisor;
        // the frontend only names the action.
        SetPasscode,
        UpdateProfile,
        UpdateDeviceSettings,
        RollbackDeviceSettings,
        DeleteUser,
        UpdateUserRole,
        FactoryReset,
        Logout,
        Power
    };

    struct Request {
        Kind kind {Kind::SelectProfile};
        // select-profile
        std::string targetUserId;
        // create-admin / create-user
        std::string displayName;
        std::string avatar;
        // create-admin / create-user (optional for create-user), select-profile (login),
        // delete-user (admin re-authentication), set-passcode (new passcode)
        std::string passcode;
        // set-passcode controls. The presence flags distinguish "not supplied"
        // from an explicit false, so the supervisor sees exactly what the UI
        // asked for.
        bool clearPasscode {false};
        bool hasClearPasscode {false};
        bool requireForLogin {false};
        bool hasRequireForLogin {false};
        bool requireForKiosk {false};
        bool hasRequireForKiosk {false};
        // update-device-settings / rollback-device-settings
        std::string scope;
        std::string summary;
        struct Setting {
            std::string name;
            std::string type;
            std::string value;
        };
        std::vector<Setting> settings;
        std::vector<std::string> unsetKeys;
        std::string guestPasscode;
        long long targetRevisionId {0};
        bool hasTargetRevision {false};
        // update-user-role: admin or user
        std::string role;
        // power: reboot, poweroff or suspend
        std::string powerAction;
    };

    const char* actionName(Kind kind);

    // The source the supervisor expects from this child: "onboarding", "chooser"
    // or the live profile id.
    std::string source();

    // True when the launcher provided the session request path and nonce.
    bool isAvailable();
    std::string unavailableReason();

    // The exact wire form, with the optional fields omitted when empty.
    std::string buildRequest(const Request& request,
                             const std::string& requestId,
                             const std::string& nonce,
                             const std::string& sourceId);

    // Mirrors the supervisor's per-action field rules, so the UI cannot produce
    // a request the authority must refuse for shape reasons.
    bool validate(const Request& request, std::string& error);

    // Validates, publishes atomically and asks the frontend to exit. False with
    // a reason leaves the session untouched: nothing was written.
    bool publish(const Request& request, std::string& error);

    void resetForTesting();
    void setFileOperationsForTesting(ProfileState::FileOperations& files);
    void setQuitHandlerForTesting(std::function<void()> handler);
    void setRequestIdForTesting(const std::string& requestId);
} // namespace SessionAction

#endif // ES_APP_PROFILES_SESSION_ACTION_H
