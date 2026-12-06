//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  RevisionStore.cpp
//
//  Scoped revision chains on top of the profile database. Every commit and every rollback is one
//  IMMEDIATE transaction: the revision row, the scope head and the materialized rows become
//  visible together or not at all. A rollback appends, so the history stays complete.
//

#include "profiles/RevisionStore.h"

#include "profiles/ProfileRecordKey.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace
{
    const std::uint32_t kSha256Constants[64] {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};

    bool execSql(sqlite3* db, const char* sql, std::string& error)
    {
        char* message {nullptr};
        const int status {sqlite3_exec(db, sql, nullptr, nullptr, &message)};
        if (status == SQLITE_OK)
            return true;

        error = message != nullptr ? message : sqlite3_errmsg(db);
        if (message != nullptr)
            sqlite3_free(message);
        return false;
    }

    bool prepare(sqlite3* db, const char* sql, sqlite3_stmt** statement, std::string& error)
    {
        if (sqlite3_prepare_v2(db, sql, -1, statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        return true;
    }

    const char* scopeTypeName(RevisionScopeType type)
    {
        switch (type) {
            case RevisionScopeType::profileMeta:
                return "profile_meta";
            case RevisionScopeType::uiSettings:
                return "ui_settings";
            case RevisionScopeType::systemPrefs:
                return "system_prefs";
            case RevisionScopeType::gamePrefs:
                return "game_prefs";
            case RevisionScopeType::collection:
                return "collection";
            case RevisionScopeType::gameLaunch:
                return "game_launch";
        }
        return "";
    }

    std::optional<RevisionScopeType> scopeTypeFromName(const std::string& name)
    {
        for (RevisionScopeType type :
             {RevisionScopeType::profileMeta, RevisionScopeType::uiSettings,
              RevisionScopeType::systemPrefs, RevisionScopeType::gamePrefs,
              RevisionScopeType::collection, RevisionScopeType::gameLaunch}) {
            if (name == scopeTypeName(type))
                return type;
        }
        return std::nullopt;
    }

    const char* sourceName(RevisionSource source)
    {
        switch (source) {
            case RevisionSource::seed:
                return "seed";
            case RevisionSource::migration:
                return "migration";
            case RevisionSource::ui:
                return "ui";
            case RevisionSource::emulatorExit:
                return "emulator_exit";
            case RevisionSource::rollback:
                return "rollback";
        }
        return "";
    }

    std::optional<RevisionSource> sourceFromName(const std::string& name)
    {
        for (RevisionSource source :
             {RevisionSource::seed, RevisionSource::migration, RevisionSource::ui,
              RevisionSource::emulatorExit, RevisionSource::rollback}) {
            if (name == sourceName(source))
                return source;
        }
        return std::nullopt;
    }

    std::string columnText(sqlite3_stmt* statement, int column)
    {
        const unsigned char* text {sqlite3_column_text(statement, column)};
        if (text == nullptr)
            return std::string {};
        return std::string {reinterpret_cast<const char*>(text),
                            static_cast<std::size_t>(sqlite3_column_bytes(statement, column))};
    }

    RevisionRecord readRow(sqlite3_stmt* statement)
    {
        RevisionRecord record;
        record.revId = sqlite3_column_int64(statement, 0);
        record.scope = scopeTypeFromName(columnText(statement, 1)).value_or(
            RevisionScopeType::uiSettings);
        record.scopeKey = columnText(statement, 2);
        if (sqlite3_column_type(statement, 3) != SQLITE_NULL)
            record.parentRevId = sqlite3_column_int64(statement, 3);
        if (sqlite3_column_type(statement, 4) != SQLITE_NULL)
            record.restoredFrom = sqlite3_column_int64(statement, 4);
        record.createdAt = columnText(statement, 5);
        record.source = sourceFromName(columnText(statement, 6)).value_or(RevisionSource::ui);
        record.label = columnText(statement, 7);
        record.pinned = sqlite3_column_int(statement, 8) != 0;
        record.summary = columnText(statement, 9);
        record.payloadJson = columnText(statement, 10);
        record.payloadSha256 = columnText(statement, 11);
        return record;
    }

    const char* const kRevisionColumns {
        "SELECT rev_id, scope_type, scope_key, parent_rev_id, restored_from, created_at, "
        "source, label, pinned, summary, payload_json, payload_sha256 FROM revisions"};

    std::optional<RevisionRecord> readRevision(sqlite3* db, sqlite3_int64 revId)
    {
        const std::string sql {std::string {kRevisionColumns} + " WHERE rev_id = ?"};
        sqlite3_stmt* statement {nullptr};
        std::string error;
        if (!prepare(db, sql.c_str(), &statement, error))
            return std::nullopt;

        sqlite3_bind_int64(statement, 1, revId);
        std::optional<RevisionRecord> record;
        if (sqlite3_step(statement) == SQLITE_ROW)
            record = readRow(statement);
        sqlite3_finalize(statement);
        return record;
    }

    // The active revision id of a scope, or nothing when the scope has no head yet.
    std::optional<sqlite3_int64> readHeadId(sqlite3* db,
                                            RevisionScopeType scopeType,
                                            const std::string& scopeKey)
    {
        sqlite3_stmt* statement {nullptr};
        std::string error;
        const char* sql {"SELECT active_rev_id FROM scope_heads WHERE scope_type = ? "
                         "AND scope_key = ?"};
        if (!prepare(db, sql, &statement, error))
            return std::nullopt;

        sqlite3_bind_text(statement, 1, scopeTypeName(scopeType), -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 2, scopeKey.c_str(), static_cast<int>(scopeKey.size()),
                          SQLITE_TRANSIENT);
        std::optional<sqlite3_int64> head;
        if (sqlite3_step(statement) == SQLITE_ROW)
            head = sqlite3_column_int64(statement, 0);
        sqlite3_finalize(statement);
        return head;
    }

    std::optional<RevisionRecord> readActiveHead(sqlite3* db,
                                                 RevisionScopeType scopeType,
                                                 const std::string& scopeKey)
    {
        const std::optional<sqlite3_int64> head {readHeadId(db, scopeType, scopeKey)};
        if (!head)
            return std::nullopt;
        return readRevision(db, *head);
    }

    bool insertRevision(sqlite3* db,
                        RevisionScopeType scopeType,
                        const std::string& scopeKey,
                        const std::optional<sqlite3_int64>& parentRevId,
                        const std::optional<sqlite3_int64>& restoredFrom,
                        const std::string& createdAt,
                        RevisionSource source,
                        const std::string& label,
                        bool pinned,
                        const std::string& summary,
                        const std::string& payloadJson,
                        const std::string& payloadSha256,
                        sqlite3_int64& newRevId,
                        std::string& error)
    {
        const char* sql {
            "INSERT INTO revisions (scope_type, scope_key, parent_rev_id, restored_from, "
            "created_at, source, label, pinned, summary, payload_json, payload_sha256) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(db, sql, &statement, error))
            return false;

        sqlite3_bind_text(statement, 1, scopeTypeName(scopeType), -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 2, scopeKey.c_str(), static_cast<int>(scopeKey.size()),
                          SQLITE_TRANSIENT);
        if (parentRevId)
            sqlite3_bind_int64(statement, 3, *parentRevId);
        else
            sqlite3_bind_null(statement, 3);
        if (restoredFrom)
            sqlite3_bind_int64(statement, 4, *restoredFrom);
        else
            sqlite3_bind_null(statement, 4);
        sqlite3_bind_text(statement, 5, createdAt.c_str(), static_cast<int>(createdAt.size()),
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 6, sourceName(source), -1, SQLITE_STATIC);
        if (label.empty())
            sqlite3_bind_null(statement, 7);
        else
            sqlite3_bind_text(statement, 7, label.c_str(), static_cast<int>(label.size()),
                              SQLITE_TRANSIENT);
        sqlite3_bind_int(statement, 8, pinned ? 1 : 0);
        sqlite3_bind_text(statement, 9, summary.c_str(), static_cast<int>(summary.size()),
                          SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 10, payloadJson.c_str(),
                          static_cast<int>(payloadJson.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(statement, 11, payloadSha256.c_str(),
                          static_cast<int>(payloadSha256.size()), SQLITE_TRANSIENT);

        const int status {sqlite3_step(statement)};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(db);
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
        newRevId = sqlite3_last_insert_rowid(db);
        return true;
    }

    bool writeHead(sqlite3* db,
                   RevisionScopeType scopeType,
                   const std::string& scopeKey,
                   sqlite3_int64 revId,
                   std::string& error)
    {
        const char* sql {
            "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) VALUES (?, ?, ?) "
            "ON CONFLICT(scope_type, scope_key) "
            "DO UPDATE SET active_rev_id = excluded.active_rev_id"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(db, sql, &statement, error))
            return false;

        sqlite3_bind_text(statement, 1, scopeTypeName(scopeType), -1, SQLITE_STATIC);
        sqlite3_bind_text(statement, 2, scopeKey.c_str(), static_cast<int>(scopeKey.size()),
                          SQLITE_TRANSIENT);
        sqlite3_bind_int64(statement, 3, revId);
        const int status {sqlite3_step(statement)};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(db);
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
        return true;
    }

    bool isDigit(char character)
    {
        return character >= '0' && character <= '9';
    }
} // namespace

const char* revisionScopeTypeName(RevisionScopeType type)
{
    return scopeTypeName(type);
}

const char* revisionSourceName(RevisionSource source)
{
    return sourceName(source);
}

// -------------------------------------------------------------------------------------------------
// SHA-256.

void ProfileRevision::Sha256::update(const unsigned char* data, std::size_t size)
{
    mLength += size;
    while (size > 0) {
        const std::size_t take {std::min(size, mChunk.size() - mUsed)};
        std::memcpy(mChunk.data() + mUsed, data, take);
        mUsed += take;
        data += take;
        size -= take;
        if (mUsed == mChunk.size()) {
            transform(mChunk.data());
            mUsed = 0;
        }
    }
}

void ProfileRevision::Sha256::update(const std::string& data)
{
    update(reinterpret_cast<const unsigned char*>(data.data()), data.size());
}

std::array<unsigned char, 32> ProfileRevision::Sha256::digest()
{
    const std::uint64_t bits {mLength * 8};
    const unsigned char pad {0x80};
    update(&pad, 1);
    const unsigned char zero {0};
    while (mUsed != 56)
        update(&zero, 1);
    unsigned char tail[8];
    for (int index {0}; index < 8; ++index)
        tail[index] = static_cast<unsigned char>(bits >> (56 - 8 * index));
    update(tail, 8);

    std::array<unsigned char, 32> result {};
    for (std::size_t word {0}; word < mState.size(); ++word) {
        const std::uint32_t value {mState[word]};
        result[word * 4] = static_cast<unsigned char>(value >> 24);
        result[word * 4 + 1] = static_cast<unsigned char>(value >> 16);
        result[word * 4 + 2] = static_cast<unsigned char>(value >> 8);
        result[word * 4 + 3] = static_cast<unsigned char>(value);
    }
    return result;
}

std::string ProfileRevision::Sha256::hex()
{
    const std::array<unsigned char, 32> bytes {digest()};
    static const char* digits {"0123456789abcdef"};
    std::string result;
    result.reserve(64);
    for (const unsigned char byte : bytes) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 0xF]);
    }
    return result;
}

std::uint32_t ProfileRevision::Sha256::rotate(std::uint32_t value, int bits)
{
    return (value >> bits) | (value << (32 - bits));
}

void ProfileRevision::Sha256::transform(const unsigned char* block)
{
    std::uint32_t words[64];
    for (int index {0}; index < 16; ++index) {
        words[index] = (static_cast<std::uint32_t>(block[index * 4]) << 24) |
                       (static_cast<std::uint32_t>(block[index * 4 + 1]) << 16) |
                       (static_cast<std::uint32_t>(block[index * 4 + 2]) << 8) |
                       static_cast<std::uint32_t>(block[index * 4 + 3]);
    }
    for (int index {16}; index < 64; ++index) {
        const std::uint32_t s0 {rotate(words[index - 15], 7) ^
                                rotate(words[index - 15], 18) ^
                                (words[index - 15] >> 3)};
        const std::uint32_t s1 {rotate(words[index - 2], 17) ^
                                rotate(words[index - 2], 19) ^ (words[index - 2] >> 10)};
        words[index] = words[index - 16] + s0 + words[index - 7] + s1;
    }
    std::uint32_t a {mState[0]}, b {mState[1]}, c {mState[2]}, d {mState[3]};
    std::uint32_t e {mState[4]}, f {mState[5]}, g {mState[6]}, h {mState[7]};
    for (int index {0}; index < 64; ++index) {
        const std::uint32_t s1 {rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25)};
        const std::uint32_t choice {(e & f) ^ (~e & g)};
        const std::uint32_t temp1 {h + s1 + choice + kSha256Constants[index] + words[index]};
        const std::uint32_t s0 {rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22)};
        const std::uint32_t majority {(a & b) ^ (a & c) ^ (b & c)};
        const std::uint32_t temp2 {s0 + majority};
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }
    mState[0] += a;
    mState[1] += b;
    mState[2] += c;
    mState[3] += d;
    mState[4] += e;
    mState[5] += f;
    mState[6] += g;
    mState[7] += h;
}

