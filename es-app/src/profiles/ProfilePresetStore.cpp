//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfilePresetStore.cpp
//

#include "profiles/ProfilePresetStore.h"

#include "profiles/LaunchPresetMarker.h"
#include "profiles/ProfileSqlite.h"

#include <utility>

namespace
{
    bool validatePreset(const ProfilePresets::UserPreset& preset, std::string& error)
    {
        if (preset.uuid.empty() || preset.name.empty() || preset.system.empty() ||
            preset.launcherLabel.empty()) {
            error = "a user preset needs a uuid, name, system and launcher label";
            return false;
        }
        return true;
    }

    bool validateUuid(const std::string& uuid, std::string& error)
    {
        if (uuid.empty()) {
            error = "a user preset needs a uuid";
            return false;
        }
        return true;
    }

    bool validateSystem(const std::string& system, std::string& error)
    {
        if (system.empty()) {
            error = "a system default needs a system";
            return false;
        }
        return true;
    }

    bool validateGameKey(const std::string& system, const std::string& gameKey, std::string& error)
    {
        if (system.empty() || gameKey.empty()) {
            error = "a game key needs a system and a game key";
            return false;
        }
        return true;
    }

    bool validateAdHocConfiguration(const ProfilePresets::AdHocConfiguration& configuration,
                                    std::string& error)
    {
        if (!validateGameKey(configuration.system, configuration.gameKey, error))
            return false;
        if (configuration.sourcePresetUuid.empty()) {
            error = "an ad-hoc configuration needs a source preset uuid";
            return false;
        }
        return true;
    }
} // namespace

namespace ProfilePresets
{
    Store::Store(ProfileDatabase& database)
        : mDatabase {database}
    {
    }

    bool Store::ensureDatabase(bool mutating, std::string& error) const
    {
        if (!mDatabase.isResolved() || mDatabase.handle() == nullptr) {
            error =
                mDatabase.error().empty() ? "the profile database is not open" : mDatabase.error();
            return false;
        }
        const int version {mDatabase.schemaVersion()};
        const bool hasLaunchPresetSchema {version >= kMinimumSchemaVersion};
        const bool readOnly {mDatabase.mode() == ProfileDatabase::OpenMode::readOnly};
        if (!hasLaunchPresetSchema) {
            if (mutating && readOnly) {
                error = "cannot modify launch presets on the read-only profile database: schema "
                        "version " +
                        std::to_string(version) +
                        " has no launch-preset tables (requires schema version " +
                        std::to_string(kMinimumSchemaVersion) + ")";
            }
            else {
                error = "the profile database schema version " + std::to_string(version) +
                        " has no launch-preset tables (requires schema version " +
                        std::to_string(kMinimumSchemaVersion) + ")";
            }
            return false;
        }
        if (mutating && readOnly) {
            error = "cannot modify launch presets on a read-only profile database";
            return false;
        }
        return true;
    }

    bool Store::createUserPreset(const UserPreset& preset, std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validatePreset(preset, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(
                mDatabase.handle(),
                "INSERT INTO user_presets (uuid, name, system, launcher_label, option_set_json) "
                "VALUES (?, ?, ?, ?, ?)",
                error))
            return false;
        return statement.bindText(1, preset.uuid, error) &&
               statement.bindText(2, preset.name, error) &&
               statement.bindText(3, preset.system, error) &&
               statement.bindText(4, preset.launcherLabel, error) &&
               statement.bindText(5, preset.optionSetJson, error) && statement.execute(error);
    }

    bool Store::updateUserPreset(const UserPreset& preset, std::string& error)
    {
        return updateUserPresetWithExpected(preset, nullptr, error);
    }

    bool Store::updateUserPreset(const UserPreset& preset,
                                 const UserPreset& expected,
                                 std::string& error)
    {
        return updateUserPresetWithExpected(preset, &expected, error);
    }

