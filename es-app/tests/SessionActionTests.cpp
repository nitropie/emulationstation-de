//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SessionActionTests.cpp
//
//  The `nitropie.session-request` writer: the exact wire form, the per-action
//  field rules the supervisor enforces, the source the launcher expects, and
//  the atomic publish that reports a failure instead of a half-written request.
//

#include "TestHarness.h"

#include "profiles/ProfileStateFile.h"
#include "profiles/SessionAction.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sNonce {"aaaabbbbccccddddeeeeffff00001111"};
    constexpr const char* sRequestId {"00112233445566778899aabbccddeeff"};
    constexpr const char* sUserA {"11111111-1111-4111-8111-111111111111"};

    class Environment
    {
    public:
        Environment(const std::string& mode, const std::string& root, const bool onboarding)
        {
            set("NITROPIE_SESSION_NONCE", sNonce);
            set("NITROPIE_SESSION_MODE", mode);
            if (!root.empty())
                set("NITROPIE_SWITCH_REQUEST", root + "/session-request.json");
            if (onboarding)
                set("NITROPIE_ONBOARDING", "1");
            else
                unset("NITROPIE_ONBOARDING");
            SessionAction::resetForTesting();
            SessionAction::setRequestIdForTesting(sRequestId);
        }

        ~Environment()
        {
            unset("NITROPIE_SESSION_NONCE");
            unset("NITROPIE_SESSION_MODE");
            unset("NITROPIE_SWITCH_REQUEST");
            unset("NITROPIE_ONBOARDING");
            unset("NITROPIE_PROFILE_ID");
            SessionAction::resetForTesting();
        }

    private:
        static void set(const char* name, const std::string& value) { setenv(name, value.c_str(), 1); }
        static void unset(const char* name) { unsetenv(name); }
    };

    std::string readFile(const fs::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
    }
} // namespace

TEST_CASE(sessionActionBuildsTheExactCreateAdminRequest)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::CreateAdmin;
    request.displayName = "D\u00e1vid \"Kid\"";
    request.avatar = "dog";
    request.passcode = "1122343465";

    const std::string bytes {SessionAction::buildRequest(request, sRequestId, sNonce,
                                                        "onboarding")};
    EXPECT(bytes ==
           "{\"action\":\"create-admin\",\"avatar\":\"dog\",\"displayName\":\"D\u00e1vid \\\"Kid\\\"\","
           "\"passcode\":\"1122343465\",\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"onboarding\",\"version\":1}\n");

    // Control characters are escaped, not emitted raw.
    request.displayName = std::string {"tab\there"};
    const std::string escaped {SessionAction::buildRequest(request, sRequestId, sNonce,
                                                          "onboarding")};
    EXPECT(escaped.find("tab\\there") != std::string::npos);
    EXPECT(escaped.find("tab\there") == std::string::npos);

    std::string error;
    EXPECT(SessionAction::validate(request, error));
    EXPECT(error.empty());
}

TEST_CASE(sessionActionBuildsTheRpcEnvelopeForLiveMutations)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::UpdateProfile;
    request.displayName = "New Name";
    request.avatar = "cat";

    const std::string bytes {SessionAction::buildRpcRequest(request, sRequestId, sNonce, sUserA)};
    EXPECT(bytes ==
           "{\"action\":\"update-profile\",\"payload\":{\"avatar\":\"cat\","
           "\"displayName\":\"New Name\"},\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.rpc-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\",\"version\":1}\n");
}

TEST_CASE(sessionActionScrubsTheEmulatorCredentialsAndKeepsWorking)
{
    setenv("NITROPIE_SESSION_NONCE", sNonce, 1);
    setenv("NITROPIE_DAEMON_SOCKET", "/run/nitropied.sock", 1);
    setenv("NITROPIE_SWITCH_REQUEST", "/tmp/es-de-test/session-request.json", 1);
    setenv("NITROPIE_SESSION_MODE", "profile", 1);
    setenv("NITROPIE_PROFILE_ID", sUserA, 1);
    SessionAction::resetForTesting();
    EXPECT(SessionAction::isAvailable());
    SessionAction::scrubForEmulators();
    EXPECT(getenv("NITROPIE_SESSION_NONCE") == nullptr);
    EXPECT(getenv("NITROPIE_DAEMON_SOCKET") == nullptr);
    // The cached session still accepts a transition after the scrub.
    EXPECT(SessionAction::isAvailable());
    unsetenv("NITROPIE_SESSION_NONCE");
    unsetenv("NITROPIE_DAEMON_SOCKET");
    unsetenv("NITROPIE_SWITCH_REQUEST");
    unsetenv("NITROPIE_SESSION_MODE");
    unsetenv("NITROPIE_PROFILE_ID");
    SessionAction::resetForTesting();
}