std::string ProfileRevision::sha256Hex(const std::string& data)
{
    Sha256 hash;
    hash.update(data);
    return hash.hex();
}

// -------------------------------------------------------------------------------------------------
// RevisionStore.

RevisionStore::RevisionStore(ProfileDatabase& database,
                             ProfileState::Clock& clock,
                             std::size_t maxUnpinnedPerScope)
    : mDatabase {database}, mClock {clock}, mMaxUnpinnedPerScope {maxUnpinnedPerScope}
{
}

std::optional<std::string> RevisionStore::formatCreatedAt(const std::string& compactUtc)
{
    // YYYYMMDDTHHMMSS
    if (compactUtc.size() != 15 || compactUtc[8] != 'T')
        return std::nullopt;
    for (std::size_t index {0}; index < compactUtc.size(); ++index) {
        if (index == 8)
            continue;
        if (!isDigit(compactUtc[index]))
            return std::nullopt;
    }

    std::string result;
    result.reserve(20);
    result.append(compactUtc, 0, 4);
    result.push_back('-');
    result.append(compactUtc, 4, 2);
    result.push_back('-');
    result.append(compactUtc, 6, 2);
    result.push_back('T');
    result.append(compactUtc, 9, 2);
    result.push_back(':');
    result.append(compactUtc, 11, 2);
    result.push_back(':');
    result.append(compactUtc, 13, 2);
    result.push_back('Z');
    return result;
}

