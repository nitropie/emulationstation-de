//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSettingsStore.cpp
//

#include "profiles/ProfileSettingsStore.h"

#include <algorithm>

#include "Log.h"
#include "Settings.h"
#include "profiles/RevisionSummary.h"

#include "rapidjson/document.h"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace
{
    bool fail(std::string& error, const std::string& reason)
    {
        error = reason;
        return false;
    }

    bool sameValue(const Settings::Value& left, const Settings::Value& right)
    {
        if (left.type != right.type)
            return false;

        switch (left.type) {
            case Settings::Type::Bool:
                return left.boolean == right.boolean;
            case Settings::Type::Int:
                return left.integer == right.integer;
            case Settings::Type::Float:
                // Exact equality, as the payload ruling requires: a value is "the default" only
                // when it is the very same float.
                return left.floating == right.floating;
            case Settings::Type::String:
                return left.text == right.text;
        }

        return false;
    }

    void appendJsonString(std::string& out, const std::string& text)
    {
        out.push_back('"');
        for (const char character : text) {
            const unsigned char byte {static_cast<unsigned char>(character)};
            switch (byte) {
                case '"':
                    out += "\\\"";
                    break;
                case '\\':
                    out += "\\\\";
                    break;
                case '\b':
                    out += "\\b";
                    break;
                case '\f':
                    out += "\\f";
                    break;
                case '\n':
                    out += "\\n";
                    break;
                case '\r':
                    out += "\\r";
                    break;
                case '\t':
                    out += "\\t";
                    break;
                default:
                    if (byte < 0x20) {
                        char escaped[7];
                        std::snprintf(escaped, sizeof(escaped), "\\u%04x", byte);
                        out += escaped;
                    }
                    else {
                        out.push_back(character);
                    }
            }
        }
        out.push_back('"');
    }

    std::string payloadMember(const std::string& type, const std::string& value)
    {
        std::string member {"{\"type\":"};
        appendJsonString(member, type);
        member += ",\"value\":";
        appendJsonString(member, value);
        member.push_back('}');
        return member;
    }

    // The canonical payload object: keys in byte order, compact JSON, with each member holding
    // the type and the text form. An empty map is "{}".
    std::string serializeMembers(const std::map<std::string, std::string>& members)
    {
        std::string payload {"{"};
        bool first {true};
        for (const auto& member : members) {
            if (!first)
                payload.push_back(',');
            first = false;
            appendJsonString(payload, member.first);
            payload.push_back(':');
            payload += member.second;
        }
        payload.push_back('}');
        return payload;
    }

    bool prepare(sqlite3* db, const char* sql, sqlite3_stmt** statement, std::string& error)
    {
        if (sqlite3_prepare_v2(db, sql, -1, statement, nullptr) != SQLITE_OK)
            return fail(error, sqlite3_errmsg(db));
        return true;
    }
} // namespace

namespace ProfileSettings
{
    Store::Store(ProfileDatabase& database, RevisionStore& revisions)
        : Store(database, revisions, RevisionSource::ui, "UI settings")
    {
    }

    Store::Store(ProfileDatabase& database,
                 RevisionStore& revisions,
                 RevisionSource commitSource,
                 std::string commitSummary)
        : mDatabase(database)
        , mRevisions(revisions)
        , mCommitSource(commitSource)
        , mCommitSummary(std::move(commitSummary))
    {
    }

