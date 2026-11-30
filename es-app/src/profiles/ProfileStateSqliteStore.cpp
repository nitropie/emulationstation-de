//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileStateSqliteStore.cpp
//
//  SQLite personal-state store for one profile and one system.
//

#include "profiles/ProfileStateSqliteStore.h"

#include "profiles/RevisionSummary.h"

#include "MetaData.h"
#include "profiles/ProfileStateJson.h"

#include "rapidjson/document.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace
{
    const MetaDataListType listTypeFor(const ProfileRecordType type)
    {
        return type == ProfileRecordType::game ? GAME_METADATA : FOLDER_METADATA;
    }

    const char* recordTypeName(const ProfileRecordType type)
    {
        return type == ProfileRecordType::game ? "game" : "folder";
    }

    void applyDefaults(MetaDataList& record)
    {
        for (const MetaDataDecl& decl : record.getMDD()) {
            if (isPersonalMetadata(decl))
                record.setApplied(decl.key, decl.defaultValue);
        }
    }

    std::string quoted(const std::string& text)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer {buffer};
        writer.String(text.c_str(), static_cast<rapidjson::SizeType>(text.size()));
        return std::string {buffer.GetString(), buffer.GetSize()};
    }

    bool prepare(sqlite3* db, const char* sql, sqlite3_stmt** statement, std::string& error)
    {
        if (sqlite3_prepare_v2(db, sql, -1, statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        return true;
    }

    bool exec(sqlite3* db, const char* sql, std::string& error)
    {
        char* message {nullptr};
        if (sqlite3_exec(db, sql, nullptr, nullptr, &message) != SQLITE_OK) {
            error = message != nullptr ? message : sqlite3_errmsg(db);
            if (message != nullptr)
                sqlite3_free(message);
            return false;
        }
        return true;
    }

    std::string columnText(sqlite3_stmt* statement, int column)
    {
        const unsigned char* text {sqlite3_column_text(statement, column)};
        if (text == nullptr)
            return std::string {};
        return std::string {reinterpret_cast<const char*>(text),
                            static_cast<std::size_t>(sqlite3_column_bytes(statement, column))};
    }

    bool bindText(sqlite3_stmt* statement, int index, const std::string& value)
    {
        return sqlite3_bind_text(statement, index, value.c_str(), static_cast<int>(value.size()),
                                 SQLITE_TRANSIENT) == SQLITE_OK;
    }

    // Reads one string member of a payload object. `isNull` distinguishes a JSON null from an
    // empty string.
    bool memberString(const rapidjson::Value& object,
                      const char* key,
                      std::string& value,
                      bool& isNull,
                      std::string& error)
    {
        const rapidjson::Value::ConstMemberIterator member {object.FindMember(key)};
        if (member == object.MemberEnd() || (!member->value.IsString() && !member->value.IsNull())) {
            error = std::string {"the payload has no usable \""} + key + "\" member";
            return false;
        }
        if (member->value.IsNull()) {
            value.clear();
            isNull = true;
            return true;
        }
        value.assign(member->value.GetString(), member->value.GetStringLength());
        isNull = false;
        return true;
    }

    bool memberBool(const rapidjson::Value& object, const char* key, bool& value, std::string& error)
    {
        const rapidjson::Value::ConstMemberIterator member {object.FindMember(key)};
        if (member == object.MemberEnd() || !member->value.IsBool()) {
            error = std::string {"the payload has no usable \""} + key + "\" member";
            return false;
        }
        value = member->value.GetBool();
        return true;
    }
} // namespace

// -------------------------------------------------------------------------------------------------
// PayloadBuilder and payload readers.

void ProfileState::PayloadBuilder::setString(const std::string& key, const std::string& value)
{
    mMembers[key] = value.empty() ? std::string {"null"} : quoted(value);
}

void ProfileState::PayloadBuilder::setInt(const std::string& key, const long long value)
{
    mMembers[key] = std::to_string(value);
}

void ProfileState::PayloadBuilder::setBool(const std::string& key, const bool value)
{
    mMembers[key] = value ? "true" : "false";
}

std::string ProfileState::PayloadBuilder::json() const
{
    // std::map iterates in byte order, which is the canonical, deterministic key order.
    std::string result {"{"};
    bool first {true};
    for (const std::pair<const std::string, std::string>& member : mMembers) {
        if (!first)
            result.push_back(',');
        first = false;
        result += quoted(member.first);
        result.push_back(':');
        result += member.second;
    }
    result.push_back('}');
    return result;
}

namespace
{
    bool readPayload(const std::string& payloadJson, rapidjson::Document& document, std::string& error)
    {
        document.Parse(payloadJson.c_str(), payloadJson.size());
        if (document.HasParseError() || !document.IsObject()) {
            error = "the payload is not a JSON object";
            return false;
        }
        return true;
    }
} // namespace

bool ProfileState::payloadReadString(const std::string& payloadJson,
                                     const std::string& key,
                                     std::string& value,
                                     bool& isNull,
                                     std::string& error)
{
    rapidjson::Document document;
    if (!readPayload(payloadJson, document, error))
        return false;
    return memberString(document, key.c_str(), value, isNull, error);
}

bool ProfileState::payloadReadBool(const std::string& payloadJson,
                                   const std::string& key,
                                   bool& value,
                                   std::string& error)
{
    rapidjson::Document document;
    if (!readPayload(payloadJson, document, error))
        return false;
    return memberBool(document, key.c_str(), value, error);
}

bool ProfileState::payloadReadInt(const std::string& payloadJson,
                                  const std::string& key,
                                  long long& value,
                                  std::string& error)
{
    rapidjson::Document document;
    if (!readPayload(payloadJson, document, error))
        return false;
    const rapidjson::Value::ConstMemberIterator member {document.FindMember(key.c_str())};
    if (member == document.MemberEnd() || !member->value.IsInt64()) {
        error = "the payload has no usable \"" + key + "\" member";
        return false;
    }
    value = member->value.GetInt64();
    return true;
}

// -------------------------------------------------------------------------------------------------
// SqliteStore.

std::string ProfileState::SqliteStore::recordId(const ProfileRecordType type,
                                                const std::string& path)
{
    return std::string {recordTypeName(type)} + ":" + path;
}

std::string ProfileState::SqliteStore::scopeKey(const ProfileRecordType type,
                                                const std::string& path,
                                                const std::string& system)
{
    return system + ":" + recordTypeName(type) + ":" + path;
}

std::string ProfileState::SqliteStore::runtimeSummary(const RevisionScopeType scope,
                                                       const std::string& key,
                                                       const std::string& base,
                                                       const std::string& payload) const
{
    // An explicit commit summary (a seed or a migration) is used verbatim; an ordinary runtime
    // commit names the fields that differ from the active head.
    if (!mCommitSummary.empty())
        return mCommitSummary;
    const std::optional<RevisionRecord> head {mRevisions.getActiveHead(scope, key)};
    return RevisionSummary::scoped(base, head ? head->payloadJson : std::string {"{}"}, payload);
}

std::string ProfileState::SqliteStore::displaySummary(const ProfileRecordType type,
                                                      const std::string& path)
{
    return (type == ProfileRecordType::game ? "Game preferences: " : "Folder preferences: ") +
           path;
}

ProfileState::SqliteStore::SqliteStore(Session session,
                                       ProfileDatabase& database,
                                       RevisionStore& revisions)
    : SqliteStore(std::move(session), database, revisions, RevisionSource::ui, std::string())
{
}

ProfileState::SqliteStore::SqliteStore(Session session,
                                       ProfileDatabase& database,
                                       RevisionStore& revisions,
                                       RevisionSource commitSource,
                                       std::string commitSummary)
    : mDatabase {database}
    , mRevisions {revisions}
    , mSession {std::move(session)}
    , mCommitSource(commitSource)
    , mCommitSummary(std::move(commitSummary))
{
    if (!mDatabase.isResolved()) {
        mResolved = false;
        mFileErrors.push_back(mDatabase.error().empty() ? "the profile database is unresolved"
                                                        : mDatabase.error());
        rebuildErrors();
        return;
    }

    std::string error;
    if (!load(error)) {
        mResolved = false;
        mFileErrors.push_back("the personal state of \"" + mSession.system +
                              "\" could not be read: " + error);
    }
    rebuildErrors();
}

void ProfileState::SqliteStore::rebuildErrors()
{
    mErrors = mFileErrors;
    for (const std::pair<const std::string, std::string>& entry : mRecordEditErrors)
        mErrors.push_back(entry.second);
    for (const std::pair<const std::string, std::string>& entry : mPreferenceEditErrors)
        mErrors.push_back(entry.second);
}

ProfileState::SqliteStore::Record& ProfileState::SqliteStore::recordFor(
    const ProfileRecordType type,
    const std::string& path)
{
    Record& record {mRecords[recordId(type, path)]};
    record.type = type;
    record.path = path;
    return record;
}

const ProfileState::SqliteStore::Record* ProfileState::SqliteStore::findRecord(
    const ProfileRecordType type,
    const std::string& path) const
{
    const std::map<std::string, Record>::const_iterator found {mRecords.find(recordId(type, path))};
    return found == mRecords.end() ? nullptr : &found->second;
}

bool ProfileState::SqliteStore::load(std::string& error)
{
    sqlite3* db {mDatabase.handle()};

    {
        const char* sql {
            "SELECT record_type, record_path, favorite, completed, playcount, playtime_sec, "
            "lastplayed FROM play_status WHERE system = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(db, sql, &statement, error))
            return false;
        sqlite3_bind_text(statement, 1, mSession.system.c_str(),
                          static_cast<int>(mSession.system.size()), SQLITE_TRANSIENT);
        int status {0};
        while ((status = sqlite3_step(statement)) == SQLITE_ROW) {
            const ProfileRecordType type {std::string {columnText(statement, 0)} == "folder"
                                              ? ProfileRecordType::folder
                                              : ProfileRecordType::game};
            Record& record {recordFor(type, columnText(statement, 1))};
            record.favorite = sqlite3_column_int(statement, 2) != 0;
            record.completed = sqlite3_column_int(statement, 3) != 0;
            record.playcount = sqlite3_column_int64(statement, 4);
            record.playtimeSec = sqlite3_column_int64(statement, 5);
            record.lastplayed = columnText(statement, 6);
            record.hasPlayStatus = true;
        }
        sqlite3_finalize(statement);
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(db);
            return false;
        }
    }

    {
        const char* sql {
            "SELECT record_type, record_path, hidden, hidemetadata, collectionsortname, screen, "
            "controller, altemulator FROM game_prefs WHERE system = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(db, sql, &statement, error))
            return false;
        sqlite3_bind_text(statement, 1, mSession.system.c_str(),
                          static_cast<int>(mSession.system.size()), SQLITE_TRANSIENT);
        int status {0};
        while ((status = sqlite3_step(statement)) == SQLITE_ROW) {
            const ProfileRecordType type {std::string {columnText(statement, 0)} == "folder"
                                              ? ProfileRecordType::folder
                                              : ProfileRecordType::game};
            Record& record {recordFor(type, columnText(statement, 1))};
            record.hidden = sqlite3_column_int(statement, 2) != 0;
            record.hidemetadata = sqlite3_column_int(statement, 3) != 0;
            record.collectionsortname = columnText(statement, 4);
            record.screen = columnText(statement, 5);
            record.controller = columnText(statement, 6);
            record.altemulator = columnText(statement, 7);
            record.hasGamePrefs = true;
        }
        sqlite3_finalize(statement);
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(db);
            return false;
        }
    }

    {
        const char* sql {
            "SELECT alternative_emulator, launch_on_other_screen FROM system_prefs "
            "WHERE system = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(db, sql, &statement, error))
            return false;
        sqlite3_bind_text(statement, 1, mSession.system.c_str(),
                          static_cast<int>(mSession.system.size()), SQLITE_TRANSIENT);
        const int status {sqlite3_step(statement)};
        if (status == SQLITE_ROW) {
            if (sqlite3_column_type(statement, 0) != SQLITE_NULL) {
                mHasAlternativeEmulator = true;
                mAlternativeEmulator = columnText(statement, 0);
            }
            mLaunchOnOtherScreen = sqlite3_column_int(statement, 1) != 0;
            mHasLaunchOnOtherScreen = mLaunchOnOtherScreen != true;
        }
        else if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(db);
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
    }

    return true;
}

void ProfileState::SqliteStore::apply(const ProfileRecordKey& key, MetaDataList& record) const
{
    if (!mResolved || record.getType() != listTypeFor(key.type())) {
        applyDefaults(record);
        return;
    }

    const Record* stored {findRecord(key.type(), key.path())};
    if (stored == nullptr) {
        applyDefaults(record);
        return;
    }

    // A freshly loaded record has nothing pending: the overlay never sets the change flag.
    for (const MetaDataDecl& decl : record.getMDD()) {
        if (!isPersonalMetadata(decl))
            continue;

        const std::string* text {nullptr};
        long long number {0};
        bool flag {false};
        bool isBool {false};
        bool isInt {false};
        if (decl.key == "favorite") {
            flag = stored->favorite;
            isBool = true;
        }
        else if (decl.key == "completed") {
            flag = stored->completed;
            isBool = true;
        }
        else if (decl.key == "playcount") {
            number = stored->playcount;
            isInt = true;
        }
        else if (decl.key == "playtime") {
            number = stored->playtimeSec;
            isInt = true;
        }
        else if (decl.key == "lastplayed") {
            text = &stored->lastplayed;
        }
        else if (decl.key == "hidden") {
            flag = stored->hidden;
            isBool = true;
        }
        else if (decl.key == "hidemetadata") {
            flag = stored->hidemetadata;
            isBool = true;
        }
        else if (decl.key == "collectionsortname")
            text = &stored->collectionsortname;
        else if (decl.key == "screen")
            text = &stored->screen;
        else if (decl.key == "controller")
            text = &stored->controller;
        else if (decl.key == "altemulator")
            text = &stored->altemulator;

        if (text != nullptr) {
            const bool unset {text->empty()};
            record.setApplied(decl.key, unset ? decl.defaultValue : *text);
        }
        else if (isInt)
            record.setApplied(decl.key, std::to_string(number));
        else if (isBool)
            record.setApplied(decl.key, flag ? "true" : "false");
        else
            record.setApplied(decl.key, decl.defaultValue);
    }
}

bool ProfileState::SqliteStore::capture(const ProfileRecordKey& key, const MetaDataList& record)
{
    if (!mResolved || record.getType() != listTypeFor(key.type()))
        return false;

    const std::string id {recordId(key.type(), key.path())};
    // Only this record's previous edit error is cleared; other records keep theirs.
    mRecordEditErrors.erase(id);

    Record& stored {recordFor(key.type(), key.path())};
    std::string encodeError;
    bool encoded {true};

    auto reportFailure = [&](const char* field) {
        encoded = false;
        if (!encodeError.empty())
            encodeError += "; ";
        encodeError += "field \"" + std::string {field} +
                       "\" cannot be encoded, the stored value is kept";
    };

    auto encodedValue = [&](const MetaDataDecl& decl, std::string& json) {
        return jsonValueFromMetadata(decl, record.get(decl.key), json);
    };

    bool playChanged {false};
    bool prefsChanged {false};

    for (const MetaDataDecl& decl : record.getMDD()) {
        if (!isPersonalMetadata(decl))
            continue;

        const std::string& value {record.get(decl.key)};
        // A field at its declared default is omitted, exactly like the JSON store: the stored
        // value is cleared without validating the default text (lastplayed's default "0" is not
        // a timestamp).
        if (value == decl.defaultValue) {
            if (decl.key == "favorite" || decl.key == "completed" || decl.key == "hidden" ||
                decl.key == "hidemetadata") {
                bool& target {decl.key == "favorite"   ? stored.favorite
                              : decl.key == "completed" ? stored.completed
                              : decl.key == "hidden"    ? stored.hidden
                                                        : stored.hidemetadata};
                if (target) {
                    target = false;
                    if (decl.key == "favorite" || decl.key == "completed")
                        playChanged = true;
                    else
                        prefsChanged = true;
                }
            }
            else if (decl.key == "playcount" || decl.key == "playtime") {
                long long& target {decl.key == "playcount" ? stored.playcount : stored.playtimeSec};
                if (target != 0) {
                    target = 0;
                    playChanged = true;
                }
            }
            else if (decl.key == "lastplayed") {
                if (!stored.lastplayed.empty()) {
                    stored.lastplayed.clear();
                    playChanged = true;
                }
            }
            else {
                std::string& target {decl.key == "collectionsortname" ? stored.collectionsortname
                                      : decl.key == "screen"            ? stored.screen
                                      : decl.key == "controller"        ? stored.controller
                                      : decl.key == "altemulator"       ? stored.altemulator
                                                                        : stored.altemulator};
                if (!target.empty()) {
                    target.clear();
                    prefsChanged = true;
                }
            }
            continue;
        }

        std::string json;
        const bool valid {encodedValue(decl, json)};
        if (!valid) {
            reportFailure(decl.key.c_str());
            continue;
        }

        if (decl.key == "favorite" || decl.key == "completed" || decl.key == "hidden" ||
            decl.key == "hidemetadata") {
            const bool flag {json == "true"};
            bool& target {decl.key == "favorite"   ? stored.favorite
                          : decl.key == "completed" ? stored.completed
                          : decl.key == "hidden"    ? stored.hidden
                                                    : stored.hidemetadata};
            if (target != flag) {
                target = flag;
                if (decl.key == "favorite" || decl.key == "completed")
                    playChanged = true;
                else
                    prefsChanged = true;
            }
        }
        else if (decl.key == "playcount" || decl.key == "playtime") {
            long long number {0};
            try {
                number = std::stoll(json);
            }
            catch (const std::exception&) {
                reportFailure(decl.key.c_str());
                continue;
            }
            if (number < 0) {
                reportFailure(decl.key.c_str());
                continue;
            }
            long long& target {decl.key == "playcount" ? stored.playcount : stored.playtimeSec};
            if (target != number) {
                target = number;
                playChanged = true;
            }
        }
        else if (decl.key == "lastplayed") {
            const std::string storedValue {value == decl.defaultValue ? std::string() : value};
            if (stored.lastplayed != storedValue) {
                stored.lastplayed = storedValue;
                playChanged = true;
            }
        }
        else if (decl.key == "collectionsortname") {
            if (stored.collectionsortname != value) {
                stored.collectionsortname = value;
                prefsChanged = true;
            }
        }
        else if (decl.key == "screen") {
            if (stored.screen != value) {
                stored.screen = value;
                prefsChanged = true;
            }
        }
        else if (decl.key == "controller") {
            if (stored.controller != value) {
                stored.controller = value;
                prefsChanged = true;
            }
        }
        else if (decl.key == "altemulator") {
            if (stored.altemulator != value) {
                stored.altemulator = value;
                prefsChanged = true;
            }
        }
    }

    if (playChanged)
        mDirtyPlayStatus.insert(id);
    if (prefsChanged)
        mDirtyGamePrefs.insert(id);

    if (!encodeError.empty())
        mRecordEditErrors[id] = "record \"" + key.path() + "\": " + encodeError;
    rebuildErrors();

    // False when a field could not be encoded: the caller keeps the record pending so the edit is
    // retried and stays reported instead of being dropped.
    return encoded;
}

ProfileState::FlushResult ProfileState::SqliteStore::flush()
{
    if (!mResolved) {
        return {FlushStatus::failure,
                mErrors.empty() ? "the profile state is unresolved" : mErrors.front()};
    }

    // A flush writes several transactions: play status first, then each changed versioned scope.
    // A failure keeps the not-yet-durable staged changes, and the caller never sees success.
    if (!hasPendingWrites())
        return {FlushStatus::nothingToDo, ""};

    std::string error;
    if (!flushPlayStatus(error))
        return {FlushStatus::failure, "could not write the play status: " + error};

    if (!flushGamePrefs(error))
        return {FlushStatus::failure, "could not write the game preferences: " + error};

    if (!flushSystemPrefs(error))
        return {FlushStatus::failure, "could not write the system preferences: " + error};

    return {FlushStatus::success, ""};
}

bool ProfileState::SqliteStore::hasPendingWrites() const
{
    return !mDirtyPlayStatus.empty() || !mDirtyGamePrefs.empty() || mSystemPrefsDirty;
}

bool ProfileState::SqliteStore::flushPlayStatus(std::string& error)
{
    if (mDirtyPlayStatus.empty())
        return true;

    sqlite3* db {mDatabase.handle()};
    if (!exec(db, "BEGIN IMMEDIATE", error))
        return false;

    const char* insertSql {
        "INSERT INTO play_status (system, record_type, record_path, favorite, completed, "
        "playcount, playtime_sec, lastplayed) VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
        "favorite = excluded.favorite, completed = excluded.completed, "
        "playcount = excluded.playcount, playtime_sec = excluded.playtime_sec, "
        "lastplayed = excluded.lastplayed"};
    const char* deleteSql {
        "DELETE FROM play_status WHERE system = ? AND record_type = ? AND record_path = ?"};

    for (const std::string& id : mDirtyPlayStatus) {
        const std::map<std::string, Record>::iterator found {mRecords.find(id)};
        if (found == mRecords.end())
            continue;
        const Record& record {found->second};

        const bool defaults {!record.favorite && !record.completed && record.playcount == 0 &&
                             record.playtimeSec == 0 && record.lastplayed.empty()};

        sqlite3_stmt* statement {nullptr};
        if (!prepare(db, defaults ? deleteSql : insertSql, &statement, error)) {
            std::string rollbackError;
            exec(db, "ROLLBACK", rollbackError);
            return false;
        }

        bool bound {bindText(statement, 1, mSession.system) &&
                    bindText(statement, 2, recordTypeName(record.type)) &&
                    bindText(statement, 3, record.path)};
        if (!defaults) {
            bound = bound && sqlite3_bind_int(statement, 4, record.favorite ? 1 : 0) == SQLITE_OK &&
                    sqlite3_bind_int(statement, 5, record.completed ? 1 : 0) == SQLITE_OK &&
                    sqlite3_bind_int64(statement, 6, record.playcount) == SQLITE_OK &&
                    sqlite3_bind_int64(statement, 7, record.playtimeSec) == SQLITE_OK;
            if (record.lastplayed.empty())
                bound = bound && sqlite3_bind_null(statement, 8) == SQLITE_OK;
            else
                bound = bound && bindText(statement, 8, record.lastplayed);
        }

        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(db);
            sqlite3_finalize(statement);
            std::string rollbackError;
            exec(db, "ROLLBACK", rollbackError);
            return false;
        }
        sqlite3_finalize(statement);

        found->second.hasPlayStatus = !defaults;
    }

    if (!exec(db, "COMMIT", error)) {
        std::string rollbackError;
        exec(db, "ROLLBACK", rollbackError);
        return false;
    }

    mDirtyPlayStatus.clear();
    return true;
}

bool ProfileState::SqliteStore::flushGamePrefs(std::string& error)
{
    if (mDirtyGamePrefs.empty())
        return true;

    struct MaterializeContext {
        std::string system;
        ProfileRecordType type {ProfileRecordType::game};
        std::string path;
    };

    for (const std::string& id : std::set<std::string> {mDirtyGamePrefs}) {
        const std::map<std::string, Record>::iterator found {mRecords.find(id)};
        if (found == mRecords.end())
            continue;
        const Record& record {found->second};

        ProfileState::PayloadBuilder payload;
        payload.setString("altemulator", record.altemulator);
        payload.setString("collectionsortname", record.collectionsortname);
        payload.setString("controller", record.controller);
        payload.setBool("hidden", record.hidden);
        payload.setBool("hidemetadata", record.hidemetadata);
        payload.setString("screen", record.screen);

        const std::string json {payload.json()};
        const std::string key {scopeKey(record.type, record.path, mSession.system)};
        const MaterializeContext context {mSession.system, record.type, record.path};

        const CommitResult result {mRevisions.commitScope(
            RevisionScopeType::gamePrefs, key, mCommitSource,
            runtimeSummary(RevisionScopeType::gamePrefs, key,
                           displaySummary(record.type, record.path), json),
            json,
            [context](sqlite3* db, const std::string& payloadJson, std::string& reason) {
                std::string altemulator, collectionsortname, controller, screen;
                bool altemulatorNull {false};
                bool collectionsortnameNull {false};
                bool controllerNull {false};
                bool screenNull {false};
                bool hidden {false};
                bool hidemetadata {false};
                if (!ProfileState::payloadReadString(payloadJson, "altemulator", altemulator,
                                                     altemulatorNull, reason) ||
                    !ProfileState::payloadReadString(payloadJson, "collectionsortname",
                                                     collectionsortname, collectionsortnameNull,
                                                     reason) ||
                    !ProfileState::payloadReadString(payloadJson, "controller", controller,
                                                     controllerNull, reason) ||
                    !ProfileState::payloadReadString(payloadJson, "screen", screen, screenNull,
                                                     reason) ||
                    !ProfileState::payloadReadBool(payloadJson, "hidden", hidden, reason) ||
                    !ProfileState::payloadReadBool(payloadJson, "hidemetadata", hidemetadata,
                                                   reason))
                    return false;
                (void)altemulatorNull;
                (void)collectionsortnameNull;
                (void)controllerNull;
                (void)screenNull;

                const bool defaults {altemulator.empty() && collectionsortname.empty() &&
                                     controller.empty() && screen.empty() && !hidden &&
                                     !hidemetadata};

                const char* sql {
                    defaults ? "DELETE FROM game_prefs WHERE system = ? AND record_type = ? "
                               "AND record_path = ?"
                             : "INSERT INTO game_prefs (system, record_type, record_path, hidden, "
                               "hidemetadata, collectionsortname, screen, controller, altemulator) "
                               "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) "
                               "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
                               "hidden = excluded.hidden, hidemetadata = excluded.hidemetadata, "
                               "collectionsortname = excluded.collectionsortname, "
                               "screen = excluded.screen, controller = excluded.controller, "
                               "altemulator = excluded.altemulator"};
                sqlite3_stmt* statement {nullptr};
                if (!prepare(db, sql, &statement, reason))
                    return false;

                bool bound {bindText(statement, 1, context.system) &&
                            bindText(statement, 2, recordTypeName(context.type)) &&
                            bindText(statement, 3, context.path)};
                if (!defaults) {
                    bound = bound &&
                            sqlite3_bind_int(statement, 4, hidden ? 1 : 0) == SQLITE_OK &&
                            sqlite3_bind_int(statement, 5, hidemetadata ? 1 : 0) == SQLITE_OK;
                    auto bindNullable = [&](int index, const std::string& value) {
                        return value.empty() ? sqlite3_bind_null(statement, index) == SQLITE_OK
                                             : bindText(statement, index, value);
                    };
                    bound = bound && bindNullable(6, collectionsortname) &&
                            bindNullable(7, screen) && bindNullable(8, controller) &&
                            bindNullable(9, altemulator);
                }

                const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
                if (status != SQLITE_DONE) {
                    reason = sqlite3_errmsg(db);
                    sqlite3_finalize(statement);
                    return false;
                }
                sqlite3_finalize(statement);
                return true;
            })};

        if (result.status == CommitStatus::failure) {
            error = result.error;
            return false;
        }

        found->second.hasGamePrefs = true;
        mDirtyGamePrefs.erase(id);
    }

    return true;
}

bool ProfileState::SqliteStore::flushSystemPrefs(std::string& error)
{
    if (!mSystemPrefsDirty)
        return true;

    ProfileState::PayloadBuilder payload;
    payload.setString("alternative_emulator", mAlternativeEmulator);
    payload.setBool("launch_on_other_screen", mLaunchOnOtherScreen);

    const std::string system {mSession.system};
    const std::string json {payload.json()};
    const CommitResult result {mRevisions.commitScope(
        RevisionScopeType::systemPrefs, system, mCommitSource,
        runtimeSummary(RevisionScopeType::systemPrefs, system, "System preferences", json), json,
        [system](sqlite3* db, const std::string& payloadJson, std::string& reason) {
            std::string alternative;
            bool alternativeNull {false};
            bool launchOnOtherScreen {true};
            if (!ProfileState::payloadReadString(payloadJson, "alternative_emulator", alternative,
                                                 alternativeNull, reason) ||
                !ProfileState::payloadReadBool(payloadJson, "launch_on_other_screen",
                                               launchOnOtherScreen, reason))
                return false;
            (void)alternativeNull;

            const bool defaults {alternative.empty() && launchOnOtherScreen};
            const char* sql {
                defaults ? "DELETE FROM system_prefs WHERE system = ?"
                         : "INSERT INTO system_prefs (system, alternative_emulator, "
                           "launch_on_other_screen) VALUES (?, ?, ?) "
                           "ON CONFLICT(system) DO UPDATE SET "
                           "alternative_emulator = excluded.alternative_emulator, "
                           "launch_on_other_screen = excluded.launch_on_other_screen"};
            sqlite3_stmt* statement {nullptr};
            if (!prepare(db, sql, &statement, reason))
                return false;

            bool bound {bindText(statement, 1, system)};
            if (!defaults) {
                bound = bound && (alternative.empty()
                                      ? sqlite3_bind_null(statement, 2) == SQLITE_OK
                                      : bindText(statement, 2, alternative)) &&
                        sqlite3_bind_int(statement, 3, launchOnOtherScreen ? 1 : 0) == SQLITE_OK;
            }

            const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
            if (status != SQLITE_DONE) {
                reason = sqlite3_errmsg(db);
                sqlite3_finalize(statement);
                return false;
            }
            sqlite3_finalize(statement);
            return true;
        })};

    if (result.status == CommitStatus::failure) {
        error = result.error;
        return false;
    }

    mSystemPrefsDirty = false;
    return true;
}

void ProfileState::SqliteStore::setAlternativeEmulator(const std::string& value)
{
    mPreferenceEditErrors.erase("alternativeEmulator");

    if (!value.empty() && !isValidUtf8(value)) {
        mPreferenceEditErrors["alternativeEmulator"] = "alternativeEmulator is not valid UTF-8";
        rebuildErrors();
        return;
    }

    const std::string stored {mHasAlternativeEmulator ? mAlternativeEmulator : std::string()};
    if (stored == value) {
        rebuildErrors();
        return;
    }

    mAlternativeEmulator = value;
    mHasAlternativeEmulator = !value.empty();
    mSystemPrefsDirty = true;
    rebuildErrors();
}

void ProfileState::SqliteStore::setLaunchOnOtherScreen(const bool value)
{
    mPreferenceEditErrors.erase("launchOnOtherScreen");

    if (mLaunchOnOtherScreen == value && mHasLaunchOnOtherScreen == (value != true)) {
        rebuildErrors();
        return;
    }

    mLaunchOnOtherScreen = value;
    mHasLaunchOnOtherScreen = value != true;
    mSystemPrefsDirty = true;
    rebuildErrors();
}

bool ProfileState::SqliteStore::reloadGamePrefs(const ProfileRecordType type,
                                                const std::string& path,
                                                std::string& error)
{
    sqlite3* db {mDatabase.handle()};
    const char* sql {
        "SELECT hidden, hidemetadata, collectionsortname, screen, controller, altemulator "
        "FROM game_prefs WHERE system = ? AND record_type = ? AND record_path = ?"};
    sqlite3_stmt* statement {nullptr};
    if (!prepare(db, sql, &statement, error))
        return false;

    bool bound {bindText(statement, 1, mSession.system) &&
                bindText(statement, 2, recordTypeName(type)) && bindText(statement, 3, path)};
    const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
    if (status == SQLITE_ROW) {
        Record& record {recordFor(type, path)};
        record.hidden = sqlite3_column_int(statement, 0) != 0;
        record.hidemetadata = sqlite3_column_int(statement, 1) != 0;
        record.collectionsortname = columnText(statement, 2);
        record.screen = columnText(statement, 3);
        record.controller = columnText(statement, 4);
        record.altemulator = columnText(statement, 5);
        record.hasGamePrefs = true;
    }
    else if (status == SQLITE_DONE) {
        Record& record {recordFor(type, path)};
        record.hidden = false;
        record.hidemetadata = false;
        record.collectionsortname.clear();
        record.screen.clear();
        record.controller.clear();
        record.altemulator.clear();
        record.hasGamePrefs = false;
    }
    else {
        error = sqlite3_errmsg(db);
        sqlite3_finalize(statement);
        return false;
    }

    sqlite3_finalize(statement);
    return true;
}

bool ProfileState::SqliteStore::reloadSystemPrefs(std::string& error)
{
    sqlite3* db {mDatabase.handle()};
    const char* sql {
        "SELECT alternative_emulator, launch_on_other_screen FROM system_prefs "
        "WHERE system = ?"};
    sqlite3_stmt* statement {nullptr};
    if (!prepare(db, sql, &statement, error))
        return false;

    bool bound {bindText(statement, 1, mSession.system)};
    const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
    if (status == SQLITE_ROW) {
        mHasAlternativeEmulator = sqlite3_column_type(statement, 0) != SQLITE_NULL;
        mAlternativeEmulator = mHasAlternativeEmulator ? columnText(statement, 0) : std::string();
        mLaunchOnOtherScreen = sqlite3_column_int(statement, 1) != 0;
        mHasLaunchOnOtherScreen = mLaunchOnOtherScreen != true;
    }
    else if (status == SQLITE_DONE) {
        mHasAlternativeEmulator = false;
        mAlternativeEmulator.clear();
        mLaunchOnOtherScreen = true;
        mHasLaunchOnOtherScreen = false;
    }
    else {
        error = sqlite3_errmsg(db);
        sqlite3_finalize(statement);
        return false;
    }

    sqlite3_finalize(statement);
    return true;
}

bool ProfileState::SqliteStore::rollbackGamePrefs(const ProfileRecordKey& key,
                                                  const sqlite3_int64 targetRevId,
                                                  std::string& error)
{
    RollbackOutcome ignored {RollbackOutcome::committed};
    return rollbackGamePrefs(key, targetRevId, error, ignored);
}

bool ProfileState::SqliteStore::rollbackGamePrefs(const ProfileRecordKey& key,
                                                  const sqlite3_int64 targetRevId,
                                                  std::string& error,
                                                  RollbackOutcome& outcome)
{
    outcome = RollbackOutcome::committed;
    if (!mResolved) {
        error = mErrors.empty() ? "the profile state is unresolved" : mErrors.front();
        return false;
    }

    const std::string id {recordId(key.type(), key.path())};
    if (mDirtyGamePrefs.count(id) != 0) {
        error = "the game preferences of \"" + key.path() + "\" have staged changes";
        return false;
    }

    struct MaterializeContext {
        std::string system;
        ProfileRecordType type {ProfileRecordType::game};
        std::string path;
    };
    const MaterializeContext context {mSession.system, key.type(), key.path()};

    const std::optional<RevisionRecord> target {mRevisions.getRevision(targetRevId)};
    if (!target || target->scope != RevisionScopeType::gamePrefs ||
        target->scopeKey != scopeKey(key.type(), key.path(), mSession.system)) {
        error = "the revision does not belong to this record's game preferences";
        return false;
    }
    const std::optional<RevisionRecord> head {mRevisions.getActiveHead(
        RevisionScopeType::gamePrefs, scopeKey(key.type(), key.path(), mSession.system))};
    if (head && head->payloadSha256 == target->payloadSha256) {
        error.clear();
        outcome = RollbackOutcome::noOp;
        return true;
    }
    const CommitResult result {mRevisions.rollbackScope(
        RevisionScopeType::gamePrefs, scopeKey(key.type(), key.path(), mSession.system),
        targetRevId,
        RevisionSummary::rollback(displaySummary(key.type(), key.path()), target->createdAt),
        [context](sqlite3* db, const std::string& payloadJson, std::string& reason) {
            std::string altemulator, collectionsortname, controller, screen;
            bool altemulatorNull {false};
            bool collectionsortnameNull {false};
            bool controllerNull {false};
            bool screenNull {false};
            bool hidden {false};
            bool hidemetadata {false};
            if (!ProfileState::payloadReadString(payloadJson, "altemulator", altemulator,
                                                 altemulatorNull, reason) ||
                !ProfileState::payloadReadString(payloadJson, "collectionsortname",
                                                 collectionsortname, collectionsortnameNull,
                                                 reason) ||
                !ProfileState::payloadReadString(payloadJson, "controller", controller,
                                                 controllerNull, reason) ||
                !ProfileState::payloadReadString(payloadJson, "screen", screen, screenNull,
                                                 reason) ||
                !ProfileState::payloadReadBool(payloadJson, "hidden", hidden, reason) ||
                !ProfileState::payloadReadBool(payloadJson, "hidemetadata", hidemetadata, reason))
                return false;
            (void)altemulatorNull;
            (void)collectionsortnameNull;
            (void)controllerNull;
            (void)screenNull;

            const bool defaults {altemulator.empty() && collectionsortname.empty() &&
                                 controller.empty() && screen.empty() && !hidden && !hidemetadata};
            const char* sql {
                defaults ? "DELETE FROM game_prefs WHERE system = ? AND record_type = ? "
                           "AND record_path = ?"
                         : "INSERT INTO game_prefs (system, record_type, record_path, hidden, "
                           "hidemetadata, collectionsortname, screen, controller, altemulator) "
                           "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?) "
                           "ON CONFLICT(system, record_type, record_path) DO UPDATE SET "
                           "hidden = excluded.hidden, hidemetadata = excluded.hidemetadata, "
                           "collectionsortname = excluded.collectionsortname, "
                           "screen = excluded.screen, controller = excluded.controller, "
                           "altemulator = excluded.altemulator"};
            sqlite3_stmt* statement {nullptr};
            if (!prepare(db, sql, &statement, reason))
                return false;

            bool bound {bindText(statement, 1, context.system) &&
                        bindText(statement, 2, recordTypeName(context.type)) &&
                        bindText(statement, 3, context.path)};
            if (!defaults) {
                bound = bound && sqlite3_bind_int(statement, 4, hidden ? 1 : 0) == SQLITE_OK &&
                        sqlite3_bind_int(statement, 5, hidemetadata ? 1 : 0) == SQLITE_OK;
                auto bindNullable = [&](int index, const std::string& value) {
                    return value.empty() ? sqlite3_bind_null(statement, index) == SQLITE_OK
                                         : bindText(statement, index, value);
                };
                bound = bound && bindNullable(6, collectionsortname) &&
                        bindNullable(7, screen) && bindNullable(8, controller) &&
                        bindNullable(9, altemulator);
            }

            const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
            if (status != SQLITE_DONE) {
                reason = sqlite3_errmsg(db);
                sqlite3_finalize(statement);
                return false;
            }
            sqlite3_finalize(statement);
            return true;
        })};

    if (result.status == CommitStatus::failure) {
        error = result.error;
        return false;
    }

    return reloadGamePrefs(key.type(), key.path(), error);
}

bool ProfileState::SqliteStore::rollbackSystemPrefs(const sqlite3_int64 targetRevId,
                                                    std::string& error)
{
    RollbackOutcome ignored {RollbackOutcome::committed};
    return rollbackSystemPrefs(targetRevId, error, ignored);
}

bool ProfileState::SqliteStore::rollbackSystemPrefs(const sqlite3_int64 targetRevId,
                                                    std::string& error,
                                                    RollbackOutcome& outcome)
{
    outcome = RollbackOutcome::committed;
    if (!mResolved) {
        error = mErrors.empty() ? "the profile state is unresolved" : mErrors.front();
        return false;
    }

    if (mSystemPrefsDirty) {
        error = "the system preferences have staged changes";
        return false;
    }

    const std::string system {mSession.system};
    const std::optional<RevisionRecord> target {mRevisions.getRevision(targetRevId)};
    if (!target || target->scope != RevisionScopeType::systemPrefs ||
        target->scopeKey != system) {
        error = "the revision does not belong to this system's preferences";
        return false;
    }
    const std::optional<RevisionRecord> head {mRevisions.getActiveHead(
        RevisionScopeType::systemPrefs, system)};
    if (head && head->payloadSha256 == target->payloadSha256) {
        error.clear();
        outcome = RollbackOutcome::noOp;
        return true;
    }
    const CommitResult result {mRevisions.rollbackScope(
        RevisionScopeType::systemPrefs, system, targetRevId,
        RevisionSummary::rollback("System preferences", target->createdAt),
        [system](sqlite3* db, const std::string& payloadJson, std::string& reason) {
            std::string alternative;
            bool alternativeNull {false};
            bool launchOnOtherScreen {true};
            if (!ProfileState::payloadReadString(payloadJson, "alternative_emulator", alternative,
                                                 alternativeNull, reason) ||
                !ProfileState::payloadReadBool(payloadJson, "launch_on_other_screen",
                                               launchOnOtherScreen, reason))
                return false;
            (void)alternativeNull;

            const bool defaults {alternative.empty() && launchOnOtherScreen};
            const char* sql {
                defaults ? "DELETE FROM system_prefs WHERE system = ?"
                         : "INSERT INTO system_prefs (system, alternative_emulator, "
                           "launch_on_other_screen) VALUES (?, ?, ?) "
                           "ON CONFLICT(system) DO UPDATE SET "
                           "alternative_emulator = excluded.alternative_emulator, "
                           "launch_on_other_screen = excluded.launch_on_other_screen"};
            sqlite3_stmt* statement {nullptr};
            if (!prepare(db, sql, &statement, reason))
                return false;

            bool bound {bindText(statement, 1, system)};
            if (!defaults) {
                bound = bound && (alternative.empty()
                                      ? sqlite3_bind_null(statement, 2) == SQLITE_OK
                                      : bindText(statement, 2, alternative)) &&
                        sqlite3_bind_int(statement, 3, launchOnOtherScreen ? 1 : 0) == SQLITE_OK;
            }

            const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
            if (status != SQLITE_DONE) {
                reason = sqlite3_errmsg(db);
                sqlite3_finalize(statement);
                return false;
            }
            sqlite3_finalize(statement);
            return true;
        })};

    if (result.status == CommitStatus::failure) {
        error = result.error;
        return false;
    }

    return reloadSystemPrefs(error);
}