CommitResult RevisionStore::commitScope(RevisionScopeType scopeType,
                                       const std::string& scopeKey,
                                       RevisionSource source,
                                       const std::string& summary,
                                       const std::string& payloadJson,
                                       const Materializer& materialize,
                                       const std::string& label,
                                       bool pinned)
{
    CommitResult result;

    sqlite3* db {mDatabase.handle()};
    if (!mDatabase.isResolved() || db == nullptr) {
        result.error = "the profile database is not open";
        return result;
    }
    if (mDatabase.mode() != ProfileDatabase::OpenMode::readWrite) {
        result.error = "the profile database is opened read-only";
        return result;
    }

    const std::optional<std::string> createdAt {formatCreatedAt(mClock.utcTimestamp())};
    if (!createdAt) {
        result.error = "the clock returned a timestamp that is not YYYYMMDDTHHMMSS";
        return result;
    }

    const std::string payloadSha256 {ProfileRevision::sha256Hex(payloadJson)};

    std::string error;
    if (!execSql(db, "BEGIN IMMEDIATE", error)) {
        result.error = "cannot start the commit transaction: " + error;
        return result;
    }

    const std::optional<RevisionRecord> head {readActiveHead(db, scopeType, scopeKey)};
    if (head && head->payloadSha256 == payloadSha256 && head->payloadJson == payloadJson) {
        // Committing the same payload again would add a revision that the next rollback could
        // select while restoring nothing. The head is the commit.
        if (!execSql(db, "COMMIT", error)) {
            execSql(db, "ROLLBACK", error);
            result.error = "cannot finish the no-op commit: " + error;
            return result;
        }
        result.status = CommitStatus::noOp;
        result.revId = head->revId;
        return result;
    }

    sqlite3_int64 newRevId {0};
    if (!insertRevision(db, scopeType, scopeKey,
                        head ? std::optional<sqlite3_int64> {head->revId} : std::nullopt,
                        std::nullopt, *createdAt, source, label, pinned, summary, payloadJson,
                        payloadSha256, newRevId, error)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot append the revision: " + error;
        return result;
    }

    if (!writeHead(db, scopeType, scopeKey, newRevId, error)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot move the scope head: " + error;
        return result;
    }

    std::string materializeError;
    if (!materialize(db, payloadJson, materializeError)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot materialize the revision: " + materializeError;
        return result;
    }

    if (!pruneScope(scopeType, scopeKey, newRevId, error)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot prune the scope history: " + error;
        return result;
    }

    if (!execSql(db, "COMMIT", error)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot finish the commit transaction: " + error;
        return result;
    }

    result.status = CommitStatus::committed;
    result.revId = newRevId;
    return result;
}

