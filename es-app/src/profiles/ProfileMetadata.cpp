//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileMetadata.cpp
//
//  Profile metadata in the profile's SQLite database.
//

#include "profiles/ProfileMetadata.h"

#include "profiles/ProfileStateJson.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/RevisionSummary.h"

#include <cstddef>
#include <utility>

namespace
{
    std::string trim(const std::string& text)
    {
        std::size_t begin {0};
        std::size_t end {text.size()};

        auto isSpace = [](const char character) {
            return character == ' ' || character == '\t' || character == '\n' || character == '\r';
        };

        while (begin < end && isSpace(text[begin]))
            ++begin;
        while (end > begin && isSpace(text[end - 1]))
            --end;

        return text.substr(begin, end - begin);
    }

    std::size_t codePointCount(const std::string& text)
    {
        std::size_t count {0};
        for (const unsigned char character : text) {
            if ((character & 0xC0) != 0x80)
                ++count;
        }
        return count;
    }

    bool hasControlCharacter(const std::string& text)
    {
        for (const unsigned char character : text) {
            if (character < 0x20 || character == 0x7F)
                return true;
        }
        return false;
    }

    bool validateDisplayName(const std::string& raw, std::string& trimmed, std::string& error)
    {
        trimmed = trim(raw);

        if (!isValidUtf8(trimmed)) {
            error = "the display name is not valid UTF-8";
            return false;
        }

        const std::size_t length {codePointCount(trimmed)};
        if (length < 1 || length > 32) {
            error = "the display name must be 1 to 32 characters";
            return false;
        }

        if (hasControlCharacter(trimmed)) {
            error = "the display name must not contain control characters";
            return false;
        }

        return true;
    }

    bool endsWith(const std::string& text, const std::string& suffix)
    {
        return text.size() >= suffix.size() &&
               text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    }
    bool materializeMetadata(sqlite3* db,
                             const std::string& payloadJson,
                             const std::string& expectedId,
                             std::string& reason)
    {
        std::string profileId, displayName, avatarId;
        bool profileIdNull {false};
        bool displayNameNull {false};
        bool avatarIdNull {false};
        if (!ProfileState::payloadReadString(payloadJson, "profile_id", profileId, profileIdNull,
                                             reason) ||
            !ProfileState::payloadReadString(payloadJson, "display_name", displayName,
                                             displayNameNull, reason) ||
            !ProfileState::payloadReadString(payloadJson, "avatar_id", avatarId, avatarIdNull,
                                             reason))
            return false;
        (void)profileIdNull;
        (void)displayNameNull;
        (void)avatarIdNull;

        if (profileId != expectedId) {
            reason = "the profile metadata payload names a different profile";
            return false;
        }

        const char* sql {
            "INSERT INTO profile_meta (profile_id, display_name, avatar_id) VALUES (?, ?, ?) "
            "ON CONFLICT(profile_id) DO UPDATE SET display_name = excluded.display_name, "
            "avatar_id = excluded.avatar_id"};
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) {
            reason = sqlite3_errmsg(db);
            return false;
        }

        const bool bound {
            sqlite3_bind_text(statement, 1, profileId.c_str(),
                              static_cast<int>(profileId.size()), SQLITE_TRANSIENT) == SQLITE_OK &&
            sqlite3_bind_text(statement, 2, displayName.c_str(),
                              static_cast<int>(displayName.size()), SQLITE_TRANSIENT) ==
                SQLITE_OK &&
            sqlite3_bind_text(statement, 3, avatarId.c_str(),
                              static_cast<int>(avatarId.size()), SQLITE_TRANSIENT) == SQLITE_OK};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE) {
            reason = sqlite3_errmsg(db);
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
        return true;
    }
} // namespace

std::optional<std::string> ProfileMetadata::databasePathForMetadataPath(
    const std::string& metadataPath)
{
    if (endsWith(metadataPath, ".db"))
        return metadataPath;
    if (endsWith(metadataPath, ".json"))
        return metadataPath.substr(0, metadataPath.size() - 5) + ".db";
    return std::nullopt;
}