TEST_CASE(sessionActionOmitsEmptyOptionalFields)
{
    SessionAction::Request request;
    request.kind = SessionAction::Kind::SelectGuest;
    const std::string bytes {SessionAction::buildRequest(request, sRequestId, sNonce,
                                                        "chooser")};
    EXPECT(bytes ==
           "{\"action\":\"select-guest\",\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"chooser\",\"version\":1}\n");
    for (const char* absent : {"\"avatar\"", "\"displayName\"", "\"passcode\"", "\"powerAction\"",
                               "\"targetUserId\""}) {
        EXPECT(bytes.find(absent) == std::string::npos);
    }
}

TEST_CASE(sessionActionValidatesThePerActionFields)
{
    std::string error;
    SessionAction::Request request;

    // select-profile needs a canonical target and accepts an optional passcode.
    request.kind = SessionAction::Kind::SelectProfile;
    EXPECT(!SessionAction::validate(request, error));
    EXPECT(!error.empty());
    request.targetUserId = "not-a-uuid";
    EXPECT(!SessionAction::validate(request, error));
    request.targetUserId = sUserA;
    EXPECT(SessionAction::validate(request, error));
    request.passcode = "12345";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode = "123456";
    EXPECT(SessionAction::validate(request, error));
    request.displayName = "extra";
    EXPECT(!SessionAction::validate(request, error));

    // create-admin requires name, avatar and a valid passcode.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::CreateAdmin;
    EXPECT(!SessionAction::validate(request, error));
    request.displayName = "Admin";
    request.avatar = "dog";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode = "1122343465";
    EXPECT(SessionAction::validate(request, error));

    // create-user requires name and avatar; the passcode is optional.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::CreateUser;
    EXPECT(!SessionAction::validate(request, error));
    request.displayName = "Player";
    request.avatar = "cat";
    EXPECT(SessionAction::validate(request, error));
    request.passcode = "123456";
    EXPECT(SessionAction::validate(request, error));
    request.targetUserId = sUserA;
    EXPECT(!SessionAction::validate(request, error));

    // power accepts only the three supervisor actions.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::Power;
    EXPECT(!SessionAction::validate(request, error));
    for (const char* action : {"reboot", "poweroff", "suspend"}) {
        request.powerAction = action;
        EXPECT(SessionAction::validate(request, error));
    }
    request.powerAction = "shutdown";
    EXPECT(!SessionAction::validate(request, error));

    // set-passcode is self-only: the supervisor decides who the live session
    // is, so the request carries nothing but the digits it must commit.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::SetPasscode;
    EXPECT(!SessionAction::validate(request, error));
    request.passcode = "12345";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode = "123456";
    EXPECT(SessionAction::validate(request, error));
    request.targetUserId = sUserA;
    EXPECT(!SessionAction::validate(request, error));

    // The profile security controls are shaped here exactly as the supervisor
    // receives them: clear and flags are independent, and a login-off is a
    // normal user control (the supervisor enforces the admin lock).
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::SetPasscode;
    request.hasClearPasscode = true;
    request.clearPasscode = true;
    EXPECT(SessionAction::validate(request, error));
    request.passcode = "123456";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode.clear();
    request.hasRequireForKiosk = true;
    request.requireForKiosk = true;
    EXPECT(!SessionAction::validate(request, error));

    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::SetPasscode;
    request.hasRequireForLogin = true;
    request.requireForLogin = false;
    EXPECT(SessionAction::validate(request, error));
    request.hasClearPasscode = true;
    request.clearPasscode = true;
    EXPECT(SessionAction::validate(request, error));
    request.hasClearPasscode = false;
    request.clearPasscode = false;
    request.passcode = "123456";
    EXPECT(SessionAction::validate(request, error));
    request.requireForLogin = true;
    request.hasRequireForKiosk = true;
    request.requireForKiosk = true;
    EXPECT(SessionAction::validate(request, error));

    // update-profile is self-only metadata with at least one field.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::UpdateProfile;
    EXPECT(!SessionAction::validate(request, error));
    request.displayName = "Renamed";
    EXPECT(SessionAction::validate(request, error));
    request.avatar = "cat";
    EXPECT(SessionAction::validate(request, error));
    request.targetUserId = sUserA;
    EXPECT(!SessionAction::validate(request, error));
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::UpdateProfile;
    request.avatar = "cat";
    EXPECT(SessionAction::validate(request, error));

    // delete-user names its target; only an admin fills the passcode.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::DeleteUser;
    EXPECT(!SessionAction::validate(request, error));
    request.targetUserId = sUserA;
    EXPECT(SessionAction::validate(request, error));
    request.passcode = "123456";
    EXPECT(SessionAction::validate(request, error));
    request.passcode = "12ab";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode.clear();
    request.powerAction = "reboot";
    EXPECT(!SessionAction::validate(request, error));

    // logout carries no fields, except the Guest exit passcode.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::Logout;
    EXPECT(SessionAction::validate(request, error));
    request.passcode = "12345";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode = "1122343465";
    EXPECT(SessionAction::validate(request, error));
    request.passcode.clear();
    request.displayName = "extra";
    EXPECT(!SessionAction::validate(request, error));
}

