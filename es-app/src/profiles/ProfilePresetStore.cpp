//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfilePresetStore.cpp
//

#include "profiles/ProfilePresetStore.h"

#include <cstddef>
#include <utility>

namespace
{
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

    bool prepare(sqlite3* db, const char* sql, sqlite3_stmt** statement, std::string& error)
    {
        if (sqlite3_prepare_v2(db, sql, -1, statement, nullptr) != SQLITE_OK) {
            error = sqlite3_errmsg(db);
            return false;
        }
        return true;
    }

    bool bindText(sqlite3_stmt* statement, const int index, const std::string& value)
    {
        return sqlite3_bind_text(statement, index, value.c_str(), static_cast<int>(value.size()),
                                 SQLITE_TRANSIENT) == SQLITE_OK;
    }

    bool bindNullableText(sqlite3_stmt* statement,
                          const int index,
                          const bool present,
                          const std::string& value)
    {
        if (!present)
            return sqlite3_bind_null(statement, index) == SQLITE_OK;
        return bindText(statement, index, value);
    }

    std::string columnText(sqlite3_stmt* statement, const int column)
    {
        const unsigned char* text {sqlite3_column_text(statement, column)};
        if (text == nullptr)
            return std::string {};
        return std::string {reinterpret_cast<const char*>(text),
                            static_cast<std::size_t>(sqlite3_column_bytes(statement, column))};
    }

    bool validatePreset(const ProfilePresets::UserPreset& preset, std::string& error)
    {
        if (preset.uuid.empty() || preset.name.empty() || preset.system.empty() ||
            preset.launcherLabel.empty()) {
            error = "a user preset needs a uuid, name, system and launcher label";
            return false;
        }
        return true;
    }