    bool Store::initialize(const Bundle& bundle, std::string& error)
    {
        mResolved = false;
        mError.clear();
        mCarried.clear();
        mBundle = bundle;
        mHasBundle = true;

        bool hasHead {false};
        if (!readHead(hasHead, error)) {
            mError = error;
            return false;
        }

        std::vector<Row> rows;
        if (!readRows(rows, error)) {
            mError = error;
            return false;
        }

        // Policy first, then the stored rows with the policy filter: this is what makes a policy
        // key win over a pre-existing ui_settings row and keeps the row out of memory entirely.
        if (!applyPolicy(bundle, error)) {
            mError = error;
            return false;
        }

        // The live defaults are the base for every profile, whether or not it has
        // an override head; the stored rows then win over the seed.
        if (!applySeed(bundle, error)) {
            mError = error;
            return false;
        }
        if (hasHead) {
            mOverrideKeys.clear();
            for (const Row& row : rows) {
                Settings::Type registered;
                Settings::Type stored;
                if (Settings::getInstance()->settingType(row.key, registered) &&
                    typeFromName(row.type, stored) && stored == registered &&
                    (!Settings::getInstance()->isPolicyKey(row.key) || isAdminPolicy(row.key)) &&
                    !Settings::getInstance()->isEphemeral(row.key) &&
                    !Settings::isSkippedKey(row.key) && row.key != "ApplicationRelease")
                    mOverrideKeys.insert(row.key);
            }
            if (!applyRows(rows, error)) {
                mError = error;
                return false;
            }
        }
        else {
            mOverrideKeys.clear();
            if (!rows.empty()) {
                error = "the profile settings rows exist without an active revision";
                mError = error;
                return false;
            }
        }

        Settings::getInstance()->clearUnsavedChanges();
        mError.clear();
        mResolved = true;
        return true;
    }

    void Store::installSaveHandler()
    {
        Settings::getInstance()->setProfileSaveHandler([this]() {
            std::string error;
            const std::string payload {buildPayload()};
            const std::optional<RevisionRecord> head {
                mRevisions.getActiveHead(RevisionScopeType::uiSettings, "")};
            // Truly unchanged: no head at all, or the head is already the empty
            // override set. A transition from overrides to empty must commit so
            // USE DEVICE DEFAULT cannot be undone by a restart or rollback.
            if (payload == "{}" && (!head || head->payloadJson == "{}"))
                return true;
            if (!commitSettingsPayload(mRevisions, payload, mCommitSource,
                                       runtimeSummary(payload), error)) {
                LOG(LogError) << "Profile mode: cannot save the UI settings: " << error;
                return false;
            }
            loadOverrideKeys(payload);
            return true;
        });
    }

    std::string buildCanonicalPayload(const Settings& settings,
                                      const std::map<std::string, CarriedRow>& carried)
    {
        std::map<std::string, std::string> members;

        for (const Settings::Entry& entry : settings.settingEntries()) {
            if (Settings::isSkippedKey(entry.name) || settings.isEphemeral(entry.name) ||
                settings.isPolicyKey(entry.name) || entry.name == "ApplicationRelease")
                continue;

            Settings::Value current;
            Settings::Value compiledDefault;
            if (!settings.currentValue(entry.name, current) ||
                !settings.defaultValue(entry.name, compiledDefault))
                continue;

            if (sameValue(current, compiledDefault))
                continue;

            members[entry.name] = payloadMember(typeName(current.type),
                                                formatValueText(current));
        }

        for (const auto& carriedEntry : carried) {
            if (members.find(carriedEntry.first) != members.end())
                continue;
            members[carriedEntry.first] =
                payloadMember(carriedEntry.second.type, carriedEntry.second.value);
        }

        return serializeMembers(members);
    }

