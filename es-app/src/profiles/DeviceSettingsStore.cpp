//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceSettingsStore.cpp
//

#include "profiles/DeviceSettingsStore.h"

#include "Log.h"

#include <sqlite3.h>

#include <cstdlib>

namespace
{
    bool sInitialized {false};
    bool sActive {false};
    std::string sPath;

    constexpr int sBusyTimeoutMs {5000};

    class ReadOnlyDatabase
    {
    public:
        ReadOnlyDatabase(const std::string& path, std::string& error)
        {
            const int status {
                sqlite3_open_v2(path.c_str(), &mDatabase,
                                SQLITE_OPEN_READONLY | SQLITE_OPEN_NOFOLLOW, nullptr)};
            if (status != SQLITE_OK) {
                error = mDatabase != nullptr ? sqlite3_errmsg(mDatabase) : "open failed";
                if (mDatabase != nullptr) {
                    sqlite3_close(mDatabase);
                    mDatabase = nullptr;
                }
                return;
            }
            sqlite3_busy_timeout(mDatabase, sBusyTimeoutMs);
        }

        ~ReadOnlyDatabase()
        {
            if (mDatabase != nullptr)
                sqlite3_close(mDatabase);
        }

        ReadOnlyDatabase(const ReadOnlyDatabase&) = delete;
        ReadOnlyDatabase& operator=(const ReadOnlyDatabase&) = delete;

        sqlite3* handle() const { return mDatabase; }
        bool resolved() const { return mDatabase != nullptr; }

    private:
        sqlite3* mDatabase {nullptr};
    };

    bool prepare(sqlite3* database, const char* sql, sqlite3_stmt** statement, std::string& error)
    {
        if (sqlite3_prepare_v2(database, sql, -1, statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(database);
            return false;
        }
        return true;
    }

    bool readRevisionRow(sqlite3_stmt* statement, DeviceSettings::Revision& revision)
    {
        revision.id = sqlite3_column_int64(statement, 0);
        const unsigned char* scope = sqlite3_column_text(statement, 1);
        revision.scope = scope != nullptr ? reinterpret_cast<const char*>(scope) : "";
        revision.hasParent = sqlite3_column_type(statement, 2) != SQLITE_NULL;
        revision.parentId = revision.hasParent ? sqlite3_column_int64(statement, 2) : 0;
        const unsigned char* actor = sqlite3_column_text(statement, 3);
        revision.actorId = actor != nullptr ? reinterpret_cast<const char*>(actor) : "";
        const unsigned char* summary = sqlite3_column_text(statement, 4);
        revision.summary = summary != nullptr ? reinterpret_cast<const char*>(summary) : "";
        const unsigned char* created = sqlite3_column_text(statement, 5);
        revision.createdAt = created != nullptr ? reinterpret_cast<const char*>(created) : "";
        return true;
    }
} // namespace

namespace DeviceSettings
{
    void initialize()
    {
        if (sInitialized)
            return;
        sInitialized = true;

        const char* path {std::getenv("NITROPIE_DEVICE_DB")};
        if (path != nullptr && *path != '\0') {
            sPath = path;
            sActive = true;
        }
        // No emulator child may inherit the device database.
        unsetenv("NITROPIE_DEVICE_DB");
    }

    bool active()
    {
        initialize();
        return sActive;
    }

    const std::string& path()
    {
        initialize();
        return sPath;
    }

    bool readScope(const std::string& scope, std::vector<Setting>& settings, std::string& error)
    {
        initialize();
        settings.clear();
        if (!sActive) {
            error = "the device database is not available";
            return false;
        }
        ReadOnlyDatabase database {sPath, error};
        if (!database.resolved())
            return false;
        sqlite3_stmt* statement {nullptr};
        if (!prepare(database.handle(),
                     "SELECT key, value_type, value_text, enforced FROM global_settings "
                     "WHERE scope = ?1 ORDER BY key",
                     &statement, error))
            return false;
        sqlite3_bind_text(statement, 1, scope.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(statement) == SQLITE_ROW) {
            Setting setting;
            const unsigned char* name = sqlite3_column_text(statement, 0);
            const unsigned char* type = sqlite3_column_text(statement, 1);
            const unsigned char* value = sqlite3_column_text(statement, 2);
            setting.name = name != nullptr ? reinterpret_cast<const char*>(name) : "";
            setting.type = type != nullptr ? reinterpret_cast<const char*>(type) : "";
            setting.value = value != nullptr ? reinterpret_cast<const char*>(value) : "";
            setting.enforced = sqlite3_column_int(statement, 3) != 0;
            settings.emplace_back(std::move(setting));
        }
        const int status {sqlite3_finalize(statement)};
        if (status != SQLITE_OK) {
            error = sqlite3_errmsg(database.handle());
            return false;
        }
        return true;
    }

    bool readRevisions(const std::string& scope,
                       std::vector<Revision>& revisions,
                       std::string& error)
    {
        initialize();
        revisions.clear();
        if (!sActive) {
            error = "the device database is not available";
            return false;
        }
        ReadOnlyDatabase database {sPath, error};
        if (!database.resolved())
            return false;
        sqlite3_stmt* statement {nullptr};
        if (!prepare(database.handle(),
                     "SELECT id, scope, parent_id, actor_id, summary, created_at "
                     "FROM revisions WHERE scope = ?1 ORDER BY id DESC",
                     &statement, error))
            return false;
        sqlite3_bind_text(statement, 1, scope.c_str(), -1, SQLITE_TRANSIENT);
        while (sqlite3_step(statement) == SQLITE_ROW) {
            Revision revision;
            readRevisionRow(statement, revision);
            revisions.emplace_back(std::move(revision));
        }
        const int status {sqlite3_finalize(statement)};
        if (status != SQLITE_OK) {
            error = sqlite3_errmsg(database.handle());
            return false;
        }
        return true;
    }

    bool readHead(const std::string& scope, Revision& revision, std::string& error)
    {
        initialize();
        if (!sActive) {
            error = "the device database is not available";
            return false;
        }
        ReadOnlyDatabase database {sPath, error};
        if (!database.resolved())
            return false;
        sqlite3_stmt* statement {nullptr};
        if (!prepare(database.handle(),
                     "SELECT r.id, r.scope, r.parent_id, r.actor_id, r.summary, r.created_at "
                     "FROM scope_heads AS h JOIN revisions AS r ON r.id = h.revision_id "
                     "WHERE h.scope = ?1",
                     &statement, error))
            return false;
        sqlite3_bind_text(statement, 1, scope.c_str(), -1, SQLITE_TRANSIENT);
        const int status {sqlite3_step(statement)};
        if (status != SQLITE_ROW) {
            error = status == SQLITE_DONE ? "the scope has no head" : sqlite3_errmsg(database.handle());
            sqlite3_finalize(statement);
            return false;
        }
        readRevisionRow(statement, revision);
        if (sqlite3_finalize(statement) != SQLITE_OK) {
            error = sqlite3_errmsg(database.handle());
            return false;
        }
        return true;
    }

    void resetForTesting()
    {
        sInitialized = false;
        sActive = false;
        sPath.clear();
    }
} // namespace DeviceSettings
