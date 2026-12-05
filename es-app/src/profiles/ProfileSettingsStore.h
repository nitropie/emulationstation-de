//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSettingsStore.h
//
//  Profile mode's settings store: the ui_settings scope of the profile database. Load applies the
//  Nix policy first (so a policy key can never be taken from a stored row), then the active
//  revision's rows, or seeds an empty scope; the save handler commits the canonical non-default
//  payload through the shared RevisionStore. Policy and command-line keys are never written.
//

#ifndef ES_APP_PROFILES_PROFILE_SETTINGS_STORE_H
#define ES_APP_PROFILES_PROFILE_SETTINGS_STORE_H

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/RevisionStore.h"

#include <map>
#include "profiles/HistoryRefresh.h"

#include <set>
#include <string>
#include <vector>

namespace ProfileSettings
{
    struct CarriedRow {
        std::string type;
        std::string value;
    };

    // The zp2.3 canonical non-default payload. The runtime store and the migration converter call
    // this one function; no serializer is duplicated.
    std::string buildCanonicalPayload(const Settings& settings,
                                      const std::map<std::string, CarriedRow>& carried);

    // Commits one ui_settings payload with the given provenance, materializing the rows in the
    // same transaction. A no-op is a success.
    bool commitSettingsPayload(RevisionStore& revisions,
                               const std::string& payload,
                               RevisionSource source,
                               const std::string& summary,
                               std::string& error);

    class Store
    {
    public:
        // The database and the revision store are owned by ProfileMode and shared with the other
        // stores.
        Store(ProfileDatabase& database, RevisionStore& revisions);
        // The migration tool's first-start contract records one seed revision; the runtime
        // inherits live defaults and leaves the scope empty. The two-argument constructor keeps
        // the runtime behaviour.
        Store(ProfileDatabase& database, RevisionStore& revisions, bool seedOnFirstStart);
        // The migration converter fixes its provenance at construction. Runtime call sites keep
        // the constructor above and therefore source 'ui' with the standard summary.
        Store(ProfileDatabase& database,
              RevisionStore& revisions,
              RevisionSource commitSource,
              std::string commitSummary);

        bool isResolved() const { return mResolved; }
        const std::string& error() const { return mError; }

        // The settings wiring: apply the policy in memory, then the active rows or the seed of an
        // empty scope. Any failure leaves the profile unresolved and the database untouched.
        bool initialize(const Bundle& bundle, std::string& error);

        // Step 6. The handler builds the canonical payload, commits source 'ui' and treats a
        // no-op as success.
        void installSaveHandler();

        // The canonical payload of the current in-memory settings, including carried unknown rows.
        std::string buildPayload() const;
        // The revision summary of an ordinary menu commit: the changed settings keys.
        std::string runtimeSummary(const std::string& payload) const;

        // Scoped history. rollback appends a source 'rollback' revision restoring targetRevId and
        // re-applies the new head to memory. resetToSeed commits the CURRENT bundle settingsSeed.
        // Both return noOp (0 revisions) when the payload equals the active head.
        CommitResult rollback(sqlite3_int64 targetRevId,
                              ProfileHistory::Effects* effects = nullptr);
        CommitResult resetToSeed(ProfileHistory::Effects* effects = nullptr);
        // Removes one explicit override so the key inherits the live device default.
        void inheritKey(const std::string& key);
        // The factory preset of the current bundle, used by RESET TO FACTORY DEFAULT.
        bool seedValue(const std::string& key, Settings::Value& value) const;
        // Re-reads the authorization bundle and re-applies changed live defaults to every
        // inherited key. Explicit overrides and pending (not-yet-seeded) values are untouched.
        // `changed` receives the keys whose effective value moved.
        bool refreshSeed(const std::string& profileId, std::set<std::string>& changed,
                         std::string& error);
        bool isInherited(const std::string& key) const;

    private:
        struct Row {
            std::string key;
            std::string type;
            std::string value;
        };

        bool readHead(bool& hasHead, std::string& error) const;
        bool readRows(std::vector<Row>& rows, std::string& error) const;
        bool applyRows(const std::vector<Row>& rows, std::string& error);
        bool applySeed(const Bundle& bundle, std::string& error);
        bool applyPolicy(const Bundle& bundle, std::string& error);
        bool commitSeed(const std::string& payload, std::string& error);
        // Re-applies a committed payload to memory. The payload and the bundle were validated
        // before the commit, so this path cannot fail after the revision exists.
        void reapplyPayload(const Bundle& bundle, const std::string& payload);
        void loadOverrideKeys(const std::string& payload);

    public:
        static bool materialize(sqlite3* db, const std::string& payloadJson, std::string& error);

    private:

        ProfileDatabase& mDatabase;
        RevisionStore& mRevisions;
        bool mResolved {false};
        std::string mError;
        // Unknown-key rows from the active revision, carried verbatim into every later payload.
        std::map<std::string, CarriedRow> mCarried;
        RevisionSource mCommitSource {RevisionSource::ui};
        std::string mCommitSummary {"UI settings"};
        Bundle mBundle;
        bool mHasBundle {false};
        std::set<std::string> mOverrideKeys;
        bool mSeedOnFirstStart {false};
    };
} // namespace ProfileSettings

#endif // ES_APP_PROFILES_PROFILE_SETTINGS_STORE_H