    // The ui_settings payload for a profile: only the keys whose current value
    // differs from the live device default (or the compiled default for a key
    // the device does not manage). An absent row therefore inherits live.
    std::string buildPayloadAgainstSeed(
        const Settings& settings,
        const std::map<std::string, CarriedRow>& carried,
        const std::vector<BundleEntry>& seed,
        const std::set<std::string>& explicitKeys)
    {
        std::map<std::string, Settings::Value> defaults;
        for (const BundleEntry& entry : seed) {
            Settings::Type registeredType;
            Settings::Type bundleType;
            Settings::Value value;
            std::string error;
            if (!typeFromName(entry.type, bundleType) ||
                !settings.settingType(entry.name, registeredType) ||
                registeredType != bundleType ||
                !parseValueText(bundleType, entry.value, value, error)) {
                continue;
            }
            defaults.emplace(entry.name, value);
        }

        std::map<std::string, std::string> members;
        for (const Settings::Entry& entry : settings.settingEntries()) {
            if (Settings::isSkippedKey(entry.name) || settings.isEphemeral(entry.name) ||
                settings.isPolicyKey(entry.name) || entry.name == "ApplicationRelease")
                continue;

            Settings::Value current;
            if (!settings.currentValue(entry.name, current))
                continue;
            Settings::Value baseline;
            const auto seeded {defaults.find(entry.name)};
            if (seeded != defaults.end())
                baseline = seeded->second;
            else if (!settings.defaultValue(entry.name, baseline))
                continue;

            if (sameValue(current, baseline) && explicitKeys.find(entry.name) == explicitKeys.end())
                continue;

            members[entry.name] = payloadMember(typeName(current.type),
                                                formatValueText(current));
        }

        for (const auto& carriedEntry : carried) {
            if (members.find(carriedEntry.first) != members.end())
                continue;
            members[carriedEntry.first] =
                payloadMember(carriedEntry.second.type, carriedEntry.second.value);
        }

        return serializeMembers(members);
    }

    bool commitSettingsPayload(RevisionStore& revisions,
                               const std::string& payload,
                               RevisionSource source,
                               const std::string& summary,
                               std::string& error)
    {
        const CommitResult result {
            revisions.commitScope(RevisionScopeType::uiSettings, "", source, summary, payload,
                                  [](sqlite3* db, const std::string& json, std::string& reason) {
                                      return Store::materialize(db, json, reason);
                                  })};
        if (result.status == CommitStatus::failure) {
            error = result.error;
            return false;
        }
        error.clear();
        return true;
    }

    std::string Store::runtimeSummary(const std::string& payload) const
    {
        // A caller that installs its own text (seed, migration) keeps it. The ordinary menu
        // commit names the keys that changed, diffed against the active head.
        if (mCommitSummary != "UI settings")
            return mCommitSummary;
        static const std::map<std::string, std::string> defaults {
            {"ThemeColorScheme", ""}, {"ThemeFontSize", ""}, {"ThemeVariant", ""}};
        const std::optional<RevisionRecord> head {
            mRevisions.getActiveHead(RevisionScopeType::uiSettings, "")};
        return RevisionSummary::uiSettings(head ? head->payloadJson : std::string {"{}"}, payload,
                                           defaults);
    }

    std::string Store::buildPayload() const
    {
        return buildPayloadAgainstSeed(*Settings::getInstance(), mCarried, mBundle.seed,
                                       mOverrideKeys);
    }

    void Store::reapplyPayload(const Bundle& bundle, const std::string& payload)
    {
        Settings* settings {Settings::getInstance()};
        settings->resetPersistableToDefaults();
        mCarried.clear();
        // The bundle passed validation in initialize and the payload was written by this store,
        // so neither step can fail here.
        std::string ignored;
        if (!applyPolicy(bundle, ignored))
            LOG(LogError) << "Profile history: cannot re-apply the policy: " << ignored;
        if (!applySeed(bundle, ignored))
            LOG(LogError) << "Profile history: cannot re-apply the device defaults: " << ignored;

        rapidjson::Document document;
        document.Parse(payload.c_str(), payload.size());
        if (document.HasParseError() || !document.IsObject())
            return;
        for (rapidjson::Value::ConstMemberIterator member {document.MemberBegin()};
             member != document.MemberEnd(); ++member) {
            const std::string key {member->name.GetString()};
            if (!member->value.IsObject())
                continue;
            const rapidjson::Value::ConstMemberIterator type {
                member->value.FindMember("type")};
            const rapidjson::Value::ConstMemberIterator value {
                member->value.FindMember("value")};
            if (type == member->value.MemberEnd() || !type->value.IsString() ||
                value == member->value.MemberEnd() || !value->value.IsString())
                continue;
            Settings::Type registered;
            if (!settings->settingType(key, registered)) {
                mCarried[key] = CarriedRow {type->value.GetString(), value->value.GetString()};
                continue;
            }
            if (settings->isEphemeral(key))
                continue;
            Settings::Type storedType;
            if (!typeFromName(type->value.GetString(), storedType) || storedType != registered)
                continue;
            Settings::Value parsed;
            if (!parseValueText(registered, value->value.GetString(), parsed, ignored))
                continue;
            if (isAdminPolicy(key))
                mCarried[key] = CarriedRow {type->value.GetString(), value->value.GetString()};
            if (settings->isPolicyKey(key))
                continue;
            settings->setValue(key, parsed);
        }
        loadOverrideKeys(payload);
        settings->clearUnsavedChanges();
    }

