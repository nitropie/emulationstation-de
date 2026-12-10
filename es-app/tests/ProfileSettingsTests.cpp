//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSettingsTests.cpp
//
//  Unit tests for the profile-mode settings store, the runtime settings bundle parser and the
//  es-core Settings hook. Every store test reads the result through a second connection, never
//  through the object under test.
//

#include "TestHarness.h"

#include "Log.h"
#include "Settings.h"
#include "TestEnvironment.h"
#include "profiles/AccountSwitch.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/RevisionStore.h"

#include "ProfileDatabaseTestSupport.h"

#include <sqlite3.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    Settings* settings()
    {
        return Settings::getInstance();
    }

    // A store handler captures the store; it must not outlive the test that installed it.
    struct HandlerReset {
        ~HandlerReset() { Settings::getInstance()->clearProfileSaveHandler(); }
    };

    // Every test starts from compiled defaults, no handler, no policy and no command-line keys.
    void resetSettings()
    {
        settings()->clearProfileSaveHandler();
        settings()->setPolicyKeys({});
        settings()->setEphemeralKeys({});
        settings()->resetPersistableToDefaults();
    }

    struct DatabaseFixture {
        fs::path root;
        fs::path databasePath;
        std::unique_ptr<ProfileDatabase> database;
        std::unique_ptr<RevisionStore> revisions;
        ProfileDatabaseTestSupport::FixedClock clock;

        explicit DatabaseFixture(const std::string& name)
            : root {ProfileDatabaseTestSupport::makeTempDirectory("es-de-settings-" + name)}
            , databasePath {root / "profile.db"}
        {
            database = std::make_unique<ProfileDatabase>(databasePath.string());
            revisions = std::make_unique<RevisionStore>(*database, clock);
        }

        sqlite3* handle() { return database->handle(); }
    };

    sqlite3* openReader(const fs::path& path)
    {
        sqlite3* reader {nullptr};
        if (sqlite3_open_v2(path.string().c_str(), &reader, SQLITE_OPEN_READONLY, nullptr) !=
            SQLITE_OK) {
            if (reader != nullptr)
                sqlite3_close(reader);
            return nullptr;
        }
        return reader;
    }

    long long scalar(sqlite3* db, const char* sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return -1;
        const long long value {sqlite3_step(statement) == SQLITE_ROW
                                   ? sqlite3_column_int64(statement, 0)
                                   : -1};
        sqlite3_finalize(statement);
        return value;
    }

    std::string textValue(sqlite3* db, const char* sql)
    {
        sqlite3_stmt* statement {nullptr};
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK)
            return "<prepare failed>";
        std::string value;
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const unsigned char* text {sqlite3_column_text(statement, 0)};
            if (text != nullptr)
                value = reinterpret_cast<const char*>(text);
        }
        sqlite3_finalize(statement);
        return value;
    }

    bool execute(sqlite3* db, const std::string& sql)
    {
        return sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
    }

    // A pre-existing active revision with materialized rows, for the load and policy tests.
    bool seedUiScope(sqlite3* db,
                     const std::string& payload,
                     const std::vector<ProfileSettings::BundleEntry>& rows)
    {
        if (!execute(db, "DELETE FROM ui_settings") ||
            !execute(db, "DELETE FROM scope_heads WHERE scope_type = 'ui_settings'") ||
            !execute(db, "DELETE FROM revisions WHERE scope_type = 'ui_settings'"))
            return false;

        for (const ProfileSettings::BundleEntry& row : rows) {
            sqlite3_stmt* insert {nullptr};
            if (sqlite3_prepare_v2(db,
                                   "INSERT INTO ui_settings (key, value_type, value_text) "
                                   "VALUES (?, ?, ?)",
                                   -1, &insert, nullptr) != SQLITE_OK)
                return false;
            sqlite3_bind_text(insert, 1, row.name.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(insert, 2, row.type.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(insert, 3, row.value.c_str(), -1, SQLITE_TRANSIENT);
            const bool ok {sqlite3_step(insert) == SQLITE_DONE};
            sqlite3_finalize(insert);
            if (!ok)
                return false;
        }

        sqlite3_stmt* revision {nullptr};
        if (sqlite3_prepare_v2(
                db,
                "INSERT INTO revisions (scope_type, scope_key, parent_rev_id, restored_from, "
                "created_at, source, label, pinned, summary, payload_json, payload_sha256) "
                "VALUES ('ui_settings', '', NULL, NULL, '2026-01-01T00:00:00Z', 'seed', NULL, 0, "
                "'Initial profile seed', ?, ?)",
                -1, &revision, nullptr) != SQLITE_OK)
            return false;
        const std::string digest {ProfileRevision::sha256Hex(payload)};
        sqlite3_bind_text(revision, 1, payload.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(revision, 2, digest.c_str(), -1, SQLITE_TRANSIENT);
        const bool ok {sqlite3_step(revision) == SQLITE_DONE};
        sqlite3_finalize(revision);
        if (!ok)
            return false;

        return execute(db,
                       "INSERT INTO scope_heads (scope_type, scope_key, active_rev_id) "
                       "SELECT 'ui_settings', '', rev_id FROM revisions "
                       "WHERE scope_type = 'ui_settings' ORDER BY rev_id DESC LIMIT 1");
    }

    std::string entryJson(const std::string& name,
                          const std::string& type,
                          const std::string& value)
    {
        return "{\"name\":\"" + name + "\",\"type\":\"" + type + "\",\"value\":\"" + value +
               "\"}";
    }

    std::string validBundle(const std::string& profileId,
                            const std::string& policy = "[]",
                            const std::string& seed = "[]")
    {
        return "{\"schema\":\"nitropie.profile-settings\",\"version\":1,\"policy\":" + policy +
               ",\"profiles\":[{\"id\":\"" + profileId + "\",\"settingsSeed\":" + seed +
               ",\"metadataSeed\":{\"displayName\":\"Tester\",\"avatar\":\"dog\"}}]}";
    }

    // A full profile-mode environment for the tests that go through ProfileMode::initialize().
    struct ProfileModeFixture {
        fs::path root;
        fs::path home;
        fs::path metadata;
        fs::path avatars;
        fs::path catalog;
        fs::path bundle;

        explicit ProfileModeFixture(const std::string& name,
                                    const std::string& profileId,
                                    const std::string& bundleJson)
            : root {ProfileDatabaseTestSupport::makeTempDirectory("es-de-pm-" + name)}
            , home {root / "home"}
            , metadata {root / "profile.json"}
            , avatars {root / "avatars.json"}
            , catalog {root / "catalog.json"}
            , bundle {root / "bundle.json"}
        {
            fs::create_directories(home / "ES-DE" / "settings");
            ProfileDatabaseTestSupport::seedProfileMetadata(root / "profile.db", profileId,
                                                            "Tester", "dog");

            std::ofstream {metadata.string()}
                << "{\"schema\":\"nitropie.profile\",\"version\":1,\"id\":\"" << profileId
                << "\",\"displayName\":\"Tester\",\"avatar\":\"dog\"}\n";
            std::ofstream {avatars.string()}
                << "{\"version\":1,\"default\":\"dog\",\"avatars\":[{\"id\":\"dog\","
                   "\"file\":\"dog.png\",\"label\":\"Dog\"}]}\n";
            std::ofstream {bundle.string()} << bundleJson << "\n";

            const std::string appdata {TestEnvironment::appDataDirectory().string()};
            std::ofstream {catalog.string()}
                << "{\"version\":1,\"default\":\"" << profileId << "\",\"libraryRoot\":\""
                << appdata << "\",\"avatarManifest\":\"" << avatars.string()
                << "\",\"profiles\":[{\"id\":\"" << profileId << "\",\"metadata\":\""
                << metadata.string() << "\",\"home\":\"" << home.string()
                << "\",\"appdata\":\"" << appdata << "\",\"saves\":\"" << home.string()
                << "/saves\",\"xdgConfigHome\":\"" << home.string()
                << "/.config\",\"xdgDataHome\":\"" << home.string()
                << "/.local/share\",\"xdgStateHome\":\"" << home.string()
                << "/.local/state\",\"xdgCacheHome\":\"" << home.string()
                << "/.cache\"}]}\n";

            setenv("NITROPIE_PROFILE_CATALOG", catalog.string().c_str(), 1);
            setenv("NITROPIE_PROFILE_ID", profileId.c_str(), 1);
            setenv("NITROPIE_PROFILE_SETTINGS", bundle.string().c_str(), 1);
        }

        static void clear()
        {
            unsetenv("NITROPIE_PROFILE_CATALOG");
            unsetenv("NITROPIE_PROFILE_ID");
            unsetenv("NITROPIE_PROFILE_SETTINGS");
        }
    };

    constexpr const char* sProfileId {"bbb35f7a-a579-4721-8510-2f777c27225a"};

    std::string settingsXmlPath()
    {
        return (TestEnvironment::appDataDirectory() / "settings" / "es_settings.xml").string();
    }

    bool readFileBytes(const std::string& path, std::string& bytes)
    {
        std::ifstream file {path, std::ios::binary};
        if (!file)
            return false;
        bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        return true;
    }

    std::size_t uiRevisionCount(sqlite3* db)
    {
        return static_cast<std::size_t>(scalar(
            db, "SELECT COUNT(*) FROM revisions WHERE scope_type = 'ui_settings'"));
    }
} // namespace

// -------------------------------------------------------------------------------------------------
// Steps 3-4: seeding and canonical payload.

TEST_CASE(settingsSeedCommitsTheFirstRevisionEvenWhenEmpty)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"seed"};
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;

    EXPECT(store.initialize(ProfileSettings::Bundle {}, error));
    EXPECT(error.empty());

    sqlite3* reader {openReader(fixture.databasePath)};
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM revisions") == 0);
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM scope_heads WHERE scope_type = 'ui_settings' "
                              "AND scope_key = ''") == 0);
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM ui_settings") == 0);
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM profile_meta") == 0);
        sqlite3_close(reader);
    }

    // The same fixture with a non-default seed commits the canonical payload.
    DatabaseFixture seeded {"seed-values"};
    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ShowHiddenGames", "bool", "false"},
                   {"SaveGamelistsMode", "string", "on exit"}};
    ProfileSettings::Store seededStore {*seeded.database, *seeded.revisions};
    settings()->resetPersistableToDefaults();
    EXPECT(seededStore.initialize(bundle, error));
    EXPECT(settings()->getBool("ShowHiddenGames") == false);
    EXPECT(settings()->getString("SaveGamelistsMode") == "on exit");
    reader = openReader(seeded.databasePath);
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM revisions") == 0);
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM ui_settings") == 0);
        sqlite3_close(reader);
    }
}