CommitResult RevisionStore::rollbackScope(RevisionScopeType scopeType,
                                         const std::string& scopeKey,
                                         sqlite3_int64 targetRevId,
                                         const std::string& summary,
                                         const Materializer& materialize)
{
    CommitResult result;

    sqlite3* db {mDatabase.handle()};
    if (!mDatabase.isResolved() || db == nullptr) {
        result.error = "the profile database is not open";
        return result;
    }
    if (mDatabase.mode() != ProfileDatabase::OpenMode::readWrite) {
        result.error = "the profile database is opened read-only";
        return result;
    }

    const std::optional<std::string> createdAt {formatCreatedAt(mClock.utcTimestamp())};
    if (!createdAt) {
        result.error = "the clock returned a timestamp that is not YYYYMMDDTHHMMSS";
        return result;
    }

    std::string error;
    if (!execSql(db, "BEGIN IMMEDIATE", error)) {
        result.error = "cannot start the rollback transaction: " + error;
        return result;
    }

    const std::optional<RevisionRecord> target {readRevision(db, targetRevId)};
    if (!target || target->scope != scopeType || target->scopeKey != scopeKey) {
        execSql(db, "ROLLBACK", error);
        result.error = "the revision " + std::to_string(targetRevId) + " does not belong to " +
                       scopeTypeName(scopeType) + ":" + scopeKey;
        return result;
    }

    const std::optional<RevisionRecord> head {readActiveHead(db, scopeType, scopeKey)};
    sqlite3_int64 newRevId {0};
    if (!insertRevision(db, scopeType, scopeKey, head ? std::optional<sqlite3_int64> {head->revId}
                                                      : std::nullopt,
                        targetRevId, *createdAt, RevisionSource::rollback, std::string(), false,
                        summary, target->payloadJson, target->payloadSha256, newRevId, error)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot append the rollback revision: " + error;
        return result;
    }

    if (!writeHead(db, scopeType, scopeKey, newRevId, error)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot move the scope head: " + error;
        return result;
    }

    std::string materializeError;
    if (!materialize(db, target->payloadJson, materializeError)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot materialize the rollback revision: " + materializeError;
        return result;
    }

    if (!execSql(db, "COMMIT", error)) {
        execSql(db, "ROLLBACK", error);
        result.error = "cannot finish the rollback transaction: " + error;
        return result;
    }

    result.status = CommitStatus::committed;
    result.revId = newRevId;
    return result;
}