    CommitResult Store::rollback(sqlite3_int64 targetRevId,
                                 ProfileHistory::Effects* effects)
    {
        CommitResult result;
        if (!mHasBundle) {
            result.error = "the profile settings bundle is not loaded";
            return result;
        }
        if (Settings::getInstance()->hasUnsavedChanges()) {
            result.error = "the settings have unsaved changes; flush them before a rollback";
            return result;
        }
        const std::optional<RevisionRecord> target {mRevisions.getRevision(targetRevId)};
        if (!target || target->scope != RevisionScopeType::uiSettings ||
            !target->scopeKey.empty()) {
            result.error = "the revision does not belong to this profile's ui_settings";
            return result;
        }
        const std::optional<RevisionRecord> head {
            mRevisions.getActiveHead(RevisionScopeType::uiSettings, "")};
        if (head && head->payloadSha256 == target->payloadSha256) {
            result.status = CommitStatus::noOp;
            result.revId = head->revId;
            return result;
        }
        const std::string before {buildPayload()};
        const std::string summary {
            RevisionSummary::rollback("UI settings", target->createdAt)};
        result = mRevisions.rollbackScope(RevisionScopeType::uiSettings, "", targetRevId, summary,
                                          [](sqlite3* db, const std::string& json,
                                             std::string& reason) {
                                              return materialize(db, json, reason);
                                          });
        if (result.status != CommitStatus::committed)
            return result;
        reapplyPayload(mBundle, target->payloadJson);
        if (effects != nullptr)
            *effects = ProfileHistory::effectsFor(
                ProfileHistory::changedUiSettings(before, target->payloadJson));
        return result;
    }

    CommitResult Store::resetToSeed(ProfileHistory::Effects* effects)
    {
        CommitResult result;
        if (!mHasBundle) {
            result.error = "the profile settings bundle is not loaded";
            return result;
        }
        if (Settings::getInstance()->hasUnsavedChanges()) {
            result.error = "the settings have unsaved changes; flush them before a reset";
            return result;
        }
        // The pre-call state, so a failed commit leaves the in-memory settings untouched.
        const std::string before {buildPayload()};
        Settings* settings {Settings::getInstance()};
        settings->resetPersistableToDefaults();
        mCarried.clear();
        mOverrideKeys.clear();
        std::string error;
        if (!applyPolicy(mBundle, error)) {
            result.error = error;
            return result;
        }
        if (!applySeed(mBundle, error)) {
            result.error = error;
            return result;
        }
        // The seed is the baseline; the committed payload contains only the
        // remaining explicit overrides (normally none).
        const std::string payload {buildPayload()};
        result = mRevisions.commitScope(RevisionScopeType::uiSettings, "", RevisionSource::seed,
                                        RevisionSummary::resetToSeed(), payload,
                                        [](sqlite3* db, const std::string& json,
                                           std::string& reason) {
                                            return materialize(db, json, reason);
                                        });
        if (result.status == CommitStatus::failure) {
            // The database kept the previous head; memory must match it, not the failed seed.
            reapplyPayload(mBundle, before);
            return result;
        }
        // Restore memory from the payload whether the commit was appended or a no-op.
        reapplyPayload(mBundle, payload);
        if (effects != nullptr)
            *effects = ProfileHistory::effectsFor(
                ProfileHistory::changedUiSettings(before, payload));
        return result;
    }

