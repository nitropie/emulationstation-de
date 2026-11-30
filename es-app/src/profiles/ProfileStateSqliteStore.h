//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileStateSqliteStore.h
//
//  SQLite personal-state store for one profile and one system (design section 4).
//
//  High-churn play status is unversioned and written directly to play_status. The remaining
//  per-record preferences and the system preferences are versioned scopes, committed through the
//  profile's RevisionStore. The store owns neither the database nor the revision store: one shared
//  ProfileDatabase belongs to the profile process.
//

#ifndef ES_APP_PROFILES_PROFILE_STATE_SQLITE_STORE_H
#define ES_APP_PROFILES_PROFILE_STATE_SQLITE_STORE_H

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileStateStore.h"
#include "profiles/RevisionStore.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace ProfileState
{
    // Builds a revision payload: compact JSON with the members sorted by key. A null member is
    // written for an unset text value, so a rollback payload is complete.
    class PayloadBuilder
    {
    public:
        void setString(const std::string& key, const std::string& value);
        void setInt(const std::string& key, long long value);
        void setBool(const std::string& key, bool value);
        std::string json() const;

    private:
        std::map<std::string, std::string> mMembers;
    };

    // Payload member readers for materializers. A missing member or a wrong type is an error;
    // a JSON null text reads as empty with `isNull` set.
    bool payloadReadString(const std::string& payloadJson,
                           const std::string& key,
                           std::string& value,
                           bool& isNull,
                           std::string& error);
    bool payloadReadBool(const std::string& payloadJson,
                         const std::string& key,
                         bool& value,
                         std::string& error);
    bool payloadReadInt(const std::string& payloadJson,
                        const std::string& key,
                        long long& value,
                        std::string& error);

    class SqliteStore final : public Store
    {
    public:
        // The database and the revision store are owned by ProfileMode and shared by every
        // system's store.
        SqliteStore(Session session, ProfileDatabase& database, RevisionStore& revisions);
        // The migration converter fixes its provenance at construction; runtime call sites keep
        // the constructor above (source 'ui', per-scope summaries).
        SqliteStore(Session session,
                    ProfileDatabase& database,
                    RevisionStore& revisions,
                    RevisionSource commitSource,
                    std::string commitSummary);

        const Session& session() const override { return mSession; }
        bool isResolved() const override { return mResolved; }
        const std::vector<std::string>& loadErrors() const override { return mErrors; }
        bool recoverFromBackup() override { return false; }

        void apply(const ProfileRecordKey& key, MetaDataList& record) const override;
        bool capture(const ProfileRecordKey& key, const MetaDataList& record) override;
        FlushResult flush() override;
        bool hasPendingWrites() const override;
        bool canSwitchProfile() const override { return mResolved && !hasPendingWrites(); }

        bool hasUsableBackup() const override { return false; }
        bool hasAlternativeEmulator() const override { return mHasAlternativeEmulator; }
        const std::string& alternativeEmulator() const override { return mAlternativeEmulator; }
        void setAlternativeEmulator(const std::string& value) override;
        bool hasLaunchOnOtherScreen() const override { return mHasLaunchOnOtherScreen; }
        bool launchOnOtherScreen() const override { return mLaunchOnOtherScreen; }
        void setLaunchOnOtherScreen(bool value) override;

        // Scoped time travel. The scope must have no staged change; the other scopes and the
        // unversioned play status are untouched. The in-memory prefs of that scope are reloaded
        // from the database afterwards.
        // committed appended a rollback revision; noOp found the target already active.
        enum class RollbackOutcome { committed, noOp };
        bool rollbackGamePrefs(const ProfileRecordKey& key,
                               sqlite3_int64 targetRevId,
                               std::string& error,
                               RollbackOutcome& outcome);
        bool rollbackGamePrefs(const ProfileRecordKey& key,
                               sqlite3_int64 targetRevId,
                               std::string& error);
        bool rollbackSystemPrefs(sqlite3_int64 targetRevId, std::string& error,
                                 RollbackOutcome& outcome);
        bool rollbackSystemPrefs(sqlite3_int64 targetRevId, std::string& error);

    private:
        struct Record {
            ProfileRecordType type {ProfileRecordType::game};
            std::string path;
            // Unversioned play status.
            bool favorite {false};
            bool completed {false};
            long long playcount {0};
            long long playtimeSec {0};
            // Empty means SQL NULL, which is the declared default "0".
            std::string lastplayed;
            // Versioned per-record preferences.
            bool hidden {false};
            bool hidemetadata {false};
            std::string collectionsortname;
            std::string screen;
            std::string controller;
            std::string altemulator;
            bool hasPlayStatus {false};
            bool hasGamePrefs {false};
        };

        static std::string recordId(ProfileRecordType type, const std::string& path);
        static std::string scopeKey(ProfileRecordType type,
                                    const std::string& path,
                                    const std::string& system);
        static std::string displaySummary(ProfileRecordType type, const std::string& path);
        // The summary of a runtime commit: the changed payload fields. An explicit
        // mCommitSummary (seed, migration) wins.
        std::string runtimeSummary(RevisionScopeType scope,
                                   const std::string& key,
                                   const std::string& base,
                                   const std::string& payload) const;

        Record& recordFor(ProfileRecordType type, const std::string& path);
        const Record* findRecord(ProfileRecordType type, const std::string& path) const;

        bool load(std::string& error);
        bool flushPlayStatus(std::string& error);
        bool flushGamePrefs(std::string& error);
        bool flushSystemPrefs(std::string& error);
        bool reloadGamePrefs(ProfileRecordType type, const std::string& path, std::string& error);
        bool reloadSystemPrefs(std::string& error);
        void rebuildErrors();

        ProfileDatabase& mDatabase;
        RevisionStore& mRevisions;
        Session mSession;
        bool mResolved {true};
        std::vector<std::string> mFileErrors;
        // Capture and preference diagnostics, keyed so one entry does not erase another. Cleared
        // only when that same record or preference is captured or set cleanly again.
        std::map<std::string, std::string> mRecordEditErrors;
        std::map<std::string, std::string> mPreferenceEditErrors;
        std::vector<std::string> mErrors;

        std::map<std::string, Record> mRecords;
        std::set<std::string> mDirtyPlayStatus;
        std::set<std::string> mDirtyGamePrefs;

        bool mHasAlternativeEmulator {false};
        std::string mAlternativeEmulator;
        bool mHasLaunchOnOtherScreen {false};
        bool mLaunchOnOtherScreen {true};
        bool mSystemPrefsDirty {false};
        RevisionSource mCommitSource {RevisionSource::ui};
        // Empty keeps the runtime per-record/system summary.
        std::string mCommitSummary;
    };
} // namespace ProfileState

#endif // ES_APP_PROFILES_PROFILE_STATE_SQLITE_STORE_H