    bool Store::updateUserPresetWithExpected(const UserPreset& preset,
                                             const UserPreset* expected,
                                             std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validatePreset(preset, error))
            return false;
        ProfileSqlite::Transaction transaction {mDatabase.handle()};
        if (!transaction.begin(error))
            return false;
        {
            ProfileSqlite::Statement existing;
            if (!existing.prepare(mDatabase.handle(),
                                  "SELECT uuid, name, system, launcher_label, option_set_json "
                                  "FROM user_presets WHERE uuid = ?",
                                  error)) {
                transaction.rollback();
                return false;
            }
            if (!existing.bindText(1, preset.uuid, error)) {
                transaction.rollback();
                return false;
            }
            const int status {existing.step(error)};
            if (status != SQLITE_ROW) {
                if (status == SQLITE_DONE)
                    error = "the user preset \"" + preset.uuid + "\" does not exist";
                transaction.rollback();
                return false;
            }
            const ProfilePresets::UserPreset current {
                existing.columnText(0), existing.columnText(1), existing.columnText(2),
                existing.columnText(3), existing.columnText(4)};
            if (current.system != preset.system) {
                error = "cannot change the system of the user preset \"" + preset.uuid + "\"";
                transaction.rollback();
                return false;
            }
            if (expected != nullptr &&
                (current.uuid != expected->uuid || current.name != expected->name ||
                 current.system != expected->system ||
                 current.launcherLabel != expected->launcherLabel ||
                 current.optionSetJson != expected->optionSetJson)) {
                error = "the user preset \"" + preset.uuid + "\" changed during the update";
                transaction.rollback();
                return false;
            }
        }
        {
            ProfileSqlite::Statement update;
            if (!update.prepare(mDatabase.handle(),
                                "UPDATE user_presets SET name = ?, launcher_label = ?, "
                                "option_set_json = ? WHERE uuid = ?",
                                error)) {
                transaction.rollback();
                return false;
            }
            if (!update.bindText(1, preset.name, error) ||
                !update.bindText(2, preset.launcherLabel, error) ||
                !update.bindText(3, preset.optionSetJson, error) ||
                !update.bindText(4, preset.uuid, error) || !update.execute(error)) {
                transaction.rollback();
                return false;
            }
        }
        return transaction.commit(error);
    }

    bool Store::deleteUserPreset(const std::string& uuid, std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validateUuid(uuid, error))
            return false;
        ProfileSqlite::Transaction transaction {mDatabase.handle()};
        if (!transaction.begin(error))
            return false;
        const auto runDelete = [this, &uuid, &error,
                                &transaction](const char* sql, const bool requireChange) -> bool {
            ProfileSqlite::Statement statement;
            if (!statement.prepare(mDatabase.handle(), sql, error)) {
                transaction.rollback();
                return false;
            }
            if (!statement.bindText(1, uuid, error)) {
                transaction.rollback();
                return false;
            }
            if (!statement.execute(error)) {
                transaction.rollback();
                return false;
            }
            if (requireChange && statement.changes() == 0) {
                error = "the user preset \"" + uuid + "\" does not exist";
                transaction.rollback();
                return false;
            }
            return true;
        };
        if (!runDelete("DELETE FROM user_game_defaults WHERE ad_hoc = 1 AND EXISTS ("
                       "SELECT 1 FROM ad_hoc_configs WHERE ad_hoc_configs.system = "
                       "user_game_defaults.system AND ad_hoc_configs.game_key = "
                       "user_game_defaults.game_key AND ad_hoc_configs.source_preset_uuid = ?)",
                       false))
            return false;
        if (!runDelete("DELETE FROM user_game_defaults WHERE preset_uuid = ?", false))
            return false;
        if (!runDelete("DELETE FROM user_system_defaults WHERE preset_uuid = ?", false))
            return false;
        if (!runDelete("DELETE FROM ad_hoc_configs WHERE source_preset_uuid = ?", false))
            return false;
        if (!runDelete("DELETE FROM user_presets WHERE uuid = ?", true))
            return false;
        if (!transaction.commit(error))
            return false;
        LaunchPresets::syncAdHocMarkersWithStore(*this);
        return true;
    }

    bool Store::getUserPreset(const std::string& uuid,
                              UserPreset& preset,
                              bool& found,
                              std::string& error) const
    {
        error.clear();
        found = false;
        if (!ensureDatabase(false, error))
            return false;
        if (!validateUuid(uuid, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(mDatabase.handle(),
                               "SELECT uuid, name, system, launcher_label, option_set_json FROM "
                               "user_presets WHERE uuid = ?",
                               error))
            return false;
        if (!statement.bindText(1, uuid, error))
            return false;
        const int status {statement.step(error)};
        if (status == SQLITE_ROW) {
            preset.uuid = statement.columnText(0);
            preset.name = statement.columnText(1);
            preset.system = statement.columnText(2);
            preset.launcherLabel = statement.columnText(3);
            preset.optionSetJson = statement.columnText(4);
            found = true;
            return true;
        }
        return status == SQLITE_DONE;
    }

    bool Store::listUserPresets(const std::string& system,
                                std::vector<UserPreset>& presets,
                                std::string& error) const
    {
        error.clear();
        presets.clear();
        if (!ensureDatabase(false, error))
            return false;
        if (system.empty()) {
            error = "a user preset needs a system";
            return false;
        }
        ProfileSqlite::Statement statement;
        if (!statement.prepare(mDatabase.handle(),
                               "SELECT uuid, name, system, launcher_label, option_set_json FROM "
                               "user_presets WHERE system = ? ORDER BY name, uuid",
                               error))
            return false;
        if (!statement.bindText(1, system, error))
            return false;
        int status {statement.step(error)};
        while (status == SQLITE_ROW) {
            UserPreset preset;
            preset.uuid = statement.columnText(0);
            preset.name = statement.columnText(1);
            preset.system = statement.columnText(2);
            preset.launcherLabel = statement.columnText(3);
            preset.optionSetJson = statement.columnText(4);
            presets.push_back(std::move(preset));
            status = statement.step(error);
        }
        return status == SQLITE_DONE;
    }

    bool Store::setUserGameDefault(const std::string& system,
                                   const std::string& gameKey,
                                   const UserGameDefault& value,
                                   std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        const bool adHoc {value.kind == UserGameDefaultKind::adHoc};
        if (!adHoc && value.presetUuid.empty()) {
            error = "a preset game default needs a preset uuid";
            return false;
        }
        ProfileSqlite::Transaction transaction {mDatabase.handle()};
        if (!transaction.begin(error))
            return false;
        if (adHoc) {
            ProfileSqlite::Statement check;
            if (!check.prepare(mDatabase.handle(),
                               "SELECT 1 FROM ad_hoc_configs WHERE system = ? AND game_key = ?",
                               error)) {
                transaction.rollback();
                return false;
            }
            if (!check.bindText(1, system, error) || !check.bindText(2, gameKey, error)) {
                transaction.rollback();
                return false;
            }
            const int status {check.step(error)};
            if (status != SQLITE_ROW) {
                if (status == SQLITE_DONE) {
                    error = "no ad-hoc configuration exists for \"" + system + "/" + gameKey + "\"";
                }
                transaction.rollback();
                return false;
            }
        }
        ProfileSqlite::Statement statement;
        if (!statement.prepare(
                mDatabase.handle(),
                "INSERT INTO user_game_defaults (system, game_key, preset_uuid, ad_hoc) "
                "VALUES (?, ?, ?, ?) ON CONFLICT(system, game_key) DO UPDATE SET "
                "preset_uuid = excluded.preset_uuid, ad_hoc = excluded.ad_hoc",
                error)) {
            transaction.rollback();
            return false;
        }
        if (!statement.bindText(1, system, error) || !statement.bindText(2, gameKey, error) ||
            !statement.bindNullableText(3, !adHoc, value.presetUuid, error) ||
            !statement.bindInt(4, adHoc ? 1 : 0, error) || !statement.execute(error)) {
            transaction.rollback();
            return false;
        }
        if (!transaction.commit(error))
            return false;
        LaunchPresets::clearAdHocMarker(this, system, gameKey);
        return true;
    }

    bool Store::getUserGameDefault(const std::string& system,
                                   const std::string& gameKey,
                                   UserGameDefault& value,
                                   bool& found,
                                   std::string& error) const
    {
        error.clear();
        found = false;
        if (!ensureDatabase(false, error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(mDatabase.handle(),
                               "SELECT preset_uuid, ad_hoc FROM user_game_defaults WHERE "
                               "system = ? AND game_key = ?",
                               error))
            return false;
        if (!statement.bindText(1, system, error) || !statement.bindText(2, gameKey, error))
            return false;
        const int status {statement.step(error)};
        if (status == SQLITE_ROW) {
            const bool adHoc {statement.columnInt(1) != 0};
            value.kind = adHoc ? UserGameDefaultKind::adHoc : UserGameDefaultKind::preset;
            value.presetUuid = adHoc ? std::string() : statement.columnText(0);
            found = true;
            return true;
        }
        return status == SQLITE_DONE;
    }

    bool Store::clearUserGameDefault(const std::string& system,
                                     const std::string& gameKey,
                                     std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(mDatabase.handle(),
                               "DELETE FROM user_game_defaults WHERE system = ? AND game_key = ?",
                               error))
            return false;
        if (!statement.bindText(1, system, error) || !statement.bindText(2, gameKey, error) ||
            !statement.execute(error))
            return false;
        LaunchPresets::clearAdHocMarker(this, system, gameKey);
        return true;
    }

    bool Store::setUserSystemDefault(const std::string& system,
                                     const std::string& presetUuid,
                                     std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (system.empty() || presetUuid.empty()) {
            error = "a system default needs a system and a preset uuid";
            return false;
        }
        ProfileSqlite::Statement statement;
        if (!statement.prepare(
                mDatabase.handle(),
                "INSERT INTO user_system_defaults (system, preset_uuid) VALUES (?, ?) "
                "ON CONFLICT(system) DO UPDATE SET preset_uuid = excluded.preset_uuid",
                error))
            return false;
        return statement.bindText(1, system, error) && statement.bindText(2, presetUuid, error) &&
               statement.execute(error);
    }

    bool Store::getUserSystemDefault(const std::string& system,
                                     std::string& presetUuid,
                                     bool& found,
                                     std::string& error) const
    {
        error.clear();
        found = false;
        if (!ensureDatabase(false, error))
            return false;
        if (!validateSystem(system, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(mDatabase.handle(),
                               "SELECT preset_uuid FROM user_system_defaults WHERE system = ?",
                               error))
            return false;
        if (!statement.bindText(1, system, error))
            return false;
        const int status {statement.step(error)};
        if (status == SQLITE_ROW) {
            presetUuid = statement.columnText(0);
            found = true;
            return true;
        }
        return status == SQLITE_DONE;
    }

    bool Store::clearUserSystemDefault(const std::string& system, std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validateSystem(system, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(mDatabase.handle(),
                               "DELETE FROM user_system_defaults WHERE system = ?", error))
            return false;
        return statement.bindText(1, system, error) && statement.execute(error);
    }

    bool Store::setAdHocConfiguration(const AdHocConfiguration& configuration, std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validateAdHocConfiguration(configuration, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(
                mDatabase.handle(),
                "INSERT INTO ad_hoc_configs (system, game_key, option_set_json, "
                "source_preset_uuid) VALUES (?, ?, ?, ?) ON CONFLICT(system, game_key) DO "
                "UPDATE SET option_set_json = excluded.option_set_json, "
                "source_preset_uuid = excluded.source_preset_uuid",
                error))
            return false;
        if (!statement.bindText(1, configuration.system, error) ||
            !statement.bindText(2, configuration.gameKey, error) ||
            !statement.bindText(3, configuration.optionSetJson, error) ||
            !statement.bindText(4, configuration.sourcePresetUuid, error) ||
            !statement.execute(error))
            return false;
        LaunchPresets::clearAdHocMarker(this, configuration.system, configuration.gameKey);
        return true;
    }

    bool Store::setAdHocConfigurationWithGameDefault(const AdHocConfiguration& configuration,
                                                     std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validateAdHocConfiguration(configuration, error))
            return false;
        ProfileSqlite::Transaction transaction {mDatabase.handle()};
        if (!transaction.begin(error))
            return false;
        {
            ProfileSqlite::Statement statement;
            if (!statement.prepare(
                    mDatabase.handle(),
                    "INSERT INTO ad_hoc_configs (system, game_key, option_set_json, "
                    "source_preset_uuid) VALUES (?, ?, ?, ?) ON CONFLICT(system, game_key) DO "
                    "UPDATE SET option_set_json = excluded.option_set_json, "
                    "source_preset_uuid = excluded.source_preset_uuid",
                    error)) {
                transaction.rollback();
                return false;
            }
            if (!statement.bindText(1, configuration.system, error) ||
                !statement.bindText(2, configuration.gameKey, error) ||
                !statement.bindText(3, configuration.optionSetJson, error) ||
                !statement.bindText(4, configuration.sourcePresetUuid, error) ||
                !statement.execute(error)) {
                transaction.rollback();
                return false;
            }
        }
        {
            ProfileSqlite::Statement statement;
            if (!statement.prepare(
                    mDatabase.handle(),
                    "INSERT INTO user_game_defaults (system, game_key, preset_uuid, ad_hoc) "
                    "VALUES (?, ?, NULL, 1) ON CONFLICT(system, game_key) DO UPDATE SET "
                    "preset_uuid = NULL, ad_hoc = 1",
                    error)) {
                transaction.rollback();
                return false;
            }
            if (!statement.bindText(1, configuration.system, error) ||
                !statement.bindText(2, configuration.gameKey, error) || !statement.execute(error)) {
                transaction.rollback();
                return false;
            }
        }
        if (!transaction.commit(error))
            return false;
        LaunchPresets::clearAdHocMarker(this, configuration.system, configuration.gameKey);
        return true;
    }

    bool Store::getAdHocConfiguration(const std::string& system,
                                      const std::string& gameKey,
                                      AdHocConfiguration& configuration,
                                      bool& found,
                                      std::string& error) const
    {
        error.clear();
        found = false;
        if (!ensureDatabase(false, error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(
                mDatabase.handle(),
                "SELECT option_set_json, source_preset_uuid FROM ad_hoc_configs WHERE "
                "system = ? AND game_key = ?",
                error))
            return false;
        if (!statement.bindText(1, system, error) || !statement.bindText(2, gameKey, error))
            return false;
        const int status {statement.step(error)};
        if (status == SQLITE_ROW) {
            configuration.system = system;
            configuration.gameKey = gameKey;
            configuration.optionSetJson = statement.columnText(0);
            configuration.sourcePresetUuid = statement.columnText(1);
            found = true;
            return true;
        }
        return status == SQLITE_DONE;
    }

    bool Store::clearAdHocConfiguration(const std::string& system,
                                        const std::string& gameKey,
                                        std::string& error)
    {
        error.clear();
        if (!ensureDatabase(true, error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        ProfileSqlite::Transaction transaction {mDatabase.handle()};
        if (!transaction.begin(error))
            return false;
        {
            ProfileSqlite::Statement statement;
            if (!statement.prepare(
                    mDatabase.handle(),
                    "DELETE FROM user_game_defaults WHERE system = ? AND game_key = ? AND "
                    "ad_hoc = 1",
                    error)) {
                transaction.rollback();
                return false;
            }
            if (!statement.bindText(1, system, error) || !statement.bindText(2, gameKey, error) ||
                !statement.execute(error)) {
                transaction.rollback();
                return false;
            }
        }
        {
            ProfileSqlite::Statement statement;
            if (!statement.prepare(mDatabase.handle(),
                                   "DELETE FROM ad_hoc_configs WHERE system = ? AND game_key = ?",
                                   error)) {
                transaction.rollback();
                return false;
            }
            if (!statement.bindText(1, system, error) || !statement.bindText(2, gameKey, error) ||
                !statement.execute(error)) {
                transaction.rollback();
                return false;
            }
        }
        if (!transaction.commit(error))
            return false;
        LaunchPresets::clearAdHocMarker(this, system, gameKey);
        return true;
    }

    bool Store::listAdHocGameDefaults(std::vector<AdHocGameDefault>& defaults,
                                      std::string& error) const
    {
        error.clear();
        defaults.clear();
        if (!ensureDatabase(false, error))
            return false;
        ProfileSqlite::Statement statement;
        if (!statement.prepare(
                mDatabase.handle(),
                "SELECT d.system, d.game_key FROM user_game_defaults d "
                "JOIN ad_hoc_configs c ON c.system = d.system AND c.game_key = d.game_key "
                "WHERE d.ad_hoc = 1 ORDER BY d.system, d.game_key",
                error))
            return false;
        int status {statement.step(error)};
        while (status == SQLITE_ROW) {
            defaults.push_back({statement.columnText(0), statement.columnText(1)});
            status = statement.step(error);
        }
        return status == SQLITE_DONE;
    }
} // namespace ProfilePresets