    bool Store::readHead(bool& hasHead, std::string& error) const
    {
        hasHead = false;

        sqlite3* db {mDatabase.handle()};
        if (db == nullptr)
            return fail(error, "the profile database is not open");

        sqlite3_stmt* statement {nullptr};
        if (!prepare(db,
                     "SELECT active_rev_id FROM scope_heads WHERE scope_type = 'ui_settings' "
                     "AND scope_key = ''",
                     &statement, error))
            return false;

        const int status {sqlite3_step(statement)};
        if (status == SQLITE_ROW)
            hasHead = sqlite3_column_type(statement, 0) != SQLITE_NULL;
        else if (status != SQLITE_DONE) {
            const std::string reason {sqlite3_errmsg(db)};
            sqlite3_finalize(statement);
            return fail(error, reason);
        }

        sqlite3_finalize(statement);
        return true;
    }

    bool Store::readRows(std::vector<Row>& rows, std::string& error) const
    {
        rows.clear();

        sqlite3* db {mDatabase.handle()};
        if (db == nullptr)
            return fail(error, "the profile database is not open");

        sqlite3_stmt* statement {nullptr};
        if (!prepare(db, "SELECT key, value_type, value_text FROM ui_settings ORDER BY key",
                     &statement, error))
            return false;

        int status {SQLITE_ROW};
        while ((status = sqlite3_step(statement)) == SQLITE_ROW) {
            Row row;
            row.key = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
            row.type = reinterpret_cast<const char*>(sqlite3_column_text(statement, 1));
            row.value = reinterpret_cast<const char*>(sqlite3_column_text(statement, 2));
            rows.push_back(std::move(row));
        }

        if (status != SQLITE_DONE) {
            const std::string reason {sqlite3_errmsg(db)};
            sqlite3_finalize(statement);
            return fail(error, reason);
        }

        sqlite3_finalize(statement);
        return true;
    }

    bool Store::applyRows(const std::vector<Row>& rows, std::string& error)
    {
        Settings* settings {Settings::getInstance()};

        for (const Row& row : rows) {
            Settings::Type registeredType;
            if (!settings->settingType(row.key, registeredType)) {
                // A key this release does not know is carried verbatim into later payloads.
                Settings::Type carriedType;
                if (typeFromName(row.type, carriedType))
                    mCarried[row.key] = CarriedRow {row.type, row.value};
                else
                    LOG(LogWarning) << "Profile mode: dropping an unknown settings row \"" << row.key
                                    << "\" with an invalid type \"" << row.type << "\"";
                continue;
            }

            // Policy keys are applied from the bundle, never from the database; command-line keys
            // keep their in-memory value. Both are dropped from the next payload.
            if (settings->isEphemeral(row.key))
                continue;

            Settings::Type rowType;
            if (!typeFromName(row.type, rowType) || rowType != registeredType) {
                LOG(LogWarning) << "Profile mode: dropping the settings row \"" << row.key
                                << "\", its stored type \"" << row.type << "\" does not match "
                                << typeName(registeredType);
                continue;
            }

            Settings::Value value;
            std::string parseError;
            if (!parseValueText(registeredType, row.value, value, parseError)) {
                LOG(LogWarning) << "Profile mode: dropping the settings row \"" << row.key
                                << "\", " << parseError;
                continue;
            }

            if (isAdminPolicy(row.key))
                mCarried[row.key] = CarriedRow {row.type, row.value};
            if (settings->isPolicyKey(row.key))
                continue;
            if (!settings->setValue(row.key, value)) {
                LOG(LogWarning) << "Profile mode: dropping the settings row \"" << row.key
                                << "\", the value could not be applied";
            }
        }

        error.clear();
        return true;
    }