bool RevisionStore::setLabelAndPin(RevisionScopeType scopeType,
                                   const std::string& scopeKey,
                                   sqlite3_int64 revId,
                                   const std::string& label,
                                   bool pinned,
                                   std::string& error)
{
    sqlite3* db {mDatabase.handle()};
    if (!mDatabase.isResolved() || db == nullptr) {
        error = "the profile database is not open";
        return false;
    }
    if (mDatabase.mode() != ProfileDatabase::OpenMode::readWrite) {
        error = "the profile database is opened read-only";
        return false;
    }

    if (!label.empty()) {
        if (label.size() > 64) {
            error = "the label is longer than 64 bytes";
            return false;
        }
        if (!isValidUtf8(label)) {
            error = "the label is not valid UTF-8";
            return false;
        }
        for (const unsigned char character : label) {
            if (character < 0x20 || character == 0x7F) {
                error = "the label contains a control character";
                return false;
            }
        }
    }

    const char* sql {"UPDATE revisions SET label = ?, pinned = ? "
                     "WHERE rev_id = ? AND scope_type = ? AND scope_key = ?"};
    sqlite3_stmt* statement {nullptr};
    if (!prepare(db, sql, &statement, error))
        return false;

    if (label.empty())
        sqlite3_bind_null(statement, 1);
    else
        sqlite3_bind_text(statement, 1, label.c_str(), static_cast<int>(label.size()),
                          SQLITE_TRANSIENT);
    sqlite3_bind_int(statement, 2, pinned ? 1 : 0);
    sqlite3_bind_int64(statement, 3, revId);
    sqlite3_bind_text(statement, 4, scopeTypeName(scopeType), -1, SQLITE_STATIC);
    sqlite3_bind_text(statement, 5, scopeKey.c_str(), static_cast<int>(scopeKey.size()),
                      SQLITE_TRANSIENT);

    const int status {sqlite3_step(statement)};
    if (status != SQLITE_DONE) {
        error = sqlite3_errmsg(db);
        sqlite3_finalize(statement);
        return false;
    }
    sqlite3_finalize(statement);

    if (sqlite3_changes(db) != 1) {
        error = "the revision " + std::to_string(revId) + " does not belong to " +
                scopeTypeName(scopeType) + ":" + scopeKey;
        return false;
    }
    return true;
}

