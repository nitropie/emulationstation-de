//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceSettingsStoreTests.cpp
//
//  The DEVICE SETTINGS screens only read R/device.db. The store captures the
//  path once, removes NITROPIE_DEVICE_DB from the environment, and reads the
//  supervisor-written scopes and revisions through a read-only connection.
//

#include "TestHarness.h"

#include "profiles/DeviceSettingsStore.h"

#include <sqlite3.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    fs::path scratch(const std::string& name)
    {
        const fs::path root {fs::temp_directory_path() / ("es-de-device-settings-" + name)};
        fs::remove_all(root);
        fs::create_directories(root);
        return root;
    }

    void exec(sqlite3* database, const char* sql)
    {
        EXPECT(sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
    }

    void seed(const fs::path& path)
    {
        sqlite3* database {nullptr};
        EXPECT(sqlite3_open(path.c_str(), &database) == SQLITE_OK);
        exec(database,
             "PRAGMA user_version = 3;"
             "CREATE TABLE global_settings ("
             " scope TEXT NOT NULL, key TEXT NOT NULL, value_type TEXT NOT NULL,"
             " value_text TEXT NOT NULL, enforced INTEGER NOT NULL DEFAULT 0,"
             " PRIMARY KEY (scope, key));"
             "CREATE TABLE revisions ("
             " id INTEGER PRIMARY KEY AUTOINCREMENT, scope TEXT NOT NULL,"
             " parent_id INTEGER, actor_id TEXT, summary TEXT NOT NULL,"
             " created_at TEXT NOT NULL, snapshot TEXT NOT NULL);"
             "CREATE TABLE scope_heads (scope TEXT PRIMARY KEY, revision_id INTEGER NOT NULL);"
             "INSERT INTO global_settings (scope, key, value_type, value_text) VALUES"
             " ('global_unprivileged', 'DisplayBrightness', 'int', '50'),"
             " ('global_privileged', 'EnableGuestProfile', 'bool', 'false');"
             "INSERT INTO revisions (id, scope, parent_id, actor_id, summary, created_at, snapshot)"
             " VALUES (1, 'global_unprivileged', NULL, 'system', 'factory defaults',"
             " '2026-12-01T00:00:00Z', '{}'),"
             " (2, 'global_unprivileged', 1, 'admin', 'brightness',"
             " '2026-12-02T00:00:00Z', '{}'),"
             " (3, 'global_privileged', NULL, 'system', 'factory defaults',"
             " '2026-12-01T00:00:00Z', '{}');"
             "INSERT INTO scope_heads VALUES"
             " ('global_unprivileged', 2), ('global_privileged', 3);");
        sqlite3_close(database);
    }

    class Environment
    {
    public:
        Environment(const std::string& path)
        {
            if (!path.empty())
                setenv("NITROPIE_DEVICE_DB", path.c_str(), 1);
            else
                unsetenv("NITROPIE_DEVICE_DB");
            DeviceSettings::resetForTesting();
        }

        ~Environment()
        {
            unsetenv("NITROPIE_DEVICE_DB");
            DeviceSettings::resetForTesting();
        }
    };
} // namespace

TEST_CASE(deviceSettingsStoreReadsScopesAndRemovesTheEnvironment)
{
    const fs::path root {scratch("read")};
    const fs::path database {root / "device.db"};
    seed(database);
    Environment environment {database.string()};

    DeviceSettings::initialize();
    EXPECT(DeviceSettings::active());
    EXPECT(DeviceSettings::path() == database.string());
    EXPECT(getenv("NITROPIE_DEVICE_DB") == nullptr);

    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(DeviceSettings::readScope("global_unprivileged", settings, error));
    EXPECT(error.empty());
    EXPECT(settings.size() == 1);
    EXPECT(settings[0].name == "DisplayBrightness");
    EXPECT(settings[0].type == "int");
    EXPECT(settings[0].value == "50");

    // A later read observes a supervisor write; nothing is cached between calls.
    {
        sqlite3* writer {nullptr};
        EXPECT(sqlite3_open(database.c_str(), &writer) == SQLITE_OK);
        exec(writer, "UPDATE global_settings SET value_text = '60' "
                    "WHERE scope = 'global_unprivileged' AND key = 'DisplayBrightness';");
        sqlite3_close(writer);
        std::vector<DeviceSettings::Setting> fresh;
        EXPECT(DeviceSettings::readScope("global_unprivileged", fresh, error));
        EXPECT(fresh.size() == 1);
        EXPECT(fresh[0].value == "60");
    }

    std::vector<DeviceSettings::Setting> privileged;
    EXPECT(DeviceSettings::readScope("global_privileged", privileged, error));
    EXPECT(privileged.size() == 1);
    EXPECT(privileged[0].name == "EnableGuestProfile");
    EXPECT(privileged[0].value == "false");

    std::vector<DeviceSettings::Revision> revisions;
    EXPECT(DeviceSettings::readRevisions("global_unprivileged", revisions, error));
    EXPECT(revisions.size() == 2);
    EXPECT(revisions[0].id == 2);
    EXPECT(revisions[0].summary == "brightness");
    EXPECT(revisions[1].id == 1);

    DeviceSettings::Revision head;
    EXPECT(DeviceSettings::readHead("global_unprivileged", head, error));
    EXPECT(head.id == 2);
    fs::remove_all(root);
}

TEST_CASE(deviceSettingsStoreIsInactiveWithoutTheDatabase)
{
    Environment environment {""};
    EXPECT(!DeviceSettings::active());
    EXPECT(DeviceSettings::path().empty());
    std::vector<DeviceSettings::Setting> settings;
    std::string error;
    EXPECT(!DeviceSettings::readScope("global_unprivileged", settings, error));
    EXPECT(!error.empty());
}