    bool Store::applySeed(const Bundle& bundle, std::string& error)
    {
        Settings* settings {Settings::getInstance()};

        for (const BundleEntry& entry : bundle.seed) {
            // A command-line key keeps its in-memory value on every path, including the seed.
            if (settings->isEphemeral(entry.name) || settings->isPolicyKey(entry.name))
                continue;

            Settings::Type registeredType;
            Settings::Type bundleType;
            Settings::Value value;
            std::string parseError;
            if (!typeFromName(entry.type, bundleType) ||
                !settings->settingType(entry.name, registeredType) ||
                registeredType != bundleType ||
                !parseValueText(bundleType, entry.value, value, parseError)) {
                return fail(error,
                            "the settings seed entry \"" + entry.name + "\" cannot be applied");
            }

            if (!settings->setValue(entry.name, value))
                return fail(error,
                            "the settings seed entry \"" + entry.name + "\" cannot be applied");
        }

        error.clear();
        return true;
    }

    bool Store::applyPolicy(const Bundle& bundle, std::string& error)
    {
        Settings* settings {Settings::getInstance()};
        std::set<std::string> names;

        for (const auto* entries : {&bundle.adminPolicy, &bundle.policy}) {
            for (const BundleEntry& entry : *entries) {
                names.insert(entry.name);
                // Ephemeral CLI values stay in memory and neither layer is persisted.
                if (settings->isEphemeral(entry.name))
                    continue;

                Settings::Type bundleType;
                Settings::Value value;
                std::string parseError;
                if (!typeFromName(entry.type, bundleType) ||
                    !parseValueText(bundleType, entry.value, value, parseError) ||
                    !settings->setValue(entry.name, value)) {
                    return fail(error, "the settings policy entry \"" + entry.name +
                                           "\" cannot be applied");
                }
            }
        }
        settings->setPolicyKeys(std::move(names));

        error.clear();
        return true;
    }

    bool Store::isInherited(const std::string& key) const
    {
        return mOverrideKeys.find(key) == mOverrideKeys.end();
    }

    bool Store::isAdminPolicy(const std::string& key) const
    {
        const auto matches = [&key](const BundleEntry& entry) { return entry.name == key; };
        return std::any_of(mBundle.adminPolicy.begin(), mBundle.adminPolicy.end(), matches) &&
               !std::any_of(mBundle.policy.begin(), mBundle.policy.end(), matches);
    }