TEST_CASE(settingsPersistAcrossReloadAndTheXmlFileIsNeverTouched)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"persist"};

    std::string xmlBefore;
    const std::string xmlPath {settingsXmlPath()};
    const bool xmlExisted {readFileBytes(xmlPath, xmlBefore)};

    {
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        std::string error;
        EXPECT(store.initialize(ProfileSettings::Bundle {}, error));
        store.installSaveHandler();

        settings()->setString("Theme", "test-theme");
        settings()->setString("SystemsSorting", "release date, descending");
        settings()->setString("StartupView", "gamelist");
        EXPECT(settings()->saveFile());
        EXPECT(uiRevisionCount(fixture.handle()) == 1);
    }

    // A reload applies the rows: a second Store on the same database sees the values.
    resetSettings();
    ProfileSettings::Store reloaded {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(reloaded.initialize(ProfileSettings::Bundle {}, error));
    EXPECT(settings()->getString("Theme") == "test-theme");
    EXPECT(settings()->getString("SystemsSorting") == "release date, descending");
    EXPECT(settings()->getString("StartupView") == "gamelist");

    // The XML file is neither created nor modified.
    std::string xmlAfter;
    const bool xmlExistsAfter {readFileBytes(xmlPath, xmlAfter)};
    EXPECT(xmlExistsAfter == xmlExisted);
    if (xmlExisted && xmlExistsAfter)
        EXPECT(xmlAfter == xmlBefore);
}