std::vector<RevisionRecord> RevisionStore::listRecent(
    const std::set<RevisionScopeType>& filter,
    std::size_t limit,
    std::optional<sqlite3_int64> beforeRevId) const
{
    std::vector<RevisionRecord> revisions;
    sqlite3* db {mDatabase.handle()};
    if (!mDatabase.isResolved() || db == nullptr || limit == 0)
        return revisions;

    std::string sql {std::string {kRevisionColumns} + " WHERE 1 = 1"};
    if (beforeRevId)
        sql += " AND rev_id < ?";
    if (!filter.empty()) {
        sql += " AND scope_type IN (";
        for (std::size_t index {0}; index < filter.size(); ++index)
            sql += (index == 0 ? "?" : ", ?");
        sql += ")";
    }
    sql += " ORDER BY rev_id DESC LIMIT ?";

    sqlite3_stmt* statement {nullptr};
    std::string error;
    if (!prepare(db, sql.c_str(), &statement, error))
        return revisions;

    int index {1};
    if (beforeRevId)
        sqlite3_bind_int64(statement, index++, *beforeRevId);
    for (const RevisionScopeType scope : filter)
        sqlite3_bind_text(statement, index++, revisionScopeTypeName(scope), -1, SQLITE_STATIC);
    sqlite3_bind_int64(statement, index, static_cast<sqlite3_int64>(limit));

    while (sqlite3_step(statement) == SQLITE_ROW)
        revisions.push_back(readRow(statement));
    sqlite3_finalize(statement);
    return revisions;
}