TEST_CASE(sessionActionBuildsDeviceSettingsRequests)
{
    SessionAction::Request update;
    update.kind = SessionAction::Kind::UpdateDeviceSettings;
    update.scope = "global_unprivileged";
    update.summary = "Set brightness";
    update.settings.push_back(
        SessionAction::Request::Setting {"DisplayBrightness", "int", "50"});
    EXPECT(SessionAction::buildRequest(update, sRequestId, sNonce, sUserA) ==
           "{\"action\":\"update-device-settings\","
           "\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"scope\":\"global_unprivileged\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"settings\":[{\"name\":\"DisplayBrightness\",\"type\":\"int\","
           "\"value\":\"50\"}],"
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\","
           "\"summary\":\"Set brightness\",\"version\":1}\n");

    SessionAction::Request rollback;
    rollback.kind = SessionAction::Kind::RollbackDeviceSettings;
    rollback.scope = "global_privileged";
    rollback.targetRevisionId = 7;
    rollback.hasTargetRevision = true;
    EXPECT(SessionAction::buildRequest(rollback, sRequestId, sNonce, sUserA) ==
           "{\"action\":\"rollback-device-settings\","
           "\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"scope\":\"global_privileged\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\","
           "\"targetRevisionId\":7,\"version\":1}\n");
}

TEST_CASE(sessionActionValidatesDeviceSettingsRequests)
{
    std::string error;
    SessionAction::Request update;
    update.kind = SessionAction::Kind::UpdateDeviceSettings;
    EXPECT(!SessionAction::validate(update, error));
    update.scope = "global_unprivileged";
    update.summary = "Set";
    EXPECT(!SessionAction::validate(update, error));
    update.settings.push_back(
        SessionAction::Request::Setting {"DisplayBrightness", "int", "50"});
    EXPECT(SessionAction::validate(update, error));
    update.settings[0].value = "not-an-int";
    EXPECT(!SessionAction::validate(update, error));
    update.settings[0].value = "50";
    update.settings[0].name = "GuestPasscodeHash";
    EXPECT(!SessionAction::validate(update, error));
    update.settings[0].name = "ROMDirectory";
    EXPECT(!SessionAction::validate(update, error));

    update.settings.clear();
    update.scope = "global_privileged";
    update.guestPasscode = "654321";
    EXPECT(SessionAction::validate(update, error));
    update.guestPasscode = "12345";
    EXPECT(!SessionAction::validate(update, error));
    update.guestPasscode.clear();
    update.scope = "seed_defaults";
    update.guestPasscode = "654321";
    EXPECT(!SessionAction::validate(update, error));

    SessionAction::Request rollback;
    rollback.kind = SessionAction::Kind::RollbackDeviceSettings;
    rollback.scope = "global_privileged";
    EXPECT(!SessionAction::validate(rollback, error));
    rollback.targetRevisionId = 4;
    rollback.hasTargetRevision = true;
    EXPECT(SessionAction::validate(rollback, error));
    rollback.settings.push_back(
        SessionAction::Request::Setting {"EnableGuestProfile", "bool", "false"});
    EXPECT(!SessionAction::validate(rollback, error));

    SessionAction::Request logout = SessionAction::Request {};
    logout.kind = SessionAction::Kind::Logout;
    logout.scope = "global_unprivileged";
    EXPECT(!SessionAction::validate(logout, error));
}