// -------------------------------------------------------------------------------------------------
// Policy, ephemeral and ApplicationRelease filtering.

TEST_CASE(settingsPolicyOverridesRowsAndIsNeverPersisted)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"policy"};
    const std::string headPayload {"{\"UIMode\":{\"type\":\"string\",\"value\":\"kiosk\"}}"};
    EXPECT(seedUiScope(fixture.handle(), headPayload, {{"UIMode", "string", "kiosk"}}));

    settings()->resetPersistableToDefaults();
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    ProfileSettings::Bundle bundle;
    bundle.policy = {{"UIMode", "string", "kid"}};
    std::string error;
    EXPECT(store.initialize(bundle, error));
    EXPECT(settings()->getString("UIMode") == "kid");

    store.installSaveHandler();
    // The stored head still contains the policy row, so the canonical payload (which excludes it)
    // differs and one save commits; afterwards neither the table nor any payload contains UIMode.
    EXPECT(settings()->saveFile());

    sqlite3* reader {openReader(fixture.databasePath)};
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM ui_settings WHERE key = 'UIMode'") == 0);
        EXPECT(scalar(reader,
                      "SELECT COUNT(*) FROM revisions WHERE payload_json LIKE '%UIMode%' AND "
                      "rev_id > 1") == 0);
        EXPECT(textValue(reader, "SELECT payload_json FROM revisions ORDER BY rev_id DESC "
                                "LIMIT 1") == "{}");
        sqlite3_close(reader);
    }
}

