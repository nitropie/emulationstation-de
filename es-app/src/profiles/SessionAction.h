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
#include <optional>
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
        std::optional<bool> enforced;
        std::vector<std::string> unsetKeys;
        std::string guestPasscode;
        long long targetRevisionId {0};
        bool hasTargetRevision {false};
        // update-user-role: admin or user
        std::string role;
        // power: reboot, poweroff or suspend
        std::string powerAction;
    };

    // The live RPC reply, when the caller needs the committed state (the
    // security screen and the kiosk exit gate). The passcode hash is present
    // only for a successful set-passcode and is never logged or persisted.
    struct Result {
        bool hasProfile {false};
        std::string profileId;
        std::string displayName;
        std::string role;
        bool profileRequireForLogin {false};
        bool profileRequireForKiosk {false};
        bool profileHasPasscode {false};

        bool hasGates {false};
        bool gateRequireForLogin {false};
        bool gateRequireForKiosk {false};
        bool gateHasPasscode {false};
        std::string passcodeHash;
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

    // The same fields as buildRequest, nested under the RPC envelope.
    std::string buildRpcRequest(const Request& request,
                                const std::string& requestId,
                                const std::string& nonce,
                                const std::string& sourceId);

    // Mirrors the supervisor's per-action field rules, so the UI cannot produce
    // a request the authority must refuse for shape reasons.
    bool validate(const Request& request, std::string& error);

    // Live mutations go to the daemon socket and keep the frontend running;
    // transitions still publish the switch-request file and ask it to exit.
    // False with a reason leaves the session untouched.
    bool publish(const Request& request, std::string& error, Result* result = nullptr);

    // Removes the session credentials from the environment before an emulator
    // is spawned. The values are cached first, so later live mutations and
    // switches keep working in this process.
    void scrubForEmulators();

    void resetForTesting();
    void setFileOperationsForTesting(ProfileState::FileOperations& files);
    void setQuitHandlerForTesting(std::function<void()> handler);
    void setRequestIdForTesting(const std::string& requestId);
} // namespace SessionAction

#endif // ES_APP_PROFILES_SESSION_ACTION_H