    bool Store::refreshSeed(const std::string& profileId, std::set<std::string>& changed,
                            std::string& error)
    {
        changed.clear();
        Bundle next;
        if (!loadFromEnvironment(profileId, next, error)) {
            mError = error;
            return false;
        }
        Settings* settings {Settings::getInstance()};
        auto seedMap = [settings](const Bundle& bundle) {
            std::map<std::string, Settings::Value> values;
            for (const BundleEntry& entry : bundle.seed) {
                Settings::Type registeredType;
                Settings::Type bundleType;
                Settings::Value value;
                std::string parseError;
                if (!typeFromName(entry.type, bundleType) ||
                    !settings->settingType(entry.name, registeredType) ||
                    registeredType != bundleType ||
                    !parseValueText(bundleType, entry.value, value, parseError))
                    continue;
                values.emplace(entry.name, value);
            }
            return values;
        };
        const std::map<std::string, Settings::Value> before {seedMap(mBundle)};
        const std::map<std::string, Settings::Value> after {seedMap(next)};
        std::set<std::string> keys;
        for (const auto* entries : {&before, &after}) {
            for (const auto& entry : *entries)
                keys.insert(entry.first);
        }
        for (const auto* entries : {&mBundle.adminPolicy, &next.adminPolicy}) {
            for (const BundleEntry& entry : *entries)
                keys.insert(entry.name);
        }
        for (const std::string& key : keys) {
            const auto matches = [&key](const BundleEntry& entry) { return entry.name == key; };
            if (std::any_of(next.policy.begin(), next.policy.end(), matches) ||
                settings->isEphemeral(key) ||
                Settings::isSkippedKey(key) || key == "ApplicationRelease")
                continue;
            const bool wasEnforced {isAdminPolicy(key)};
            const auto enforcement {std::find_if(next.adminPolicy.begin(), next.adminPolicy.end(),
                                                 matches)};
            Settings::Value current;
            Settings::Value compiled;
            if (!settings->currentValue(key, current) || !settings->defaultValue(key, compiled))
                continue;
            const auto oldSeed {before.find(key)};
            const auto newSeed {after.find(key)};
            const Settings::Value& oldDefault {oldSeed == before.end() ? compiled : oldSeed->second};
            Settings::Value effective {newSeed == after.end() ? compiled : newSeed->second};
            if (enforcement != next.adminPolicy.end()) {
                if (!wasEnforced && (!isInherited(key) || !sameValue(current, oldDefault))) {
                    mCarried[key] = CarriedRow {typeName(current.type), formatValueText(current)};
                    mOverrideKeys.insert(key);
                }
                if (!parseValueText(current.type, enforcement->value, effective, error))
                    return false;
                if (!wasEnforced || !sameValue(current, effective))
                    changed.insert(key);
                continue; // applyPolicy writes the new value after the profile/default layer.
            }
            if (wasEnforced) {
                const auto saved {mCarried.find(key)};
                if (saved != mCarried.end()) {
                    if (!parseValueText(current.type, saved->second.value, effective, error))
                        return false;
                    mCarried.erase(saved);
                }
            }
            else if (!isInherited(key) || !sameValue(current, oldDefault)) {
                continue;
            }
            if (wasEnforced || !sameValue(current, effective)) {
                settings->setValue(key, effective);
                changed.insert(key);
            }
        }
        if (!applyPolicy(next, error))
            return false;
        mBundle = next;
        error.clear();
        return true;
    }

    bool Store::seedValue(const std::string& key, Settings::Value& value) const
    {
        for (const BundleEntry& entry : mBundle.seed) {
            if (entry.name != key)
                continue;
            Settings::Type bundleType;
            std::string error;
            if (!typeFromName(entry.type, bundleType))
                return false;
            return parseValueText(bundleType, entry.value, value, error);
        }
        return false;
    }

    bool Store::deviceDefault(const std::string& key, DeviceDefault& value) const
    {
        value = DeviceDefault {};
        if (isAdminPolicy(key)) {
            const auto matches = [&key](const BundleEntry& entry) { return entry.name == key; };
            const auto entry {
                std::find_if(mBundle.adminPolicy.begin(), mBundle.adminPolicy.end(), matches)};
            if (entry == mBundle.adminPolicy.end())
                return false;
            Settings::Type bundleType;
            std::string error;
            if (!typeFromName(entry->type, bundleType) ||
                !parseValueText(bundleType, entry->value, value.value, error))
                return false;
            value.enforced = true;
            return true;
        }
        if (Settings::getInstance()->isPolicyKey(key))
            return false;
        if (!seedValue(key, value.value))
            return false;
        value.enforced = false;
        return true;
    }

    void Store::loadOverrideKeys(const std::string& payload)
    {
        mOverrideKeys.clear();
        Settings* settings {Settings::getInstance()};
        rapidjson::Document document;
        document.Parse(payload.c_str(), payload.size());
        if (!document.IsObject())
            return;
        for (rapidjson::Value::ConstMemberIterator member {document.MemberBegin()};
             member != document.MemberEnd(); ++member) {
            if (!member->name.IsString())
                continue;
            const std::string key {member->name.GetString()};
            Settings::Type type;
            if (!settings->settingType(key, type) ||
                (settings->isPolicyKey(key) && !isAdminPolicy(key)) ||
                settings->isEphemeral(key) || Settings::isSkippedKey(key) ||
                key == "ApplicationRelease")
                continue;
            mOverrideKeys.insert(key);
        }
    }