ProfileMetadata::ProfileMetadata(std::string path,
                                 std::string expectedId,
                                 ProfileState::FileOperations& files,
                                 ProfileState::Clock& clock)
    : mExpectedId {std::move(expectedId)}, mFiles {files}, mClock {clock}
{
    // The compatibility arguments are not used by the SQLite backend.
    (void)mFiles;
    (void)mClock;

    const std::optional<std::string> databasePath {databasePathForMetadataPath(path)};
    if (!databasePath) {
        mPath = std::move(path);
        mResolved = false;
        mLoadErrors.emplace_back("the profile metadata path \"" + mPath +
                                 "\" is neither a profile.json nor a profile.db path");
        rebuildErrors();
        return;
    }

    mPath = *databasePath;
    mReadOnly = true;
    mOwnedDatabase = std::make_unique<ProfileDatabase>(mPath, ProfileDatabase::OpenMode::readOnly);
    mDatabase = mOwnedDatabase.get();

    if (!mDatabase->isResolved()) {
        mResolved = false;
        mLoadErrors = mDatabase->loadErrors();
        if (mLoadErrors.empty())
            mLoadErrors.emplace_back("the profile database " + mPath + " is not readable");
        rebuildErrors();
        return;
    }

    loadRow();
    rebuildErrors();
}

ProfileMetadata::ProfileMetadata(std::string expectedId,
                                 ProfileDatabase& database,
                                 RevisionStore& revisions)
    : ProfileMetadata(std::move(expectedId), database, revisions, RevisionSource::ui,
                      "Profile metadata")
{
}

ProfileMetadata::ProfileMetadata(std::string expectedId,
                                 ProfileDatabase& database,
                                 RevisionStore& revisions,
                                 RevisionSource commitSource,
                                 std::string commitSummary)
    : mExpectedId {std::move(expectedId)}, mFiles {ProfileState::systemFileOperations()}
    , mClock {ProfileState::systemClock()}, mDatabase {&database}, mRevisions {&revisions}
    , mCommitSource(commitSource), mCommitSummary(std::move(commitSummary))
{
    mPath = database.path();

    if (!database.isResolved()) {
        mResolved = false;
        mLoadErrors = database.loadErrors();
        if (mLoadErrors.empty())
            mLoadErrors.emplace_back("the profile database " + mPath + " is not readable");
        rebuildErrors();
        return;
    }

    loadRow();
    rebuildErrors();
}

void ProfileMetadata::loadRow()
{
    sqlite3_stmt* statement {nullptr};
    const char* sql {
        "SELECT profile_id, display_name, avatar_id FROM profile_meta LIMIT 1"};
    if (sqlite3_prepare_v2(mDatabase->handle(), sql, -1, &statement, nullptr) != SQLITE_OK) {
        mResolved = false;
        mLoadErrors.emplace_back("could not read the profile metadata: " +
                                 std::string {sqlite3_errmsg(mDatabase->handle())});
        return;
    }

    const int status {sqlite3_step(statement)};
    if (status == SQLITE_ROW) {
        const unsigned char* id {sqlite3_column_text(statement, 0)};
        const unsigned char* name {sqlite3_column_text(statement, 1)};
        const unsigned char* avatar {sqlite3_column_text(statement, 2)};
        const std::string storedId {
            id != nullptr ? reinterpret_cast<const char*>(id) : std::string {}};
        mDisplayName.assign(name != nullptr ? reinterpret_cast<const char*>(name) : "");
        mAvatar.assign(avatar != nullptr ? reinterpret_cast<const char*>(avatar) : "");

        if (storedId != mExpectedId) {
            mResolved = false;
            mLoadErrors.emplace_back("the id \"" + storedId +
                                     "\" does not match the profile directory \"" + mExpectedId +
                                     "\"");
        }
    }
    else if (status == SQLITE_DONE) {
        mResolved = false;
        mLoadErrors.emplace_back("the profile database has no profile metadata row");
    }
    else {
        mResolved = false;
        mLoadErrors.emplace_back("could not read the profile metadata: " +
                                 std::string {sqlite3_errmsg(mDatabase->handle())});
    }

    sqlite3_finalize(statement);

    if (!mResolved)
        return;

    // Report, but keep, values the screen can let the user fix.
    std::string trimmed;
    std::string nameError;
    if (!validateDisplayName(mDisplayName, trimmed, nameError))
        mLoadErrors.emplace_back(nameError);

    if (!ProfileAvatars::isAvatarId(mAvatar))
        mLoadErrors.emplace_back("the avatar \"" + mAvatar + "\" is not a valid avatar id");
}

std::string ProfileMetadata::displayedAvatar(const ProfileAvatars::Manifest& manifest) const
{
    return manifest.displayFor(mAvatar).id;
}