TEST_CASE(settingsEphemeralAndApplicationReleaseAreNeverPersisted)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"ephemeral"};
    settings()->markEphemeral("ParseGamelistOnly");
    settings()->setBool("ParseGamelistOnly", true);
    settings()->markEphemeral("UIMode");
    settings()->setString("UIMode", "kid");

    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    ProfileSettings::Bundle bundle;
    bundle.policy = {{"UIMode", "string", "full"}};
    std::string error;
    EXPECT(store.initialize(bundle, error));

    // Ephemeral beats policy in memory, and neither is a payload member.
    EXPECT(settings()->getString("UIMode") == "kid");
    EXPECT(settings()->getBool("ParseGamelistOnly"));

    store.installSaveHandler();
    settings()->setString("Theme", "ephemeral-theme");
    settings()->setInt("ApplicationRelease", 99);
    EXPECT(settings()->saveFile());

    sqlite3* reader {openReader(fixture.databasePath)};
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM ui_settings WHERE key IN "
                              "('ParseGamelistOnly','UIMode','ApplicationRelease')") == 0);
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM revisions WHERE payload_json LIKE "
                              "'%ParseGamelistOnly%' OR payload_json LIKE '%UIMode%' OR "
                              "payload_json LIKE '%ApplicationRelease%'") == 0);
        EXPECT(textValue(reader, "SELECT payload_json FROM revisions ORDER BY rev_id DESC "
                                "LIMIT 1") ==
               "{\"Theme\":{\"type\":\"string\",\"value\":\"ephemeral-theme\"}}");
        sqlite3_close(reader);
    }
}

TEST_CASE(settingsSeedNeverOverwritesEphemeralKeys)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"seed-ephemeral"};

    // The command line set ShowHiddenGames; the seed carries the opposite value.
    settings()->markEphemeral("ShowHiddenGames");
    settings()->setBool("ShowHiddenGames", true);
    // resetPersistableToDefaults() preserves ephemeral keys.
    settings()->resetPersistableToDefaults();
    EXPECT(settings()->getBool("ShowHiddenGames"));

    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ShowHiddenGames", "bool", "false"}};
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(bundle, error));
    EXPECT(settings()->getBool("ShowHiddenGames"));
    EXPECT(store.buildPayload() == "{}");

    store.installSaveHandler();
    EXPECT(settings()->saveFile());

    sqlite3* reader {openReader(fixture.databasePath)};
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM ui_settings WHERE key = "
                              "'ShowHiddenGames'") == 0);
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM revisions WHERE payload_json LIKE "
                              "'%ShowHiddenGames%'") == 0);
        sqlite3_close(reader);
    }
    EXPECT(settings()->getBool("ShowHiddenGames"));
}

// -------------------------------------------------------------------------------------------------
// Coalescing and the residual cases.

TEST_CASE(settingsCoalesceAndNoOp)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"coalesce"};
    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(ProfileSettings::Bundle {}, error));
    store.installSaveHandler();

    settings()->setString("Theme", "one");
    settings()->setString("SystemsSorting", "two");
    settings()->setString("StartupView", "gamelist");
    EXPECT(settings()->saveFile());
    EXPECT(uiRevisionCount(fixture.handle()) == 1);
    const long long headAfterFirst {
        scalar(fixture.handle(),
               "SELECT active_rev_id FROM scope_heads WHERE scope_type = 'ui_settings'")};

    // No change: no revision, success.
    EXPECT(settings()->saveFile());
    EXPECT(uiRevisionCount(fixture.handle()) == 1);

    // A -> B -> A before the save creates no revision and returns true.
    settings()->setString("Theme", "changed");
    settings()->setString("Theme", "one");
    EXPECT(settings()->saveFile());
    EXPECT(uiRevisionCount(fixture.handle()) == 1);
    EXPECT(scalar(fixture.handle(),
                  "SELECT active_rev_id FROM scope_heads WHERE scope_type = 'ui_settings'") ==
           headAfterFirst);

    // A compiled setting that is still at its default is not in the payload.
    EXPECT(store.buildPayload().find("ShowHiddenGames") == std::string::npos);
}

TEST_CASE(settingsUnknownRowsCarryAndMismatchedRowsDrop)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"carry"};
    const std::string payload {
        "{\"FutureSetting\":{\"type\":\"string\",\"value\":\"future\"},"
        "\"Theme\":{\"type\":\"bool\",\"value\":\"true\"}}"};
    EXPECT(seedUiScope(fixture.handle(), payload,
                       {{"FutureSetting", "string", "future"}, {"Theme", "bool", "true"}}));

    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(store.initialize(ProfileSettings::Bundle {}, error));
    // The known key with a mismatched type was not applied; the unknown row was carried.
    EXPECT(settings()->getString("Theme") == settings()->getDefaultString("Theme"));
    EXPECT(store.buildPayload() ==
           "{\"FutureSetting\":{\"type\":\"string\",\"value\":\"future\"}}");

    store.installSaveHandler();
    EXPECT(settings()->saveFile());
    sqlite3* reader {openReader(fixture.databasePath)};
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(scalar(reader, "SELECT COUNT(*) FROM ui_settings") == 1);
        EXPECT(textValue(reader, "SELECT key FROM ui_settings") == "FutureSetting");
        EXPECT(textValue(reader, "SELECT payload_json FROM revisions ORDER BY rev_id DESC "
                                "LIMIT 1") ==
               "{\"FutureSetting\":{\"type\":\"string\",\"value\":\"future\"}}");
        sqlite3_close(reader);
    }
}

