//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSchema.cpp
//
//  Embedded plan access and read-only schema validation. Expected object shapes are checked with
//  catalog queries and table/index pragmas rather than raw DDL text, so SQLite's stored formatting
//  is not an open-time compatibility contract. Extra triggers and SQLite internal objects are
//  allowed; required objects must exist with their expected columns, defaults and index targets.
//

#include "profiles/ProfileSchema.h"

#include "profiles/ProfileSqlite.h"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace
{
    struct ColumnShape {
        const char* name;
        const char* type;
        bool notNull;
        int primaryKey;
        const char* defaultSql;
    };

    struct ForeignKeyShape {
        const char* from;
        const char* table;
        const char* to;
        const char* onUpdate;
        const char* onDelete;
        const char* match;
    };

    struct TableShape {
        const char* name;
        int minVersion;
        const ColumnShape* columns;
        std::size_t columnCount;
        const ForeignKeyShape* foreignKeys {nullptr};
        std::size_t foreignKeyCount {0};
    };

    struct IndexColumnShape {
        const char* name;
        bool descending;
        const char* collation {"BINARY"};
    };

    struct IndexShape {
        const char* name;
        const char* table;
        int minVersion;
        const IndexColumnShape* columns;
        std::size_t columnCount;
    };

    template <typename Element, std::size_t Size>
    constexpr std::size_t countOf(const Element (&)[Size])
    {
        return Size;
    }

    // v1 tables.
    const ColumnShape kPlayStatusColumns[] {
        {"system", "TEXT", true, 1, nullptr},      {"record_type", "TEXT", true, 2, nullptr},
        {"record_path", "TEXT", true, 3, nullptr}, {"favorite", "INTEGER", true, 0, "0"},
        {"completed", "INTEGER", true, 0, "0"},    {"playcount", "INTEGER", true, 0, "0"},
        {"playtime_sec", "INTEGER", true, 0, "0"}, {"lastplayed", "TEXT", false, 0, nullptr},
    };

    const ColumnShape kRevisionsColumns[] {
        {"rev_id", "INTEGER", false, 1, nullptr},
        {"scope_type", "TEXT", true, 0, nullptr},
        {"scope_key", "TEXT", true, 0, nullptr},
        {"parent_rev_id", "INTEGER", false, 0, nullptr},
        {"restored_from", "INTEGER", false, 0, nullptr},
        {"created_at", "TEXT", true, 0, nullptr},
        {"source", "TEXT", true, 0, nullptr},
        {"label", "TEXT", false, 0, nullptr},
        {"pinned", "INTEGER", true, 0, "0"},
        {"summary", "TEXT", true, 0, nullptr},
        {"payload_json", "TEXT", true, 0, nullptr},
        {"payload_sha256", "TEXT", true, 0, nullptr},
    };

    const ColumnShape kScopeHeadsColumns[] {
        {"scope_type", "TEXT", true, 1, nullptr},
        {"scope_key", "TEXT", true, 2, nullptr},
        {"active_rev_id", "INTEGER", true, 0, nullptr},
    };

    const ColumnShape kProfileMetaColumns[] {
        {"profile_id", "TEXT", false, 1, nullptr},
        {"display_name", "TEXT", true, 0, nullptr},
        {"avatar_id", "TEXT", true, 0, nullptr},
    };

    const ColumnShape kUiSettingsColumns[] {
        {"key", "TEXT", false, 1, nullptr},
        {"value_type", "TEXT", true, 0, nullptr},
        {"value_text", "TEXT", true, 0, nullptr},
    };

    const ColumnShape kSystemPrefsColumns[] {
        {"system", "TEXT", false, 1, nullptr},
        {"alternative_emulator", "TEXT", false, 0, nullptr},
        {"launch_on_other_screen", "INTEGER", true, 0, "1"},
    };

    const ColumnShape kGamePrefsColumns[] {
        {"system", "TEXT", true, 1, nullptr},
        {"record_type", "TEXT", true, 2, nullptr},
        {"record_path", "TEXT", true, 3, nullptr},
        {"hidden", "INTEGER", true, 0, "0"},
        {"hidemetadata", "INTEGER", true, 0, "0"},
        {"collectionsortname", "TEXT", false, 0, nullptr},
        {"screen", "TEXT", false, 0, nullptr},
        {"controller", "TEXT", false, 0, nullptr},
        {"altemulator", "TEXT", false, 0, nullptr},
    };

    const ColumnShape kCustomCollectionsColumns[] {
        {"name", "TEXT", false, 1, nullptr},
    };

    const ColumnShape kCustomCollectionItemsColumns[] {
        {"collection_name", "TEXT", true, 1, nullptr},
        {"system", "TEXT", true, 2, nullptr},
        {"record_path", "TEXT", true, 3, nullptr},
    };

    const ColumnShape kOverrideBlobsColumns[] {
        {"sha256", "TEXT", false, 1, nullptr},
        {"content", "BLOB", true, 0, nullptr},
    };

    const ColumnShape kGameLaunchConfigsColumns[] {
        {"system", "TEXT", true, 1, nullptr},
        {"record_path", "TEXT", true, 2, nullptr},
        {"alt_emulator", "TEXT", false, 0, nullptr},
        {"launch_args_json", "TEXT", false, 0, nullptr},
        {"env_overrides_json", "TEXT", false, 0, nullptr},
        {"shader_preset", "TEXT", false, 0, nullptr},
        {"controller_profile", "TEXT", false, 0, nullptr},
    };

    const ColumnShape kGameLaunchFilesColumns[] {
        {"rev_id", "INTEGER", true, 1, nullptr},
        {"emulator", "TEXT", true, 2, nullptr},
        {"rel_path", "TEXT", true, 3, nullptr},
        {"sha256", "TEXT", true, 0, nullptr},
    };

    // v2 tables.
    const ColumnShape kUserPresetsColumns[] {
        {"uuid", "TEXT", false, 1, nullptr},           {"name", "TEXT", true, 0, nullptr},
        {"system", "TEXT", true, 0, nullptr},          {"launcher_label", "TEXT", true, 0, nullptr},
        {"option_set_json", "TEXT", true, 0, nullptr},
    };

    const ColumnShape kUserGameDefaultsColumns[] {
        {"system", "TEXT", true, 1, nullptr},
        {"game_key", "TEXT", true, 2, nullptr},
        {"preset_uuid", "TEXT", false, 0, nullptr},
        {"ad_hoc", "INTEGER", true, 0, "0"},
    };

    const ColumnShape kUserSystemDefaultsColumns[] {
        {"system", "TEXT", false, 1, nullptr},
        {"preset_uuid", "TEXT", true, 0, nullptr},
    };

    const ColumnShape kAdHocConfigsColumns[] {
        {"system", "TEXT", true, 1, nullptr},
        {"game_key", "TEXT", true, 2, nullptr},
        {"option_set_json", "TEXT", true, 0, nullptr},
        {"source_preset_uuid", "TEXT", true, 0, nullptr},
    };

    const ForeignKeyShape kRevisionsForeignKeys[] {
        {"parent_rev_id", "revisions", "rev_id", "NO ACTION", "SET NULL", "NONE"},
        {"restored_from", "revisions", "rev_id", "NO ACTION", "SET NULL", "NONE"},
    };

    const ForeignKeyShape kScopeHeadsForeignKeys[] {
        {"active_rev_id", "revisions", "rev_id", "NO ACTION", "NO ACTION", "NONE"},
    };

    const ForeignKeyShape kCustomCollectionItemsForeignKeys[] {
        {"collection_name", "custom_collections", "name", "NO ACTION", "CASCADE", "NONE"},
    };

    const ForeignKeyShape kGameLaunchFilesForeignKeys[] {
        {"rev_id", "revisions", "rev_id", "NO ACTION", "CASCADE", "NONE"},
        {"sha256", "override_blobs", "sha256", "NO ACTION", "NO ACTION", "NONE"},
    };

    const TableShape kTables[] {
        {"play_status", 1, kPlayStatusColumns, countOf(kPlayStatusColumns)},
        {"revisions", 1, kRevisionsColumns, countOf(kRevisionsColumns), kRevisionsForeignKeys,
         countOf(kRevisionsForeignKeys)},
        {"scope_heads", 1, kScopeHeadsColumns, countOf(kScopeHeadsColumns), kScopeHeadsForeignKeys,
         countOf(kScopeHeadsForeignKeys)},
        {"profile_meta", 1, kProfileMetaColumns, countOf(kProfileMetaColumns)},
        {"ui_settings", 1, kUiSettingsColumns, countOf(kUiSettingsColumns)},
        {"system_prefs", 1, kSystemPrefsColumns, countOf(kSystemPrefsColumns)},
        {"game_prefs", 1, kGamePrefsColumns, countOf(kGamePrefsColumns)},
        {"custom_collections", 1, kCustomCollectionsColumns, countOf(kCustomCollectionsColumns)},
        {"custom_collection_items", 1, kCustomCollectionItemsColumns,
         countOf(kCustomCollectionItemsColumns), kCustomCollectionItemsForeignKeys,
         countOf(kCustomCollectionItemsForeignKeys)},
        {"override_blobs", 1, kOverrideBlobsColumns, countOf(kOverrideBlobsColumns)},
        {"game_launch_configs", 1, kGameLaunchConfigsColumns, countOf(kGameLaunchConfigsColumns)},
        {"game_launch_files", 1, kGameLaunchFilesColumns, countOf(kGameLaunchFilesColumns),
         kGameLaunchFilesForeignKeys, countOf(kGameLaunchFilesForeignKeys)},
        {"user_presets", 2, kUserPresetsColumns, countOf(kUserPresetsColumns)},
        {"user_game_defaults", 2, kUserGameDefaultsColumns, countOf(kUserGameDefaultsColumns)},
        {"user_system_defaults", 2, kUserSystemDefaultsColumns,
         countOf(kUserSystemDefaultsColumns)},
        {"ad_hoc_configs", 2, kAdHocConfigsColumns, countOf(kAdHocConfigsColumns)},
    };

    const IndexColumnShape kRevisionsScopeIndexColumns[] {
        {"scope_type", false},
        {"scope_key", false},
        {"rev_id", true},
    };

    const IndexColumnShape kUserPresetsSystemIndexColumns[] {
        {"system", false},
        {"name", false},
    };

    const IndexShape kIndexes[] {
        {"idx_revisions_scope", "revisions", 1, kRevisionsScopeIndexColumns,
         countOf(kRevisionsScopeIndexColumns)},
        {"idx_user_presets_system", "user_presets", 2, kUserPresetsSystemIndexColumns,
         countOf(kUserPresetsSystemIndexColumns)},
    };

    constexpr int kHighestValidatedVersion {2};
    static_assert(ProfileSchema::kLatestVersion == kHighestValidatedVersion,
                  "ProfileSchema validator object checks must be extended for the new schema "
                  "batch");

    std::string versionLabel(int version)
    {
        return version == ProfileSchema::kLatestVersion ?
                   std::string {"current"} :
                   std::string {"v"} + std::to_string(version);
    }

    std::string quoteTextLiteral(const char* value)
    {
        std::string quoted {"'"};
        for (const char* character = value; *character != '\0'; ++character) {
            if (*character == '\'')
                quoted += "''";
            else
                quoted.push_back(*character);
        }
        quoted.push_back('\'');
        return quoted;
    }

    bool checkVersionSupported(int version, std::string& error)
    {
        if (version < 1) {
            error = "the profile database has an invalid schema version " + std::to_string(version);
            return false;
        }
        if (version > ProfileSchema::kLatestVersion) {
            error =
                "the profile database has unsupported schema version " + std::to_string(version);
            return false;
        }
        return true;
    }

    struct ColumnInfo {
        std::string name;
        std::string type;
        bool notNull {false};
        int primaryKey {0};
        bool hasDefault {false};
        std::string defaultSql;
        bool hidden {false};
    };

    bool readColumns(sqlite3* db,
                     const char* table,
                     std::vector<ColumnInfo>& columns,
                     std::string& error)
    {
        columns.clear();
        const std::string sql {"SELECT name, type, \"notnull\", pk, dflt_value, hidden FROM "
                               "pragma_table_xinfo(" +
                               quoteTextLiteral(table) + ") ORDER BY cid"};
        ProfileSqlite::Statement statement;
        if (!statement.prepare(db, sql.c_str(), error))
            return false;
        while (true) {
            const int status {statement.step(error)};
            if (status == SQLITE_DONE)
                return true;
            if (status != SQLITE_ROW)
                return false;
            ColumnInfo column;
            column.name = statement.columnText(0);
            column.type = statement.columnText(1);
            column.notNull = statement.columnInt(2) != 0;
            column.primaryKey = statement.columnInt(3);
            column.hasDefault = sqlite3_column_type(statement.get(), 4) != SQLITE_NULL;
            if (column.hasDefault)
                column.defaultSql = statement.columnText(4);
            column.hidden = statement.columnInt(5) != 0;
            columns.push_back(std::move(column));
        }
    }

    struct ForeignKeyInfo {
        std::string table;
        std::string from;
        std::string to;
        std::string onUpdate;
        std::string onDelete;
        std::string match;
    };

    bool readForeignKeys(sqlite3* db,
                         const char* table,
                         std::vector<ForeignKeyInfo>& foreignKeys,
                         std::string& error)
    {
        foreignKeys.clear();
        const std::string sql {"SELECT \"table\", \"from\", \"to\", \"on_update\", \"on_delete\", "
                               "\"match\" FROM pragma_foreign_key_list(" +
                               quoteTextLiteral(table) + ")"};
        ProfileSqlite::Statement statement;
        if (!statement.prepare(db, sql.c_str(), error))
            return false;
        while (true) {
            const int status {statement.step(error)};
            if (status == SQLITE_DONE)
                return true;
            if (status != SQLITE_ROW)
                return false;
            ForeignKeyInfo foreignKey;
            foreignKey.table = statement.columnText(0);
            foreignKey.from = statement.columnText(1);
            foreignKey.to = statement.columnText(2);
            foreignKey.onUpdate = statement.columnText(3);
            foreignKey.onDelete = statement.columnText(4);
            foreignKey.match = statement.columnText(5);
            foreignKeys.push_back(std::move(foreignKey));
        }
    }

    std::string describeColumn(const ColumnShape& column)
    {
        return std::string {"column "} + column.name;
    }

    bool validateForeignKeys(sqlite3* db,
                             const TableShape& table,
                             const std::string& label,
                             std::string& error)
    {
        std::vector<ForeignKeyInfo> actual;
        if (!readForeignKeys(db, table.name, actual, error)) {
            error = "cannot inspect the profile database schema: " + error;
            return false;
        }
        std::vector<bool> matchedExpected(table.foreignKeyCount, false);
        for (const ForeignKeyInfo& row : actual) {
            bool matched {false};
            const ForeignKeyShape* expectedByColumn {nullptr};
            for (std::size_t index {0}; index < table.foreignKeyCount; ++index) {
                if (matchedExpected[index])
                    continue;
                const ForeignKeyShape& expected {table.foreignKeys[index]};
                if (row.from == expected.from && row.table == expected.table &&
                    row.to == expected.to && row.onUpdate == expected.onUpdate &&
                    row.onDelete == expected.onDelete && row.match == expected.match) {
                    matchedExpected[index] = true;
                    matched = true;
                    break;
                }
                if (expectedByColumn == nullptr && row.from == expected.from)
                    expectedByColumn = &expected;
            }
            if (matched)
                continue;
            const std::string base {"the " + label +
                                    " profile database has an unexpected foreign key on table " +
                                    std::string {table.name} + " column " + row.from};
            if (expectedByColumn == nullptr) {
                error = base + " referencing " + row.table + "(" + row.to + ")";
                return false;
            }
            error = base + ": expected " + expectedByColumn->table + "(" + expectedByColumn->to +
                    ") ON UPDATE " + expectedByColumn->onUpdate + " ON DELETE " +
                    expectedByColumn->onDelete + " MATCH " + expectedByColumn->match + ", found " +
                    row.table + "(" + row.to + ") ON UPDATE " + row.onUpdate + " ON DELETE " +
                    row.onDelete + " MATCH " + row.match;
            return false;
        }
        for (std::size_t index {0}; index < table.foreignKeyCount; ++index) {
            if (matchedExpected[index])
                continue;
            const ForeignKeyShape& expected {table.foreignKeys[index]};
            error = "the " + label + " profile database is missing the foreign key on table " +
                    std::string {table.name} + " column " + expected.from + " referencing " +
                    expected.table + "(" + expected.to + ") ON DELETE " + expected.onDelete;
            return false;
        }
        return true;
    }

    bool validateTableShape(sqlite3* db,
                            const TableShape& table,
                            const std::string& label,
                            std::string& error)
    {
        {
            ProfileSqlite::Statement existence;
            if (!existence.prepare(
                    db, "SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?", error))
                return false;
            if (!existence.bindText(1, table.name, error))
                return false;
            const int status {existence.step(error)};
            if (status != SQLITE_ROW && status != SQLITE_DONE)
                return false;
            if (status == SQLITE_DONE) {
                error = "the " + label + " profile database is missing the table " +
                        std::string {table.name};
                return false;
            }
        }

        std::vector<ColumnInfo> actual;
        if (!readColumns(db, table.name, actual, error)) {
            error = "cannot inspect the profile database schema: " + error;
            return false;
        }
        for (std::size_t index {0}; index < table.columnCount; ++index) {
            const ColumnShape& expected {table.columns[index]};
            const std::string prefix {"the " + label +
                                      " profile database has an unexpected shape "
                                      "for table " +
                                      std::string {table.name} + ": "};
            if (index >= actual.size()) {
                error = prefix + "missing " + describeColumn(expected);
                return false;
            }
            const ColumnInfo& column {actual[index]};
            if (column.name != expected.name) {
                error = prefix + "expected " + describeColumn(expected) + ", found " + column.name;
                return false;
            }
            if (column.type != expected.type) {
                error = prefix + describeColumn(expected) + " has type " +
                        (column.type.empty() ? std::string {"none"} : column.type) + ", expected " +
                        expected.type;
                return false;
            }
            if (column.notNull != expected.notNull) {
                error = prefix + describeColumn(expected) + " has unexpected nullability";
                return false;
            }
            if (column.primaryKey != expected.primaryKey) {
                error = prefix + describeColumn(expected) + " has an unexpected primary key";
                return false;
            }
            const bool expectedDefault {expected.defaultSql != nullptr};
            if (column.hasDefault != expectedDefault ||
                (expectedDefault && column.defaultSql != expected.defaultSql)) {
                error = prefix + describeColumn(expected) + " has an unexpected default";
                return false;
            }
            if (column.hidden) {
                error = prefix + describeColumn(expected) + " is hidden or generated";
                return false;
            }
        }
        if (actual.size() > table.columnCount) {
            error = "the " + label + " profile database has an unexpected shape for table " +
                    std::string {table.name} + ": unexpected extra column " +
                    actual[table.columnCount].name;
            return false;
        }
        if (!validateForeignKeys(db, table, label, error))
            return false;
        return true;
    }

    bool validateIndexShape(sqlite3* db,
                            const IndexShape& index,
                            const std::string& label,
                            std::string& error)
    {
        {
            ProfileSqlite::Statement existence;
            if (!existence.prepare(
                    db, "SELECT tbl_name FROM sqlite_master WHERE type = 'index' AND name = ?",
                    error))
                return false;
            if (!existence.bindText(1, index.name, error))
                return false;
            const int status {existence.step(error)};
            if (status != SQLITE_ROW && status != SQLITE_DONE)
                return false;
            if (status == SQLITE_DONE) {
                error = "the " + label + " profile database is missing the index " +
                        std::string {index.name};
                return false;
            }
            const std::string targetTable {existence.columnText(0)};
            if (targetTable != index.table) {
                error = "the " + label + " profile database has the index " +
                        std::string {index.name} + " on table " + targetTable + " instead of " +
                        index.table;
                return false;
            }
        }

        {
            const std::string sql {"SELECT \"unique\", partial FROM pragma_index_list(" +
                                   quoteTextLiteral(index.table) + ") WHERE name = ?"};
            ProfileSqlite::Statement properties;
            if (!properties.prepare(db, sql.c_str(), error))
                return false;
            if (!properties.bindText(1, index.name, error))
                return false;
            const int status {properties.step(error)};
            if (status != SQLITE_ROW) {
                if (status == SQLITE_DONE)
                    error = "cannot inspect the index " + std::string {index.name};
                return false;
            }
            if (properties.columnInt(0) != 0 || properties.columnInt(1) != 0) {
                error = "the " + label +
                        " profile database has an unexpected definition for "
                        "index " +
                        std::string {index.name};
                return false;
            }
        }

        const std::string sql {"SELECT name, \"desc\", \"key\", coll FROM pragma_index_xinfo(" +
                               quoteTextLiteral(index.name) + ") ORDER BY seqno"};
        ProfileSqlite::Statement columns;
        if (!columns.prepare(db, sql.c_str(), error))
            return false;
        std::size_t expectedIndex {0};
        while (true) {
            const int status {columns.step(error)};
            if (status == SQLITE_DONE)
                break;
            if (status != SQLITE_ROW)
                return false;
            if (columns.columnInt(2) == 0)
                continue;
            const std::string prefix {"the " + label +
                                      " profile database has an unexpected "
                                      "definition for index " +
                                      std::string {index.name} + ": "};
            if (expectedIndex >= index.columnCount) {
                error = prefix + "unexpected extra key column";
                return false;
            }
            const IndexColumnShape& expected {index.columns[expectedIndex]};
            const std::string actualName {columns.columnText(0)};
            const bool actualDescending {columns.columnInt(1) != 0};
            const std::string actualCollation {columns.columnText(3)};
            if (actualName != expected.name || actualDescending != expected.descending) {
                error = prefix + "expected " + expected.name +
                        (expected.descending ? " DESC" : " ASC") +
                        (actualName.empty() ? std::string {" expression"} :
                                              (actualName + (actualDescending ? " DESC" : " ASC")));
                return false;
            }
            if (actualCollation != expected.collation) {
                error = prefix + "column " + expected.name + " has collation " +
                        (actualCollation.empty() ? std::string {"none"} : actualCollation) +
                        ", expected " + expected.collation;
                return false;
            }
            ++expectedIndex;
        }
        if (expectedIndex != index.columnCount) {
            error = "the " + label + " profile database has an unexpected definition for index " +
                    std::string {index.name} + ": missing column " +
                    index.columns[expectedIndex].name;
            return false;
        }
        return true;
    }
} // namespace

