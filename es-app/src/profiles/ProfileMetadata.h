//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileMetadata.h
//
//  Profile metadata in the profile's SQLite database M (design section 4.3).
//
//  The profile_meta row holds the id, the display name and the avatar, and is versioned in the
//  profile_meta revision scope. The Phase 2 boot chooser reads it through a read-only database
//  opened next to the catalog's profile.json path; profile mode opens the shared writable database
//  and commits changes through the profile's RevisionStore.
//

#ifndef ES_APP_PROFILES_PROFILE_METADATA_H
#define ES_APP_PROFILES_PROFILE_METADATA_H

#include "profiles/AvatarManifest.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileStateFile.h"
#include "profiles/ProfileStateStore.h"
#include "profiles/RevisionStore.h"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class ProfileMetadata
{
public:
    // The chooser constructor: maps "<dir>/profile.json" to "<dir>/profile.db" and reads it
    // read-only. A path already ending in ".db" is used as is; any other name is unresolved.
    // `files` and `clock` are kept for compatibility and are not used.
    ProfileMetadata(std::string path,
                    std::string expectedId,
                    ProfileState::FileOperations& files,
                    ProfileState::Clock& clock = ProfileState::systemClock());

    // The profile-mode constructor: shares the session's writable database and revision store.
    ProfileMetadata(std::string expectedId,
                    ProfileDatabase& database,
                    RevisionStore& revisions);
    // The migration converter fixes its provenance at construction. Runtime call sites keep the
    // constructor above (source 'ui', summary "Profile metadata").
    ProfileMetadata(std::string expectedId,
                    ProfileDatabase& database,
                    RevisionStore& revisions,
                    RevisionSource commitSource,
                    std::string commitSummary);

    bool isResolved() const { return mResolved; }
    const std::vector<std::string>& loadErrors() const { return mErrors; }
    bool hasPendingWrites() const { return mDirty; }
    bool recoverFromBackup();

    const std::string& id() const { return mExpectedId; }
    const std::string& displayName() const { return mDisplayName; }
    // The stored avatar id, which may be unknown to the manifest.
    const std::string& avatarId() const { return mAvatar; }
    // The avatar to display: the stored one when known, otherwise the manifest default.
    std::string displayedAvatar(const ProfileAvatars::Manifest& manifest) const;

    // Commits arbitrary Phase 1 values with an explicit provenance (the migration path). The
    // avatar is copied verbatim even when it is not a known avatar id.
    // Appends a source 'rollback' revision restoring targetRevId and reloads the in-memory
    // display name and avatar from the new head. A target equal to the head is a success with no
    // revision.
    bool rollback(sqlite3_int64 targetRevId, std::string& error);

    bool commitMigrated(const std::string& displayName,
                        const std::string& avatarId,
                        RevisionSource source,
                        const std::string& summary,
                        std::string& error);

    // Both return false and set `error` without staging anything when the value is invalid, and
    // always return false on the read-only chooser connection.
    bool setDisplayName(const std::string& name, std::string& error);
    bool setAvatar(const std::string& avatarId, std::string& error);
    // Applies the supervisor's committed values to the in-memory projection only.
    // A supervised session must never write profile_meta locally.
    void applyCommittedProjection(const std::string& displayName, const std::string& avatarId);

    ProfileState::FlushResult flush();

    // The database path, for diagnostics and tests.
    const std::string& path() const { return mPath; }

    // The database next to a catalog metadata path: "<dir>/profile.json" becomes
    // "<dir>/profile.db", a ".db" path is returned unchanged, and anything else has no value.
    static std::optional<std::string> databasePathForMetadataPath(const std::string& metadataPath);

private:
    void loadRow();
    bool commitValues(RevisionSource source, const std::string& summary, std::string& error);
    void rebuildErrors() { mErrors = mLoadErrors; }

    std::string mPath;
    std::string mExpectedId;
    ProfileState::FileOperations& mFiles;
    ProfileState::Clock& mClock;

    std::unique_ptr<ProfileDatabase> mOwnedDatabase;
    ProfileDatabase* mDatabase {nullptr};
    RevisionStore* mRevisions {nullptr};
    bool mReadOnly {false};

    bool mResolved {true};
    bool mDirty {false};
    std::vector<std::string> mLoadErrors;
    std::vector<std::string> mErrors;

    std::string mDisplayName;
    std::string mAvatar;
    RevisionSource mCommitSource {RevisionSource::ui};
    std::string mCommitSummary {"Profile metadata"};
};

#endif // ES_APP_PROFILES_PROFILE_METADATA_H