TEST_CASE(settingsRowsWithoutAHeadAreUnresolvedAndUntouched)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"rows-no-head"};
    EXPECT(execute(fixture.handle(),
                   "INSERT INTO ui_settings (key, value_type, value_text) VALUES "
                   "('Theme', 'string', 'staged')"));

    ProfileSettings::Store store {*fixture.database, *fixture.revisions};
    std::string error;
    EXPECT(!store.initialize(ProfileSettings::Bundle {}, error));
    EXPECT(!store.error().empty());
    EXPECT(textValue(fixture.handle(), "SELECT value_text FROM ui_settings") == "staged");
    EXPECT(scalar(fixture.handle(), "SELECT COUNT(*) FROM revisions") == 0);
}

// -------------------------------------------------------------------------------------------------
// Bundle validation and text form.

TEST_CASE(profileSettingsBundleValidation)
{
    resetSettings();
    HandlerReset handlerReset;
    const std::string id {sProfileId};
    ProfileSettings::Bundle bundle;
    std::string error;

    EXPECT(ProfileSettings::parse(validBundle(id), id, bundle, error));
    EXPECT(error.empty());
    EXPECT(bundle.seed.empty());

    const std::string boolSeed {
        "[" + entryJson("ShowHiddenGames", "bool", "false") + "]"};
    EXPECT(ProfileSettings::parse(
        validBundle(id, "[" + entryJson("UIMode", "string", "full") + "]", boolSeed), id,
        bundle, error));
    EXPECT(bundle.policy.size() == 1);
    EXPECT(bundle.seed.size() == 1);

    const std::vector<std::string> invalid {
        "not json",
        "[]",
        "{\"schema\":\"nitropie.profile-settings\",\"version\":1,\"policy\":[],"
        "\"profiles\":[],\"extra\":1}",
        "{\"schema\":\"nitropie.profile-settings\",\"version\":1,\"policy\":[]}",
        "{\"schema\":\"nitropie.profile-settings\",\"version\":1,\"version\":1,\"policy\":[],"
        "\"profiles\":[]}",
        "{\"schema\":\"wrong\",\"version\":1,\"policy\":[],\"profiles\":[]}",
        "{\"schema\":\"nitropie.profile-settings\",\"version\":2,\"policy\":[],"
        "\"profiles\":[]}",
        "{\"schema\":\"nitropie.profile-settings\",\"version\":1,\"policy\":{},\"profiles\":[]}",
        validBundle(id, "[" + entryJson("UIMode", "string", "full") + ",{\"name\":\"UIMode\","
                     "\"type\":\"string\",\"value\":\"kid\"}]"),
        validBundle(id, "[" + entryJson("UIMode", "string", "full") + ",{\"name\":\"Nope\","
                     "\"type\":\"string\",\"value\":\"x\"}]"),
        validBundle(id, "[" + entryJson("ShowHiddenGames", "string", "false") + "]"),
        validBundle(id, "[" + entryJson("ShowHiddenGames", "bool", "yes") + "]"),
        validBundle(id, "[" + entryJson("NotASetting", "string", "x") + "]"),
        validBundle(id, "[" + entryJson("UIMode", "string", "full") + "]",
                    "[" + entryJson("UIMode", "string", "kid") + "]"),
        validBundle(id, "[]", "[" + entryJson("Debug", "bool", "true") + "]"),
        validBundle("some-other-profile"),
        "{\"schema\":\"nitropie.profile-settings\",\"version\":1,\"policy\":[],"
        "\"profiles\":[{\"id\":\"" + id + "\",\"settingsSeed\":[],\"metadataSeed\":"
        "{\"displayName\":\"T\",\"avatar\":\"dog\",\"extra\":1}}]}",
        "{\"schema\":\"nitropie.profile-settings\",\"version\":1,\"policy\":[],"
        "\"profiles\":[{\"id\":\"" + id + "\",\"settingsSeed\":[],\"metadataSeed\":"
        "{\"displayName\":\"T\",\"avatar\":\"dog\"}},{\"id\":\"" + id + "\","
        "\"settingsSeed\":[],\"metadataSeed\":{\"displayName\":\"T\",\"avatar\":\"dog\"}}]}",
    };

    for (const std::string& json : invalid) {
        ProfileSettings::Bundle rejected;
        std::string reason;
        if (ProfileSettings::parse(json, id, rejected, reason)) {
            std::printf("accepted an invalid bundle: %s\n", json.c_str());
            EXPECT(false);
        }
        EXPECT(!reason.empty());
    }
}