std::optional<RevisionRecord> RevisionStore::getActiveHead(RevisionScopeType scopeType,
                                                           const std::string& scopeKey) const
{
    sqlite3* db {mDatabase.handle()};
    if (!mDatabase.isResolved() || db == nullptr)
        return std::nullopt;
    return readActiveHead(db, scopeType, scopeKey);
}

std::optional<RevisionRecord> RevisionStore::getRevision(sqlite3_int64 revId) const
{
    sqlite3* db {mDatabase.handle()};
    if (!mDatabase.isResolved() || db == nullptr)
        return std::nullopt;
    return readRevision(db, revId);
}

std::vector<RevisionRecord> RevisionStore::listRevisions(RevisionScopeType scopeType,
                                                         const std::string& scopeKey) const
{
    std::vector<RevisionRecord> revisions;

    sqlite3* db {mDatabase.handle()};
    if (!mDatabase.isResolved() || db == nullptr)
        return revisions;

    const std::string sql {std::string {kRevisionColumns} +
                           " WHERE scope_type = ? AND scope_key = ? ORDER BY rev_id ASC"};
    sqlite3_stmt* statement {nullptr};
    std::string error;
    if (!prepare(db, sql.c_str(), &statement, error))
        return revisions;

    sqlite3_bind_text(statement, 1, scopeTypeName(scopeType), -1, SQLITE_STATIC);
    sqlite3_bind_text(statement, 2, scopeKey.c_str(), static_cast<int>(scopeKey.size()),
                      SQLITE_TRANSIENT);
    while (sqlite3_step(statement) == SQLITE_ROW)
        revisions.push_back(readRow(statement));
    sqlite3_finalize(statement);
    return revisions;
}

bool RevisionStore::pruneScope(RevisionScopeType scopeType,
                               const std::string& scopeKey,
                               sqlite3_int64 activeRevId,
                               std::string& error)
{
    const std::size_t cap {std::max<std::size_t>(1, mMaxUnpinnedPerScope)};
    const std::size_t keepNewest {cap - 1};

    // The active head and every pinned revision are never pruned; of the remaining revisions of
    // this scope the newest cap-1 are kept. Deleting a revision whose child survives clears the
    // child's reference through ON DELETE SET NULL, so no row is left dangling.
    const char* sql {
        "DELETE FROM revisions "
        "WHERE scope_type = ?1 AND scope_key = ?2 AND pinned = 0 AND rev_id <> ?3 "
        "  AND rev_id NOT IN (SELECT rev_id FROM revisions "
        "                      WHERE scope_type = ?1 AND scope_key = ?2 AND pinned = 0 "
        "                        AND rev_id <> ?3 "
        "                      ORDER BY rev_id DESC LIMIT ?4)"};
    sqlite3_stmt* statement {nullptr};
    if (!prepare(mDatabase.handle(), sql, &statement, error))
        return false;

    sqlite3_bind_text(statement, 1, scopeTypeName(scopeType), -1, SQLITE_STATIC);
    sqlite3_bind_text(statement, 2, scopeKey.c_str(), static_cast<int>(scopeKey.size()),
                      SQLITE_TRANSIENT);
    sqlite3_bind_int64(statement, 3, activeRevId);
    sqlite3_bind_int64(statement, 4, static_cast<sqlite3_int64>(keepNewest));
    const int status {sqlite3_step(statement)};
    if (status != SQLITE_DONE) {
        error = sqlite3_errmsg(mDatabase.handle());
        sqlite3_finalize(statement);
        return false;
    }
    sqlite3_finalize(statement);

    // A pruned launch revision takes its game_launch_files rows with it; the blobs those rows
    // referenced are then unreferenced and can go.
    const char* blobSql {"DELETE FROM override_blobs "
                         "WHERE sha256 NOT IN (SELECT sha256 FROM game_launch_files)"};
    if (!execSql(mDatabase.handle(), blobSql, error))
        return false;
    return true;
}
