//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileDatabaseTestSupport.h
//
//  Shared fixtures for the tests that build a profile.db: a fixed clock, temporary directories and
//  direct row seeding for the materialized tables. Tests read the result through a separate
//  connection or a reopened ProfileDatabase, never through the object under test.
//

#ifndef ES_APP_TESTS_PROFILE_DATABASE_TEST_SUPPORT_H
#define ES_APP_TESTS_PROFILE_DATABASE_TEST_SUPPORT_H

#include "MetaData.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/RevisionStore.h"

#include <atomic>
#include <filesystem>
#include <string>
#include <system_error>

#if defined(_WIN64)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace ProfileDatabaseTestSupport
{
    class FixedClock final : public ProfileState::Clock
    {
    public:
        std::string utcTimestamp() override { return mTimestamp; }

        std::string mTimestamp {"20260101T000000"};
    };

    inline unsigned long currentProcessId()
    {
#if defined(_WIN64)
        return static_cast<unsigned long>(_getpid());
#else
        return static_cast<unsigned long>(::getpid());
#endif
    }

    inline std::filesystem::path uniqueTempDirectoryPath(const std::string& prefix)
    {
        static std::atomic<unsigned int> counter {0};
        return std::filesystem::temp_directory_path() /
               (prefix + "-" + std::to_string(currentProcessId()) + "-" +
                std::to_string(counter.fetch_add(1, std::memory_order_relaxed) + 1));
    }

    // A PID-scoped temporary directory removed when the object leaves scope.
    class TempDirectory
    {
    public:
        explicit TempDirectory(const std::string& prefix)
            : mPath {uniqueTempDirectoryPath(prefix)}
        {
            std::error_code ignored;
            std::filesystem::remove_all(mPath, ignored);
            std::filesystem::create_directories(mPath, ignored);
        }
        ~TempDirectory()
        {
            std::error_code ignored;
            std::filesystem::remove_all(mPath, ignored);
        }
        TempDirectory(const TempDirectory&) = delete;
        TempDirectory& operator=(const TempDirectory&) = delete;

        const std::filesystem::path& path() const { return mPath; }

    private:
        std::filesystem::path mPath;
    };

    inline std::filesystem::path makeTempDirectory(const std::string& prefix)
    {
        const std::filesystem::path path {uniqueTempDirectoryPath(prefix)};
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
        std::filesystem::create_directories(path, ignored);
        return path;
    }

    // The catalog keeps naming profile.json; the database lives next to it.
    inline std::filesystem::path metadataPathFor(const std::filesystem::path& databasePath)
    {
        return databasePath.parent_path() / (databasePath.stem().string() + ".json");
    }

    inline bool execute(sqlite3* db, const std::string& sql)
    {
        return sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    // Creates the v1 database at `path` (when absent) and seeds the profile_meta row. Profile
    // mode itself never seeds: a missing row stays unresolved, so a fixture has to insert it.
    // The values are plain fixture text.
    inline bool seedProfileMetadata(const std::filesystem::path& path,
                                    const std::string& profileId,
                                    const std::string& displayName = "David",
                                    const std::string& avatarId = "fox")
    {
        ProfileDatabase database {path.string()};
        if (!database.isResolved())
            return false;

        const char* sql {
            "INSERT INTO profile_meta (profile_id, display_name, avatar_id) VALUES (?, ?, ?) "
            "ON CONFLICT(profile_id) DO UPDATE SET display_name = excluded.display_name, "
            "avatar_id = excluded.avatar_id"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(database.handle(), sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, profileId.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, displayName.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 3, avatarId.c_str(), -1, SQLITE_TRANSIENT);
        const bool ok {sqlite3_step(statement) == SQLITE_DONE};
        sqlite3_finalize(statement);
        return ok;
    }

    inline bool insertPlayStatus(sqlite3* db,
                                 const std::string& system,
                                 const char* recordType,
                                 const std::string& recordPath,
                                 int favorite,
                                 int completed,
                                 long long playcount,
                                 long long playtimeSec,
                                 const std::string& lastplayed)
    {
        const char* sql {
            "INSERT INTO play_status (system, record_type, record_path, favorite, completed, "
            "playcount, playtime_sec, lastplayed) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
            "favorite = excluded.favorite, completed = excluded.completed, "
            "playcount = excluded.playcount, playtime_sec = excluded.playtime_sec, "
            "lastplayed = excluded.lastplayed"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, system.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, recordType, -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 3, recordPath.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 4, favorite);
        sqlite3_bind_int(statement, 5, completed);
        sqlite3_bind_int64(statement, 6, playcount);
        sqlite3_bind_int64(statement, 7, playtimeSec);
        if (lastplayed.empty())
            sqlite3_bind_null(statement, 8);
        else
            sqlite3_bind_text(statement, 8, lastplayed.c_str(), -1, SQLITE_TRANSIENT);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    inline bool insertGamePrefs(sqlite3* db,
                                const std::string& system,
                                const char* recordType,
                                const std::string& recordPath,
                                int hidden,
                                int hidemetadata,
                                const std::string& collectionsortname,
                                const std::string& screen,
                                const std::string& controller,
                                const std::string& altemulator)
    {
        const char* sql {
            "INSERT INTO game_prefs (system, record_type, record_path, hidden, hidemetadata, "
            "collectionsortname, screen, controller, altemulator) VALUES (?, ?, ?, ?, ?, ?, ?, ?, "
            "?) "
            "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
            "hidden = excluded.hidden, hidemetadata = excluded.hidemetadata, "
            "collectionsortname = excluded.collectionsortname, screen = excluded.screen, "
            "controller = excluded.controller, altemulator = excluded.altemulator"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, system.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 2, recordType, -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 3, recordPath.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 4, hidden);
        sqlite3_bind_int(statement, 5, hidemetadata);
        auto nullable = [&](int index, const std::string& value) {
            if (value.empty()) {
                sqlite3_bind_null(statement, index);
                return;
            }
            sqlite3_bind_text(statement, index, value.c_str(), -1, SQLITE_TRANSIENT);
        };
        nullable(6, collectionsortname);
        nullable(7, screen);
        nullable(8, controller);
        nullable(9, altemulator);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    inline bool insertSystemPrefs(sqlite3* db,
                                  const std::string& system,
                                  const std::string& alternativeEmulator,
                                  int launchOnOtherScreen)
    {
        const char* sql {
            "INSERT INTO system_prefs (system, alternative_emulator, launch_on_other_screen) "
            "VALUES (?, ?, ?) ON CONFLICT(system) DO UPDATE SET "
            "alternative_emulator = excluded.alternative_emulator, "
            "launch_on_other_screen = excluded.launch_on_other_screen"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return false;
        sqlite3_bind_text(statement, 1, system.c_str(), -1, SQLITE_TRANSIENT);
        if (alternativeEmulator.empty())
            sqlite3_bind_null(statement, 2);
        else
            sqlite3_bind_text(statement, 2, alternativeEmulator.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 3, launchOnOtherScreen);
        const int status {sqlite3_step(statement)};
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    // A MetaDataList for one record type with the given personal values applied.
    inline void applyPlayStatus(MetaDataList& record,
                                const std::string& favorite = "false",
                                const std::string& completed = "false",
                                const std::string& playcount = "0",
                                const std::string& playtime = "0",
                                const std::string& lastplayed = "0")
    {
        record.set("favorite", favorite);
        record.set("completed", completed);
        record.set("playcount", playcount);
        record.set("playtime", playtime);
        record.set("lastplayed", lastplayed);
    }

    inline void applyPrefs(MetaDataList& record,
                           const std::string& hidden = "false",
                           const std::string& hidemetadata = "false",
                           const std::string& collectionsortname = "",
                           const std::string& screen = "",
                           const std::string& controller = "",
                           const std::string& altemulator = "")
    {
        record.set("hidden", hidden);
        record.set("hidemetadata", hidemetadata);
        record.set("collectionsortname", collectionsortname);
        record.set("screen", screen);
        record.set("controller", controller);
        record.set("altemulator", altemulator);
    }
} // namespace ProfileDatabaseTestSupport

#endif // ES_APP_TESTS_PROFILE_DATABASE_TEST_SUPPORT_H