TEST_CASE(profileSettingsTextFormRoundTrips)
{
    Settings::Value value;
    std::string error;

    EXPECT(ProfileSettings::parseValueText(Settings::Type::Bool, "true", value, error));
    EXPECT(value.boolean);
    EXPECT(ProfileSettings::formatValueText(value) == "true");

    EXPECT(ProfileSettings::parseValueText(Settings::Type::Int, "-42", value, error));
    EXPECT(value.integer == -42);
    EXPECT(ProfileSettings::formatValueText(value) == "-42");

    EXPECT(ProfileSettings::parseValueText(Settings::Type::Float, "0.1", value, error));
    EXPECT(value.floating == 0.1f);
    EXPECT(ProfileSettings::formatValueText(value) == "0.1");
    EXPECT(ProfileSettings::parseValueText(Settings::Type::Float,
                                           ProfileSettings::formatValueText(value), value,
                                           error));
    EXPECT(ProfileSettings::formatValueText(value) == "0.1");

    EXPECT(ProfileSettings::parseValueText(Settings::Type::String, "", value, error));
    EXPECT(value.text.empty());
    EXPECT(ProfileSettings::formatValueText(value).empty());

    EXPECT(!ProfileSettings::parseValueText(Settings::Type::Bool, "TRUE", value, error));
    EXPECT(!ProfileSettings::parseValueText(Settings::Type::Int, "1.0", value, error));
    EXPECT(!ProfileSettings::parseValueText(Settings::Type::Float, "nan", value, error));
    EXPECT(!ProfileSettings::parseValueText(Settings::Type::Float, "1.0x", value, error));
    EXPECT(!ProfileSettings::parseValueText(Settings::Type::Int, "", value, error));
}

// -------------------------------------------------------------------------------------------------
// ProfileMode wiring: provisional handler, debug switch, fail closed.

TEST_CASE(profileModeProvisionalHandlerFailsClosed)
{
    resetSettings();
    HandlerReset handlerReset;
    // An invalid bundle: the profile stays unresolved and must never write the settings file.
    ProfileModeFixture fixture {"provisional", sProfileId, "{not json"};
    const std::string xmlPath {settingsXmlPath()};
    std::string before;
    const bool existed {readFileBytes(xmlPath, before)};

    ProfileMode::initialize();
    EXPECT(ProfileMode::isMode());
    EXPECT(!ProfileMode::isResolved());
    EXPECT(settings()->hasProfileSaveHandler());
    EXPECT(!settings()->saveFile());

    std::string after;
    const bool existsAfter {readFileBytes(xmlPath, after)};
    EXPECT(existsAfter == existed);
    if (existed && existsAfter)
        EXPECT(after == before);

    ProfileModeFixture::clear();
}

TEST_CASE(profileModeDebugModeComesFromTheProfileNotTheXml)
{
    resetSettings();
    HandlerReset handlerReset;
    // A profile whose seed sets DebugMode true turns debug logging on after initialize.
    const std::string seedJson {
        "[" + entryJson("DebugMode", "bool", "true") + "]"};
    ProfileModeFixture fixture {"debug-bundle", sProfileId, validBundle(sProfileId, "[]", seedJson)};

    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());
    EXPECT(settings()->getBool("DebugMode"));
    EXPECT(settings()->getBool("Debug"));
    EXPECT(Log::getReportingLevel() == LogDebug);

    ProfileModeFixture::clear();
    resetSettings();

    // An XML-only DebugMode does not survive the profile reset.
    const fs::path settingsDirectory {TestEnvironment::appDataDirectory() / "settings"};
    fs::create_directories(settingsDirectory);
    {
        std::ofstream xml {(settingsDirectory / "es_settings.xml").string()};
        xml << "<?xml version=\"1.0\"?>\n<settings>\n"
               "  <bool name=\"DebugMode\" value=\"true\" />\n</settings>\n";
    }
    settings()->loadFile();
    EXPECT(settings()->getBool("DebugMode"));

    ProfileModeFixture xmlFixture {"debug-xml", sProfileId, validBundle(sProfileId)};
    Log::setReportingLevel(LogInfo);
    settings()->setBool("Debug", false);
    settings()->setBool("DebugFlag", false);
    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());
    EXPECT(!settings()->getBool("DebugMode"));
    EXPECT(!settings()->getBool("Debug"));
    EXPECT(Log::getReportingLevel() == LogInfo);

    ProfileModeFixture::clear();
    fs::remove(settingsDirectory / "es_settings.xml");
}