    void Store::inheritKey(const std::string& key)
    {
        Settings* settings {Settings::getInstance()};
        Settings::Type type;
        if (!settings->settingType(key, type) || settings->isPolicyKey(key))
            return;
        Settings::Value baseline;
        bool haveBaseline {false};
        for (const BundleEntry& entry : mBundle.seed) {
            if (entry.name != key)
                continue;
            Settings::Type bundleType;
            std::string error;
            haveBaseline = typeFromName(entry.type, bundleType) && bundleType == type &&
                           parseValueText(type, entry.value, baseline, error);
            break;
        }
        if (!haveBaseline && !settings->defaultValue(key, baseline))
            return;
        settings->setValue(key, baseline);
        mOverrideKeys.erase(key);
        settings->saveFile();
    }

    bool Store::commitSeed(const std::string& payload, std::string& error)
    {
        const CommitResult result {
            mRevisions.commitScope(RevisionScopeType::uiSettings, "", RevisionSource::seed,
                                   "Initial profile seed", payload,
                                   [](sqlite3* db, const std::string& json, std::string& reason) {
                                       return materialize(db, json, reason);
                                   })};

        if (result.status == CommitStatus::failure)
            return fail(error, result.error);

        error.clear();
        return true;
    }

    bool Store::materialize(sqlite3* db, const std::string& payloadJson, std::string& error)
    {
        rapidjson::Document document;
        document.Parse(payloadJson.c_str(), payloadJson.size());
        if (document.HasParseError() || !document.IsObject())
            return fail(error, "the settings payload is not a JSON object");

        if (sqlite3_exec(db, "DELETE FROM ui_settings", nullptr, nullptr, nullptr) != SQLITE_OK)
            return fail(error, sqlite3_errmsg(db));

        sqlite3_stmt* statement {nullptr};
        if (!prepare(db,
                     "INSERT INTO ui_settings (key, value_type, value_text) VALUES (?, ?, ?)",
                     &statement, error))
            return false;

        for (rapidjson::Value::ConstMemberIterator member {document.MemberBegin()};
             member != document.MemberEnd(); ++member) {
            if (!member->value.IsObject())
                return fail(error, "a settings payload member is not an object");

            const rapidjson::Value::ConstMemberIterator type {
                member->value.FindMember("type")};
            const rapidjson::Value::ConstMemberIterator value {
                member->value.FindMember("value")};
            Settings::Type parsedType;
            if (type == member->value.MemberEnd() || !type->value.IsString() ||
                value == member->value.MemberEnd() || !value->value.IsString() ||
                !typeFromName(type->value.GetString(), parsedType)) {
                sqlite3_finalize(statement);
                return fail(error, "a settings payload member is malformed");
            }

            sqlite3_reset(statement);
            sqlite3_clear_bindings(statement);
            sqlite3_bind_text(statement, 1, member->name.GetString(),
                              static_cast<int>(member->name.GetStringLength()), SQLITE_TRANSIENT);
            sqlite3_bind_text(statement, 2, type->value.GetString(),
                              static_cast<int>(type->value.GetStringLength()), SQLITE_TRANSIENT);
            sqlite3_bind_text(statement, 3, value->value.GetString(),
                              static_cast<int>(value->value.GetStringLength()), SQLITE_TRANSIENT);

            if (sqlite3_step(statement) != SQLITE_DONE) {
                const std::string reason {sqlite3_errmsg(db)};
                sqlite3_finalize(statement);
                return fail(error, reason);
            }
        }

        sqlite3_finalize(statement);
        error.clear();
        return true;
    }
} // namespace ProfileSettings