TEST_CASE(sessionActionBuildsTheFirstLoginAndLogoutRequests)
{
    SessionAction::Request setPasscode;
    setPasscode.kind = SessionAction::Kind::SetPasscode;
    setPasscode.passcode = "1122343465";
    EXPECT(SessionAction::buildRequest(setPasscode, sRequestId, sNonce, sUserA) ==
           "{\"action\":\"set-passcode\",\"passcode\":\"1122343465\","
           "\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\",\"version\":1}\n");

    SessionAction::Request security;
    security.kind = SessionAction::Kind::SetPasscode;
    security.hasClearPasscode = true;
    security.clearPasscode = true;
    security.hasRequireForKiosk = true;
    security.requireForKiosk = false;
    EXPECT(SessionAction::buildRequest(security, sRequestId, sNonce, sUserA) ==
           "{\"action\":\"set-passcode\",\"clearPasscode\":true,"
           "\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"requireForKiosk\":false,"
           "\"schema\":\"nitropie.session-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\",\"version\":1}\n");

    SessionAction::Request rename;
    rename.kind = SessionAction::Kind::UpdateProfile;
    rename.displayName = "Renamed";
    rename.avatar = "cat";
    EXPECT(SessionAction::buildRequest(rename, sRequestId, sNonce, sUserA) ==
           "{\"action\":\"update-profile\",\"avatar\":\"cat\","
           "\"displayName\":\"Renamed\","
           "\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\",\"version\":1}\n");

    SessionAction::Request deleteUser;
    deleteUser.kind = SessionAction::Kind::DeleteUser;
    deleteUser.targetUserId = sUserA;
    deleteUser.passcode = "123456";
    EXPECT(SessionAction::buildRequest(deleteUser, sRequestId, sNonce, sUserA) ==
           "{\"action\":\"delete-user\",\"passcode\":\"123456\","
           "\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\","
           "\"targetUserId\":\"11111111-1111-4111-8111-111111111111\",\"version\":1}\n");

    SessionAction::Request logout;
    logout.kind = SessionAction::Kind::Logout;
    EXPECT(SessionAction::buildRequest(logout, sRequestId, sNonce, sUserA) ==
           "{\"action\":\"logout\",\"requestId\":\"00112233445566778899aabbccddeeff\","
           "\"schema\":\"nitropie.session-request\","
           "\"sessionNonce\":\"aaaabbbbccccddddeeeeffff00001111\","
           "\"sourceProfileId\":\"11111111-1111-4111-8111-111111111111\",\"version\":1}\n");
}

TEST_CASE(sessionActionSourceFollowsTheLauncherEnvironment)
{
    const fs::path root {fs::temp_directory_path() / "es-de-session-action-source"};
    fs::remove_all(root);
    fs::create_directories(root);
    {
        Environment environment {"chooser", root.string(), false};
        EXPECT(SessionAction::source() == "chooser");
        EXPECT(SessionAction::isAvailable());
    }
    {
        Environment environment {"chooser", root.string(), true};
        EXPECT(SessionAction::source() == "onboarding");
    }
    {
        Environment environment {"profile", root.string(), false};
        setenv("NITROPIE_PROFILE_ID", sUserA, 1);
        SessionAction::resetForTesting();
        EXPECT(SessionAction::source() == sUserA);
    }
    {
        Environment environment {"chooser", "", false};
        EXPECT(!SessionAction::isAvailable());
        EXPECT(SessionAction::unavailableReason().find("request path") != std::string::npos);
        std::string error;
        SessionAction::Request request;
        request.kind = SessionAction::Kind::SelectGuest;
        EXPECT(!SessionAction::publish(request, error));
        EXPECT(error.find("request path") != std::string::npos);
    }
    fs::remove_all(root);
}

