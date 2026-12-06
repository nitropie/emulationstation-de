//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  RevisionStore.h
//
//  Scoped, append-only configuration history for one profile database.
//
//  Every versioned scope (the profile metadata, the UI settings, one system's preferences, one
//  game's preferences, one collection, one game's launch configuration) has its own chain of
//  immutable revisions and one active head. A commit writes the new revision, the head and the
//  scope's materialized rows in one transaction, so a crash never leaves the three out of step.
//  A rollback appends a new revision that copies an earlier payload, so no experiment is lost.
//  High-churn play status is not revisioned and is written by its own store.
//

#ifndef ES_APP_PROFILES_REVISION_STORE_H
#define ES_APP_PROFILES_REVISION_STORE_H

#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileStateFile.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

enum class RevisionScopeType {
    profileMeta,
    uiSettings,
    systemPrefs,
    gamePrefs,
    collection,
    gameLaunch
};

// The stored scope_type text.
const char* revisionScopeTypeName(RevisionScopeType type);

enum class RevisionSource {
    seed,
    migration,
    ui,
    emulatorExit,
    rollback
};

// The stored source text.
const char* revisionSourceName(RevisionSource source);

struct RevisionRecord {
    sqlite3_int64 revId {0};
    RevisionScopeType scope {RevisionScopeType::uiSettings};
    std::string scopeKey;
    std::optional<sqlite3_int64> parentRevId;
    std::optional<sqlite3_int64> restoredFrom;
    // UTC ISO-8601, YYYY-MM-DDTHH:MM:SSZ.
    std::string createdAt;
    RevisionSource source {RevisionSource::ui};
    std::string label;
    bool pinned {false};
    std::string summary;
    std::string payloadJson;
    std::string payloadSha256;
};

enum class CommitStatus {
    committed,
    // The active head already holds this exact payload, so nothing was written.
    noOp,
    failure
};

struct CommitResult {
    CommitStatus status {CommitStatus::failure};
    // The new revision, or the unchanged active head for a no-op. Zero on failure.
    sqlite3_int64 revId {0};
    std::string error;
};

namespace ProfileRevision
{
    // SHA-256 (FIPS 180-4) over the given bytes, lowercase hex. No library already linked into
    // the frontend exposes one, and the digest only binds a payload to the revision that stored
    // it; no secret material is involved. Kept in its own namespace so it cannot collide with
    // the migration tool's independent helper.
    class Sha256
    {
    public:
        void update(const unsigned char* data, std::size_t size);
        void update(const std::string& data);
        // Finishes the digest and returns the raw 32 bytes. The instance must not be reused
        // afterwards. The passcode HMAC needs the bytes, the revision store the hex form.
        std::array<unsigned char, 32> digest();
        // Finishes the digest. The instance must not be reused afterwards.
        std::string hex();

    private:
        static std::uint32_t rotate(std::uint32_t value, int bits);
        void transform(const unsigned char* block);

        std::array<std::uint32_t, 8> mState {
            0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        std::array<unsigned char, 64> mChunk {};
        std::size_t mUsed {0};
        std::uint64_t mLength {0};
    };

    std::string sha256Hex(const std::string& data);
} // namespace ProfileRevision

class RevisionStore
{
public:
    // Applies a revision payload to the scope's materialized tables, inside the commit's
    // transaction. Returning false with a reason rolls the whole commit back.
    using Materializer =
        std::function<bool(sqlite3* db, const std::string& payloadJson, std::string& error)>;

    // `maxUnpinnedPerScope` is the retention cap: the active head and every pinned revision are
    // always kept, plus the newest cap-1 unpinned revisions that are not the head.
    RevisionStore(ProfileDatabase& database,
                  ProfileState::Clock& clock = ProfileState::systemClock(),
                  std::size_t maxUnpinnedPerScope = 50);

    // Appends a revision, moves the scope head and materializes the payload in one transaction.
    // A payload identical to the active head's payload is a no-op. A materializer failure leaves
    // no revision, no head change and no materialized change.
    CommitResult commitScope(RevisionScopeType scopeType,
                             const std::string& scopeKey,
                             RevisionSource source,
                             const std::string& summary,
                             const std::string& payloadJson,
                             const Materializer& materialize,
                             const std::string& label = std::string(),
                             bool pinned = false);

    // Appends a new revision that copies the target's payload and materializes it. The target has
    // to exist and to belong to exactly this scope. Earlier revisions are never deleted.
    CommitResult rollbackScope(RevisionScopeType scopeType,
                               const std::string& scopeKey,
                               sqlite3_int64 targetRevId,
                               const std::string& summary,
                               const Materializer& materialize);

    // Names or pins one revision of the scope. False with a reason when the revision is not in
    // that scope.
    bool setLabelAndPin(RevisionScopeType scopeType,
                        const std::string& scopeKey,
                        sqlite3_int64 revId,
                        const std::string& label,
                        bool pinned,
                        std::string& error);

    std::optional<RevisionRecord> getActiveHead(RevisionScopeType scopeType,
                                                const std::string& scopeKey) const;
    std::optional<RevisionRecord> getRevision(sqlite3_int64 revId) const;
    // Oldest first, including the active head.
    std::vector<RevisionRecord> listRevisions(RevisionScopeType scopeType,
                                              const std::string& scopeKey) const;

    // Newest first across scopes, for paging. An empty filter means every scope; a null
    // beforeRevId starts at the newest revision; limit 0 returns an empty page.
    std::vector<RevisionRecord> listRecent(const std::set<RevisionScopeType>& filter,
                                           std::size_t limit,
                                           std::optional<sqlite3_int64> beforeRevId) const;

    // Converts the clock's compact UTC form YYYYMMDDTHHMMSS to the schema's
    // YYYY-MM-DDTHH:MM:SSZ. Nothing for a malformed timestamp.
    static std::optional<std::string> formatCreatedAt(const std::string& compactUtc);

private:
    bool pruneScope(RevisionScopeType scopeType,
                    const std::string& scopeKey,
                    sqlite3_int64 activeRevId,
                    std::string& error);

    ProfileDatabase& mDatabase;
    ProfileState::Clock& mClock;
    std::size_t mMaxUnpinnedPerScope;
};

#endif // ES_APP_PROFILES_REVISION_STORE_H