void ProfileMetadata::applyCommittedProjection(const std::string& displayName,
                                               const std::string& avatarId)
{
    mDisplayName = displayName;
    if (!avatarId.empty())
        mAvatar = avatarId;
}

bool ProfileMetadata::setDisplayName(const std::string& name, std::string& error)
{
    if (mReadOnly) {
        error = "the profile metadata is read-only";
        return false;
    }

    std::string trimmed;
    if (!validateDisplayName(name, trimmed, error))
        return false;

    error.clear();
    if (trimmed == mDisplayName)
        return true;

    mDisplayName = trimmed;
    mDirty = true;
    return true;
}

bool ProfileMetadata::setAvatar(const std::string& avatarId, std::string& error)
{
    if (mReadOnly) {
        error = "the profile metadata is read-only";
        return false;
    }

    if (!ProfileAvatars::isAvatarId(avatarId)) {
        error = "the avatar \"" + avatarId + "\" is not a valid avatar id";
        return false;
    }

    error.clear();
    if (avatarId == mAvatar)
        return true;

    mAvatar = avatarId;
    mDirty = true;
    return true;
}

ProfileState::FlushResult ProfileMetadata::flush()
{
    if (!mResolved) {
        return {ProfileState::FlushStatus::failure,
                mLoadErrors.empty() ? "the profile metadata is unresolved" : mLoadErrors.front()};
    }

    if (!mDirty)
        return {ProfileState::FlushStatus::nothingToDo, ""};

    if (mReadOnly || mRevisions == nullptr) {
        return {ProfileState::FlushStatus::failure, "the profile metadata is read-only"};
    }

    std::string error;
    if (!commitValues(mCommitSource, mCommitSummary, error))
        return {ProfileState::FlushStatus::failure, error};

    mDirty = false;
    return {ProfileState::FlushStatus::success, ""};
}

bool ProfileMetadata::commitValues(RevisionSource source,
                                    const std::string& summary,
                                    std::string& error)
{
    ProfileState::PayloadBuilder payload;
    payload.setString("avatar_id", mAvatar);
    payload.setString("display_name", mDisplayName);
    payload.setString("profile_id", mExpectedId);

    const std::string id {mExpectedId};
    const std::string json {payload.json()};
    const CommitResult result {mRevisions->commitScope(
        RevisionScopeType::profileMeta, std::string(), source, summary, json,
        [id](sqlite3* db, const std::string& payloadJson, std::string& reason) {
            return materializeMetadata(db, payloadJson, id, reason);
        })};

    if (result.status == CommitStatus::failure) {
        error = result.error;
        return false;
    }
    mDirty = false;
    error.clear();
    return true;
}

bool ProfileMetadata::rollback(sqlite3_int64 targetRevId, std::string& error)
{
    if (mReadOnly || mRevisions == nullptr) {
        error = "the profile metadata is read-only";
        return false;
    }
    if (mDirty) {
        error = "the profile metadata has staged changes";
        return false;
    }
    const std::optional<RevisionRecord> target {mRevisions->getRevision(targetRevId)};
    if (!target || target->scope != RevisionScopeType::profileMeta || !target->scopeKey.empty()) {
        error = "the revision does not belong to this profile's metadata";
        return false;
    }
    const std::optional<RevisionRecord> head {
        mRevisions->getActiveHead(RevisionScopeType::profileMeta, "")};
    if (head && head->payloadSha256 == target->payloadSha256) {
        error.clear();
        return true;
    }
    const std::string summary {
        RevisionSummary::rollback("Profile metadata", target->createdAt)};
    const std::string id {mExpectedId};
    const CommitResult result {mRevisions->rollbackScope(
        RevisionScopeType::profileMeta, "", targetRevId, summary,
        [id](sqlite3* db, const std::string& payloadJson, std::string& reason) {
            return materializeMetadata(db, payloadJson, id, reason);
        })};
    if (result.status == CommitStatus::failure) {
        error = result.error;
        return false;
    }
    loadRow();
    error.clear();
    return true;
}

bool ProfileMetadata::commitMigrated(const std::string& displayName,
                                     const std::string& avatarId,
                                     RevisionSource source,
                                     const std::string& summary,
                                     std::string& error)
{
    if (mReadOnly || mRevisions == nullptr) {
        error = "the profile metadata is read-only";
        return false;
    }
    mDisplayName = displayName;
    mAvatar = avatarId;
    return commitValues(source, summary, error);
}

bool ProfileMetadata::recoverFromBackup()
{
    // SQLite profiles keep their history in the database and have no backup files.
    return false;
}