TEST_CASE(sessionActionPublishesAtomicallyAndReportsFailure)
{
    const fs::path root {fs::temp_directory_path() / "es-de-session-action-publish"};
    fs::remove_all(root);
    fs::create_directories(root);
    {
        Environment environment {"onboarding", root.string(), true};
        int quits {0};
        SessionAction::setQuitHandlerForTesting([&quits] { ++quits; });

        SessionAction::Request request;
        request.kind = SessionAction::Kind::CreateAdmin;
        request.displayName = "Admin";
        request.avatar = "dog";
        request.passcode = "1122343465";

        std::string error;
        EXPECT(SessionAction::publish(request, error));
        EXPECT(error.empty());
        EXPECT(quits == 1);

        const std::string written {readFile(root / "session-request.json")};
        EXPECT(written == SessionAction::buildRequest(request, sRequestId, sNonce,
                                                      "onboarding"));
        // The temp file never survives a successful publish.
        EXPECT(!fs::exists(root / "session-request.json.tmp"));

        // A shape the supervisor would refuse is refused here too, and nothing
        // is written or published.
        fs::remove(root / "session-request.json");
        quits = 0;
        SessionAction::Request invalid;
        invalid.kind = SessionAction::Kind::CreateUser;
        invalid.displayName = "Player";
        EXPECT(!SessionAction::publish(invalid, error));
        EXPECT(!error.empty());
        EXPECT(quits == 0);
        EXPECT(!fs::exists(root / "session-request.json"));
    }
    {
        // A missing session directory cannot be published into: the publish
        // fails, no request is left behind and no quit is issued.
        Environment environment {"chooser", (root / "missing").string(), false};
        int quits {0};
        SessionAction::setQuitHandlerForTesting([&quits] { ++quits; });
        SessionAction::Request request;
        request.kind = SessionAction::Kind::SelectGuest;
        std::string error;
        EXPECT(!SessionAction::publish(request, error));
        EXPECT(!error.empty());
        EXPECT(quits == 0);
        EXPECT(!fs::exists(root / "missing" / "session-request.json"));
    }
    fs::remove_all(root);
}

TEST_CASE(sessionActionValidatesUserRoleAndFactoryReset)
{
    std::string error;

    // update-user-role needs a canonical target and an admin|user role; it never
    // carries a passcode (the supervisor does not require re-entry for a role change).
    SessionAction::Request request;
    request.kind = SessionAction::Kind::UpdateUserRole;
    EXPECT(!SessionAction::validate(request, error));
    request.targetUserId = sUserA;
    EXPECT(!SessionAction::validate(request, error));
    request.role = "owner";
    EXPECT(!SessionAction::validate(request, error));
    request.role = "admin";
    EXPECT(SessionAction::validate(request, error));
    request.passcode = "123456";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode.clear();
    request.displayName = "extra";
    EXPECT(!SessionAction::validate(request, error));
    request.displayName.clear();

    // The wire form names the action and carries the role.
    const std::string bytes {SessionAction::buildRequest(request, sRequestId, sNonce, sUserA)};
    EXPECT(bytes.find("\"action\":\"update-user-role\"") != std::string::npos);
    EXPECT(bytes.find("\"role\":\"admin\"") != std::string::npos);
    EXPECT(bytes.find("\"targetUserId\":\"" + std::string {sUserA} + "\"") !=
           std::string::npos);

    // factory-reset requires a valid passcode and carries nothing else.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::FactoryReset;
    EXPECT(!SessionAction::validate(request, error));
    request.passcode = "12345";
    EXPECT(!SessionAction::validate(request, error));
    request.passcode = "123456";
    EXPECT(SessionAction::validate(request, error));
    request.targetUserId = sUserA;
    EXPECT(!SessionAction::validate(request, error));
    request.targetUserId.clear();

    // A role field is invalid on every other action.
    request = SessionAction::Request {};
    request.kind = SessionAction::Kind::DeleteUser;
    request.targetUserId = sUserA;
    request.role = "admin";
    EXPECT(!SessionAction::validate(request, error));
}
