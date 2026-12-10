//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceSettingsStoreTests.cpp
//

#include "TestHarness.h"

#include "NitropiedMockServer.h"
#include "profiles/DaemonRpcSession.h"
#include "profiles/DeviceSettingsStore.h"
#include "profiles/ProfileSession.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    constexpr const char* sNonce {"ffffffffffffffffffffffffffffffff"};
    constexpr const char* sProfileId {"11111111-1111-4111-8111-111111111111"};

    std::string readFixture(const char* name)
    {
        std::ifstream file {std::string {ES_CORE_TEST_DATA_DIR} + "/" + name};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
    }

    class Environment
    {
    public:
        Environment(const std::string& socket, const std::string& source = "profile")
        {
            if (socket.empty())
                unsetenv("NITROPIE_DAEMON_SOCKET");
            else
                setenv("NITROPIE_DAEMON_SOCKET", socket.c_str(), 1);
            setenv("NITROPIE_SESSION_NONCE", sNonce, 1);
            unsetenv("NITROPIE_ONBOARDING");
            unsetenv("NITROPIE_SESSION_MODE");
            if (source == "chooser")
                setenv("NITROPIE_SESSION_MODE", "chooser", 1);
            else if (source == "onboarding")
                setenv("NITROPIE_ONBOARDING", "1", 1);
            else if (source == "guest")
                setenv("NITROPIE_PROFILE_ID", ProfileSession::GUEST_PROFILE_ID, 1);
            else
                setenv("NITROPIE_PROFILE_ID", sProfileId, 1);
            DaemonRpcSession::resetForTesting();
            DeviceSettings::resetForTesting();
        }

        ~Environment()
        {
            unsetenv("NITROPIE_DAEMON_SOCKET");
            unsetenv("NITROPIE_SESSION_NONCE");
            unsetenv("NITROPIE_PROFILE_ID");
            unsetenv("NITROPIE_ONBOARDING");
            unsetenv("NITROPIE_SESSION_MODE");
            DaemonRpcSession::resetForTesting();
            DeviceSettings::resetForTesting();
        }
    };
} // namespace

TEST_CASE(deviceSettingsStoreReadsGoldenScope)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setActionResult("device-settings-scope",
                           readFixture("device-settings-scope.golden.json"));
    server.start();
    Environment environment {server.socketPath()};
    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(DeviceSettings::active());
    EXPECT(DeviceSettings::readScope("global_privileged", settings, error));
    EXPECT(error.empty());
    EXPECT(settings.size() == 3);
    EXPECT(settings[0].name == "AllowSelfSignup");
    EXPECT(settings[0].type == "bool");
    EXPECT(settings[0].value == "true");
    EXPECT(!settings[0].enforced);
    EXPECT(settings[1].name == "EnableGuestProfile");
    EXPECT(settings[2].name == "GuestRequirePasscode");
}

TEST_CASE(deviceSettingsStoreReadsGoldenRevisions)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setActionResult("device-settings-revisions",
                           readFixture("device-settings-revisions.golden.json"));
    server.start();
    Environment environment {server.socketPath()};
    std::vector<DeviceSettings::Revision> revisions;
    std::string error;
    EXPECT(DeviceSettings::readRevisions("defaults", revisions, error));
    EXPECT(error.empty());
    EXPECT(revisions.size() == 2);
    EXPECT(revisions[0].id == 4);
    EXPECT(revisions[0].scope == "defaults");
    EXPECT(revisions[0].hasParent);
    EXPECT(revisions[0].parentId == 3);
    EXPECT(revisions[0].actorId == "11111111-1111-4111-8111-111111111111");
    EXPECT(revisions[0].summary == "Changed the theme");
    EXPECT(revisions[0].createdAt == "2026-12-01T01:00:00Z");
    EXPECT(revisions[1].id == 3);
    EXPECT(!revisions[1].hasParent);
    EXPECT(revisions[1].parentId == 0);
    EXPECT(revisions[1].actorId == "system");
}

TEST_CASE(deviceSettingsStoreReadsGoldenHead)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setActionResult("device-settings-head", readFixture("device-settings-head.golden.json"));
    server.start();
    Environment environment {server.socketPath()};
    DeviceSettings::Revision head;
    std::string error;
    EXPECT(DeviceSettings::readHead("defaults", head, error));
    EXPECT(error.empty());
    EXPECT(head.id == 4);
    EXPECT(head.scope == "defaults");
    EXPECT(head.hasParent);
    EXPECT(head.parentId == 3);
    EXPECT(head.actorId == "11111111-1111-4111-8111-111111111111");
    EXPECT(head.summary == "Changed the theme");
    EXPECT(head.createdAt == "2026-12-01T01:00:00Z");
}

TEST_CASE(deviceSettingsStorePropagatesRefusedHead)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setCommandRefusal("the defaults scope has no head");
    server.start();
    Environment environment {server.socketPath()};
    DeviceSettings::Revision head;
    std::string error;
    EXPECT(!DeviceSettings::readHead("defaults", head, error));
    EXPECT(error == "the defaults scope has no head");
}

TEST_CASE(deviceSettingsStoreRejectsMalformedReply)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setMalformedReply(true);
    server.start();
    Environment environment {server.socketPath()};
    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(!DeviceSettings::readScope("defaults", settings, error));
    EXPECT(!error.empty());
}

TEST_CASE(deviceSettingsStoreReadsEnforcedFlag)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setActionResult(
        "device-settings-scope",
        R"({"scope":"defaults","settings":[{"name":"Theme","type":"string","value":"dark","enforced":true}]})");
    server.start();
    Environment environment {server.socketPath()};
    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(DeviceSettings::readScope("defaults", settings, error));
    EXPECT(settings.size() == 1);
    EXPECT(settings[0].enforced);
}

TEST_CASE(deviceSettingsStoreRejectsMissingFields)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setActionResult(
        "device-settings-scope",
        R"({"scope":"defaults","settings":[{"name":"Theme","type":"string","enforced":false}]})");
    server.start();
    Environment environment {server.socketPath()};
    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(!DeviceSettings::readScope("defaults", settings, error));
    EXPECT(error.find("missing value") != std::string::npos);
}

TEST_CASE(deviceSettingsStoreRejectsWrongFieldTypes)
{
    NitropiedMockServer server {"device-settings", "{}"};
    server.setActionResult(
        "device-settings-scope",
        R"({"scope":"defaults","settings":[{"name":"Theme","type":"string","value":"dark","enforced":"yes"}]})");
    server.start();
    Environment environment {server.socketPath()};
    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(!DeviceSettings::readScope("defaults", settings, error));
    EXPECT(error.find("invalid enforced") != std::string::npos);
}

TEST_CASE(deviceSettingsStoreIsInactiveWithoutASession)
{
    Environment environment {""};
    EXPECT(!DeviceSettings::active());
    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(!DeviceSettings::readScope("defaults", settings, error));
    EXPECT(error == "the session daemon is not available");
}

TEST_CASE(deviceSettingsStoreIsInactiveForNonPermanentSources)
{
    for (const char* source : {"chooser", "onboarding", "guest"}) {
        Environment environment {"/tmp/device-settings-unused.sock", source};
        EXPECT(!DeviceSettings::active());
    }
}