    bool validateGameKey(const std::string& system,
                         const std::string& gameKey,
                         std::string& error)
    {
        if (system.empty() || gameKey.empty()) {
            error = "a game key needs a system and a game key";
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

    bool Store::ensureDatabase(std::string& error) const
    {
        if (!mDatabase.isResolved() || mDatabase.handle() == nullptr) {
            error = mDatabase.error().empty() ? "the profile database is not open"
                                              : mDatabase.error();
            return false;
        }
        return true;
    }

    bool Store::createUserPreset(const UserPreset& preset, std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (!validatePreset(preset, error))
            return false;
        const char* sql {
            "INSERT INTO user_presets (uuid, name, system, launcher_label, option_set_json) "
            "VALUES (?, ?, ?, ?, ?)"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {
            bindText(statement, 1, preset.uuid) && bindText(statement, 2, preset.name) &&
            bindText(statement, 3, preset.system) &&
            bindText(statement, 4, preset.launcherLabel) &&
            bindText(statement, 5, preset.optionSetJson)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
        return true;
    }

    bool Store::updateUserPreset(const UserPreset& preset, std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (!validatePreset(preset, error))
            return false;
        const char* sql {
            "UPDATE user_presets SET name = ?, system = ?, launcher_label = ?, "
            "option_set_json = ? WHERE uuid = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {
            bindText(statement, 1, preset.name) && bindText(statement, 2, preset.system) &&
            bindText(statement, 3, preset.launcherLabel) &&
            bindText(statement, 4, preset.optionSetJson) && bindText(statement, 5, preset.uuid)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
            sqlite3_finalize(statement);
            return false;
        }
        const bool changed {sqlite3_changes(mDatabase.handle()) > 0};
        sqlite3_finalize(statement);
        if (!changed) {
            error = "the user preset \"" + preset.uuid + "\" does not exist";
            return false;
        }
        return true;
    }

    bool Store::deleteUserPreset(const std::string& uuid, std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (uuid.empty()) {
            error = "a user preset needs a uuid";
            return false;
        }
        if (!exec(mDatabase.handle(), "BEGIN IMMEDIATE", error))
            return false;
        bool ok {true};
        {
            const char* sql {
                "DELETE FROM user_game_defaults WHERE ad_hoc = 1 AND EXISTS ("
                "SELECT 1 FROM ad_hoc_configs WHERE ad_hoc_configs.system = "
                "user_game_defaults.system AND ad_hoc_configs.game_key = "
                "user_game_defaults.game_key AND ad_hoc_configs.source_preset_uuid = ?)"};
            sqlite3_stmt* statement {nullptr};
            ok = prepare(mDatabase.handle(), sql, &statement, error);
            if (ok) {
                const bool bound {bindText(statement, 1, uuid)};
                ok = bound && sqlite3_step(statement) == SQLITE_DONE;
                if (!ok && error.empty())
                    error = sqlite3_errmsg(mDatabase.handle());
                sqlite3_finalize(statement);
            }
        }
        const auto deleteUuid = [this, &uuid, &error](const char* sql,
                                                      const bool requireChange) -> bool {
            sqlite3_stmt* statement {nullptr};
            if (!prepare(mDatabase.handle(), sql, &statement, error))
                return false;
            const bool bound {bindText(statement, 1, uuid)};
            bool ok = bound && sqlite3_step(statement) == SQLITE_DONE;
            if (!ok && error.empty())
                error = sqlite3_errmsg(mDatabase.handle());
            const bool changed {sqlite3_changes(mDatabase.handle()) > 0};
            sqlite3_finalize(statement);
            if (ok && requireChange && !changed) {
                error = "the user preset \"" + uuid + "\" does not exist";
                return false;
            }
            return ok;
        };
        if (ok)
            ok = deleteUuid("DELETE FROM user_game_defaults WHERE preset_uuid = ?", false);
        if (ok)
            ok = deleteUuid("DELETE FROM user_system_defaults WHERE preset_uuid = ?", false);
        if (ok)
            ok = deleteUuid("DELETE FROM ad_hoc_configs WHERE source_preset_uuid = ?", false);
        if (ok)
            ok = deleteUuid("DELETE FROM user_presets WHERE uuid = ?", true);
        if (!ok) {
            std::string ignored;
            exec(mDatabase.handle(), "ROLLBACK", ignored);
            return false;
        }
        return exec(mDatabase.handle(), "COMMIT", error);
    }

    bool Store::getUserPreset(const std::string& uuid,
                              UserPreset& preset,
                              bool& found,
                              std::string& error) const
    {
        found = false;
        if (!ensureDatabase(error))
            return false;
        const char* sql {
            "SELECT uuid, name, system, launcher_label, option_set_json FROM user_presets "
            "WHERE uuid = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {bindText(statement, 1, uuid)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status == SQLITE_ROW) {
            preset.uuid = columnText(statement, 0);
            preset.name = columnText(statement, 1);
            preset.system = columnText(statement, 2);
            preset.launcherLabel = columnText(statement, 3);
            preset.optionSetJson = columnText(statement, 4);
            found = true;
        }
        else if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
        }
        sqlite3_finalize(statement);
        return status == SQLITE_ROW || status == SQLITE_DONE;
    }

    bool Store::listUserPresets(const std::string& system,
                                std::vector<UserPreset>& presets,
                                std::string& error) const
    {
        presets.clear();
        if (!ensureDatabase(error))
            return false;
        const char* sql {
            "SELECT uuid, name, system, launcher_label, option_set_json FROM user_presets "
            "WHERE system = ? ORDER BY name, uuid"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        if (!bindText(statement, 1, system)) {
            error = sqlite3_errmsg(mDatabase.handle());
            sqlite3_finalize(statement);
            return false;
        }
        int status {sqlite3_step(statement)};
        while (status == SQLITE_ROW) {
            UserPreset preset;
            preset.uuid = columnText(statement, 0);
            preset.name = columnText(statement, 1);
            preset.system = columnText(statement, 2);
            preset.launcherLabel = columnText(statement, 3);
            preset.optionSetJson = columnText(statement, 4);
            presets.push_back(std::move(preset));
            status = sqlite3_step(statement);
        }
        if (status != SQLITE_DONE)
            error = sqlite3_errmsg(mDatabase.handle());
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    bool Store::setUserGameDefault(const std::string& system,
                                   const std::string& gameKey,
                                   const UserGameDefault& value,
                                   std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        const bool adHoc {value.kind == UserGameDefaultKind::AdHoc};
        if (!adHoc && value.presetUuid.empty()) {
            error = "a preset game default needs a preset uuid";
            return false;
        }
        if (adHoc) {
            const char* sql {
                "SELECT 1 FROM ad_hoc_configs WHERE system = ? AND game_key = ?"};
            sqlite3_stmt* statement {nullptr};
            if (!prepare(mDatabase.handle(), sql, &statement, error))
                return false;
            const bool bound {
                bindText(statement, 1, system) && bindText(statement, 2, gameKey)};
            const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
            if (status != SQLITE_ROW) {
                if (status != SQLITE_DONE)
                    error = sqlite3_errmsg(mDatabase.handle());
                else
                    error = "no ad-hoc configuration exists for \"" + system + "/" + gameKey +
                            "\"";
                sqlite3_finalize(statement);
                return false;
            }
            sqlite3_finalize(statement);
        }
        const char* sql {
            "INSERT INTO user_game_defaults (system, game_key, preset_uuid, ad_hoc) "
            "VALUES (?, ?, ?, ?) ON CONFLICT(system, game_key) DO UPDATE SET "
            "preset_uuid = excluded.preset_uuid, ad_hoc = excluded.ad_hoc"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {
            bindText(statement, 1, system) && bindText(statement, 2, gameKey) &&
            bindNullableText(statement, 3, !adHoc, value.presetUuid) &&
            sqlite3_bind_int(statement, 4, adHoc ? 1 : 0) == SQLITE_OK};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
        return true;
    }

    bool Store::getUserGameDefault(const std::string& system,
                                   const std::string& gameKey,
                                   UserGameDefault& value,
                                   bool& found,
                                   std::string& error) const
    {
        found = false;
        if (!ensureDatabase(error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        const char* sql {
            "SELECT preset_uuid, ad_hoc FROM user_game_defaults WHERE system = ? AND "
            "game_key = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {bindText(statement, 1, system) && bindText(statement, 2, gameKey)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status == SQLITE_ROW) {
            const bool adHoc {sqlite3_column_int(statement, 1) != 0};
            value.kind = adHoc ? UserGameDefaultKind::AdHoc : UserGameDefaultKind::Preset;
            value.presetUuid = adHoc ? std::string() : columnText(statement, 0);
            found = true;
        }
        else if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
        }
        sqlite3_finalize(statement);
        return status == SQLITE_ROW || status == SQLITE_DONE;
    }

    bool Store::clearUserGameDefault(const std::string& system,
                                     const std::string& gameKey,
                                     std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        const char* sql {"DELETE FROM user_game_defaults WHERE system = ? AND game_key = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {bindText(statement, 1, system) && bindText(statement, 2, gameKey)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE)
            error = sqlite3_errmsg(mDatabase.handle());
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    bool Store::setUserSystemDefault(const std::string& system,
                                     const std::string& presetUuid,
                                     std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (system.empty() || presetUuid.empty()) {
            error = "a system default needs a system and a preset uuid";
            return false;
        }
        const char* sql {
            "INSERT INTO user_system_defaults (system, preset_uuid) VALUES (?, ?) "
            "ON CONFLICT(system) DO UPDATE SET preset_uuid = excluded.preset_uuid"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {
            bindText(statement, 1, system) && bindText(statement, 2, presetUuid)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
        return true;
    }

    bool Store::getUserSystemDefault(const std::string& system,
                                     std::string& presetUuid,
                                     bool& found,
                                     std::string& error) const
    {
        found = false;
        if (!ensureDatabase(error))
            return false;
        const char* sql {"SELECT preset_uuid FROM user_system_defaults WHERE system = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {bindText(statement, 1, system)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status == SQLITE_ROW) {
            presetUuid = columnText(statement, 0);
            found = true;
        }
        else if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
        }
        sqlite3_finalize(statement);
        return status == SQLITE_ROW || status == SQLITE_DONE;
    }

    bool Store::clearUserSystemDefault(const std::string& system, std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        const char* sql {"DELETE FROM user_system_defaults WHERE system = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {bindText(statement, 1, system)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE)
            error = sqlite3_errmsg(mDatabase.handle());
        sqlite3_finalize(statement);
        return status == SQLITE_DONE;
    }

    bool Store::setAdHocConfiguration(const AdHocConfiguration& configuration, std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (!validateGameKey(configuration.system, configuration.gameKey, error))
            return false;
        if (configuration.sourcePresetUuid.empty()) {
            error = "an ad-hoc configuration needs a source preset uuid";
            return false;
        }
        const char* sql {
            "INSERT INTO ad_hoc_configs (system, game_key, option_set_json, source_preset_uuid) "
            "VALUES (?, ?, ?, ?) ON CONFLICT(system, game_key) DO UPDATE SET "
            "option_set_json = excluded.option_set_json, "
            "source_preset_uuid = excluded.source_preset_uuid"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {
            bindText(statement, 1, configuration.system) &&
            bindText(statement, 2, configuration.gameKey) &&
            bindText(statement, 3, configuration.optionSetJson) &&
            bindText(statement, 4, configuration.sourcePresetUuid)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
            sqlite3_finalize(statement);
            return false;
        }
        sqlite3_finalize(statement);
        return true;
    }

    bool Store::getAdHocConfiguration(const std::string& system,
                                      const std::string& gameKey,
                                      AdHocConfiguration& configuration,
                                      bool& found,
                                      std::string& error) const
    {
        found = false;
        if (!ensureDatabase(error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        const char* sql {
            "SELECT option_set_json, source_preset_uuid FROM ad_hoc_configs WHERE system = ? "
            "AND game_key = ?"};
        sqlite3_stmt* statement {nullptr};
        if (!prepare(mDatabase.handle(), sql, &statement, error))
            return false;
        const bool bound {bindText(statement, 1, system) && bindText(statement, 2, gameKey)};
        const int status {bound ? sqlite3_step(statement) : SQLITE_ERROR};
        if (status == SQLITE_ROW) {
            configuration.system = system;
            configuration.gameKey = gameKey;
            configuration.optionSetJson = columnText(statement, 0);
            configuration.sourcePresetUuid = columnText(statement, 1);
            found = true;
        }
        else if (status != SQLITE_DONE) {
            error = sqlite3_errmsg(mDatabase.handle());
        }
        sqlite3_finalize(statement);
        return status == SQLITE_ROW || status == SQLITE_DONE;
    }

    bool Store::clearAdHocConfiguration(const std::string& system,
                                        const std::string& gameKey,
                                        std::string& error)
    {
        if (!ensureDatabase(error))
            return false;
        if (!validateGameKey(system, gameKey, error))
            return false;
        if (!exec(mDatabase.handle(), "BEGIN IMMEDIATE", error))
            return false;
        bool ok {true};
        {
            const char* sql {
                "DELETE FROM user_game_defaults WHERE system = ? AND game_key = ? AND "
                "ad_hoc = 1"};
            sqlite3_stmt* statement {nullptr};
            ok = prepare(mDatabase.handle(), sql, &statement, error);
            if (ok) {
                const bool bound {
                    bindText(statement, 1, system) && bindText(statement, 2, gameKey)};
                ok = bound && sqlite3_step(statement) == SQLITE_DONE;
                if (!ok && error.empty())
                    error = sqlite3_errmsg(mDatabase.handle());
                sqlite3_finalize(statement);
            }
        }
        if (ok) {
            const char* sql {"DELETE FROM ad_hoc_configs WHERE system = ? AND game_key = ?"};
            sqlite3_stmt* statement {nullptr};
            ok = prepare(mDatabase.handle(), sql, &statement, error);
            if (ok) {
                const bool bound {
                    bindText(statement, 1, system) && bindText(statement, 2, gameKey)};
                ok = bound && sqlite3_step(statement) == SQLITE_DONE;
                if (!ok && error.empty())
                    error = sqlite3_errmsg(mDatabase.handle());
                sqlite3_finalize(statement);
            }
        }
        if (!ok) {
            std::string ignored;
            exec(mDatabase.handle(), "ROLLBACK", ignored);
            return false;
        }
        return exec(mDatabase.handle(), "COMMIT", error);
    }
} // namespace ProfilePresets