TEST_CASE(startupReconcilesAStaleMetadataProjectionOnlyOnce)
{
    resetSettings();
    HandlerReset handlerReset;
    const std::string bundle {
        std::string {"{\"schema\":\"nitropie.profile-settings\",\"version\":1,"}
        + "\"policy\":[],\"profiles\":[{\"id\":\"" + sProfileId +
        "\",\"settingsSeed\":[],\"metadataSeed\":"
        "{\"displayName\":\"Renamed\",\"avatar\":\"dog\"}}]}"};
    ProfileModeFixture fixture {"reconcile", sProfileId, bundle};
    setenv("NITROPIE_SWITCH_REQUEST", (fixture.root / "switch-request.json").c_str(), 1);

    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());

    const fs::path database {fixture.root / "profile.db"};
    sqlite3* reader {openReader(database)};
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(textValue(reader, "SELECT display_name FROM profile_meta") == "Renamed");
        EXPECT(textValue(reader, "SELECT avatar_id FROM profile_meta") == "dog");
        EXPECT(scalar(reader,
                      "SELECT COUNT(*) FROM revisions WHERE scope_type = 'profile_meta'") == 1);
        sqlite3_close(reader);
    }

    // A second startup sees an equal projection and commits nothing.
    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());
    reader = openReader(database);
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(textValue(reader, "SELECT display_name FROM profile_meta") == "Renamed");
        EXPECT(scalar(reader,
                      "SELECT COUNT(*) FROM revisions WHERE scope_type = 'profile_meta'") == 1);
        sqlite3_close(reader);
    }

    // A seed that already equals profile_meta never writes at all.
    ProfileModeFixture equalFixture {"reconcile-equal", sProfileId,
                                     validBundle(sProfileId)};
    ProfileMode::initialize();
    EXPECT(ProfileMode::isResolved());
    reader = openReader(equalFixture.root / "profile.db");
    EXPECT(reader != nullptr);
    if (reader != nullptr) {
        EXPECT(textValue(reader, "SELECT display_name FROM profile_meta") == "Tester");
        EXPECT(scalar(reader,
                      "SELECT COUNT(*) FROM revisions WHERE scope_type = 'profile_meta'") == 0);
        sqlite3_close(reader);
    }

    ProfileModeFixture::clear();
    unsetenv("NITROPIE_SWITCH_REQUEST");
    fs::remove_all(fixture.root);
    fs::remove_all(equalFixture.root);
}

TEST_CASE(legacyModeKeepsTheXmlBehaviour)
{
    resetSettings();
    HandlerReset handlerReset;
    ProfileModeFixture::clear();
    const fs::path settingsDirectory {TestEnvironment::appDataDirectory() / "settings"};
    fs::create_directories(settingsDirectory);
    fs::remove(settingsDirectory / "es_settings.xml");

    ProfileMode::initialize();
    EXPECT(!ProfileMode::isMode());
    EXPECT(!settings()->hasProfileSaveHandler());
    EXPECT(settings()->saveFile());
    EXPECT(fs::exists(settingsDirectory / "es_settings.xml"));

    fs::remove(settingsDirectory / "es_settings.xml");
}

TEST_CASE(settingsInheritedKeyFollowsTheLiveDefaultAcrossRestart)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"inherit-live"};
    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ThemeColorScheme", "string", "dark"}};
    {
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        std::string error;
        EXPECT(store.initialize(bundle, error));
        store.installSaveHandler();
        settings()->setString("ThemeColorScheme", "light");
        EXPECT(settings()->saveFile());
        store.inheritKey("ThemeColorScheme");
    }
    {
        ProfileSettings::Bundle next;
        next.seed = {{"ThemeColorScheme", "string", "light"}};
        resetSettings();
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        std::string error;
        EXPECT(store.initialize(next, error));
        EXPECT(settings()->getString("ThemeColorScheme") == "light");
        EXPECT(store.buildPayload() == "{}");
    }
    {
        ProfileSettings::Bundle changed;
        changed.seed = {{"ThemeColorScheme", "string", "contrast"}};
        resetSettings();
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        std::string error;
        EXPECT(store.initialize(changed, error));
        EXPECT(settings()->getString("ThemeColorScheme") == "contrast");
        EXPECT(store.buildPayload() == "{}");
    }
}