namespace ProfileSchema
{
    const SchemaBatch* batches() { return kGeneratedBatches; }

    std::size_t batchCount() { return kGeneratedBatchCount; }

    const SchemaBatch* batchForTarget(int targetVersion)
    {
        if (targetVersion < 1 || static_cast<std::size_t>(targetVersion) > kGeneratedBatchCount)
            return nullptr;
        const SchemaBatch& batch {kGeneratedBatches[targetVersion - 1]};
        return batch.targetVersion == targetVersion ? &batch : nullptr;
    }

    bool readUserVersion(sqlite3* db, int& version, std::string& error)
    {
        error.clear();
        version = -1;
        if (db == nullptr) {
            error = "the profile database is not open";
            return false;
        }
        ProfileSqlite::Statement statement;
        if (!statement.prepare(db, "PRAGMA user_version", error))
            return false;
        const int status {statement.step(error)};
        if (status != SQLITE_ROW) {
            if (error.empty() && status != SQLITE_DONE)
                error = sqlite3_errmsg(db);
            if (error.empty())
                error = "no schema version was returned";
            return false;
        }
        version = statement.columnInt(0);
        return true;
    }

    bool validateShape(sqlite3* db, int version, std::string& error)
    {
        error.clear();
        if (db == nullptr) {
            error = "the profile database is not open";
            return false;
        }
        if (!checkVersionSupported(version, error))
            return false;
        const std::string label {versionLabel(version)};
        for (const TableShape& table : kTables) {
            if (table.minVersion <= version && !validateTableShape(db, table, label, error))
                return false;
        }
        for (const IndexShape& index : kIndexes) {
            if (index.minVersion <= version && !validateIndexShape(db, index, label, error))
                return false;
        }
        return true;
    }

    bool validateDatabase(sqlite3* db, int& version, std::string& error)
    {
        error.clear();
        version = -1;
        int storedVersion {-1};
        if (!readUserVersion(db, storedVersion, error))
            return false;
        if (storedVersion < 1) {
            error = "the profile database has an invalid schema version " +
                    std::to_string(storedVersion);
            return false;
        }
        if (storedVersion > kLatestVersion) {
            error = "the profile database was written by a newer frontend (schema " +
                    std::to_string(storedVersion) + ")";
            return false;
        }
        if (!validateShape(db, storedVersion, error))
            return false;
        version = storedVersion;
        return true;
    }
} // namespace ProfileSchema