TEST_CASE(settingsExplicitOverrideSurvivesAMatchingDefaultChange)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"override-intent"};
    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ThemeColorScheme", "string", "dark"}};
    {
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        std::string error;
        EXPECT(store.initialize(bundle, error));
        store.installSaveHandler();
        settings()->setString("ThemeColorScheme", "light");
        EXPECT(settings()->saveFile());
    }
    {
        ProfileSettings::Bundle matching;
        matching.seed = {{"ThemeColorScheme", "string", "light"}};
        resetSettings();
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        std::string error;
        EXPECT(store.initialize(matching, error));
        // The value happens to equal the new device default, but the user chose
        // it explicitly: it must stay in the payload.
        EXPECT(store.buildPayload().find("ThemeColorScheme") != std::string::npos);
    }
    {
        ProfileSettings::Bundle changed;
        changed.seed = {{"ThemeColorScheme", "string", "contrast"}};
        resetSettings();
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        std::string error;
        EXPECT(store.initialize(changed, error));
        EXPECT(settings()->getString("ThemeColorScheme") == "light");
        EXPECT(store.buildPayload().find("ThemeColorScheme") != std::string::npos);
    }
}

TEST_CASE(settingsAdminPolicyPreservesTheHiddenProfileOverride)
{
    resetSettings();
    HandlerReset handlerReset;
    DatabaseFixture fixture {"admin-policy"};
    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ThemeColorScheme", "string", "dark"}};
    std::string error;
    {
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        EXPECT(store.initialize(bundle, error));
        store.installSaveHandler();
        settings()->setString("ThemeColorScheme", "light");
        EXPECT(settings()->saveFile());
    }
    {
        resetSettings();
        ProfileSettings::Bundle enforced {bundle};
        enforced.adminPolicy = {{"ThemeColorScheme", "string", "contrast"}};
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        EXPECT(store.initialize(enforced, error));
        EXPECT(store.isAdminPolicy("ThemeColorScheme"));
        EXPECT(settings()->isPolicyKey("ThemeColorScheme"));
        EXPECT(settings()->getString("ThemeColorScheme") == "contrast");
        store.installSaveHandler();
        store.inheritKey("ThemeColorScheme");
        EXPECT(settings()->saveFile());
        EXPECT(store.buildPayload().find("light") != std::string::npos);
    }
    {
        resetSettings();
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        EXPECT(store.initialize(bundle, error));
        EXPECT(!settings()->isPolicyKey("ThemeColorScheme"));
        EXPECT(settings()->getString("ThemeColorScheme") == "light");
    }
    {
        resetSettings();
        ProfileSettings::Bundle policy {bundle};
        policy.seed.clear();
        policy.adminPolicy = {{"ThemeColorScheme", "string", "contrast"}};
        policy.policy = {{"ThemeColorScheme", "string", "dark"}};
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        EXPECT(store.initialize(policy, error));
        EXPECT(!store.isAdminPolicy("ThemeColorScheme"));
        EXPECT(settings()->isPolicyKey("ThemeColorScheme"));
        EXPECT(settings()->getString("ThemeColorScheme") == "dark");
    }
}

TEST_CASE(settingsDeviceDefaultUsesAdminPolicyThenSeed)
{
    resetSettings();
    DatabaseFixture fixture {"device-default"};
    ProfileSettings::Bundle bundle;
    bundle.seed = {{"ThemeFontSize", "string", "medium"}};
    std::string error;
    {
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        EXPECT(store.initialize(bundle, error));
        ProfileSettings::DeviceDefault value;
        EXPECT(store.deviceDefault("ThemeFontSize", value));
        EXPECT(!value.enforced);
        EXPECT(ProfileSettings::formatValueText(value.value) == "medium");
    }
    {
        resetSettings();
        ProfileSettings::Bundle enforced {bundle};
        enforced.adminPolicy = {{"ThemeFontSize", "string", "large"}};
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        EXPECT(store.initialize(enforced, error));
        ProfileSettings::DeviceDefault value;
        EXPECT(store.deviceDefault("ThemeFontSize", value));
        EXPECT(value.enforced);
        EXPECT(ProfileSettings::formatValueText(value.value) == "large");
    }
    {
        resetSettings();
        ProfileSettings::Bundle policy {bundle};
        policy.policy = {{"ThemeFontSize", "string", "small"}};
        ProfileSettings::Store store {*fixture.database, *fixture.revisions};
        EXPECT(store.initialize(policy, error));
        ProfileSettings::DeviceDefault value;
        EXPECT(!store.deviceDefault("ThemeFontSize", value));
    }
}

TEST_CASE(accountSwitchRestoresTheCommittedValueOnRefusal)
{
    // Accepted: show the requested state.
    EXPECT(AccountSwitch::settled(true, true, false));
    EXPECT(AccountSwitch::settled(false, true, true) == false);
    // Refused: fall back to the state the supervisor still has committed.
    EXPECT(AccountSwitch::settled(true, false, false) == false);
    EXPECT(AccountSwitch::settled(false, false, true));
}
