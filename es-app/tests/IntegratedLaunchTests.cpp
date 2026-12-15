//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  IntegratedLaunchTests.cpp
//
//  Test cases for the integrated launch helpers: the per-launch option-set file in the
//  runtime directory, the launcher protocol command, configurator error parsing, and the
//  ad-hoc success/persistence helpers.
//

#include "TestHarness.h"

#include "profiles/ConfiguratorClient.h"
#include "profiles/IntegratedLaunch.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    fs::path makeTempDirectory()
    {
        static int counter {0};
        const fs::path path {fs::temp_directory_path() /
                             ("es-de-integrated-launch-" + std::to_string(++counter))};
        std::error_code ignored;
        fs::remove_all(path, ignored);
        fs::create_directories(path);
        return path;
    }

    std::string readText(const fs::path& path)
    {
        std::ifstream input {path, std::ios::binary};
        return std::string {std::istreambuf_iterator<char> {input},
                            std::istreambuf_iterator<char> {}};
    }

    struct ScopedEnvironment {
        explicit ScopedEnvironment(const char* name)
            : mName {name}
        {
            const char* value {std::getenv(name)};
            if (value != nullptr) {
                mHadValue = true;
                mValue = value;
            }
        }
        ~ScopedEnvironment()
        {
            if (mHadValue)
                setenv(mName.c_str(), mValue.c_str(), 1);
            else
                unsetenv(mName.c_str());
        }
        std::string mName;
        bool mHadValue {false};
        std::string mValue;
    };
} // namespace

TEST_CASE(perLaunchOptionSetWritesVerbatimInRuntimeDirAndIsRemoved)
{
    const fs::path directory {makeTempDirectory()};
    const fs::path runtime {directory / "runtime"};
    fs::create_directories(runtime);
    const ScopedEnvironment guard {"XDG_RUNTIME_DIR"};
    setenv("XDG_RUNTIME_DIR", runtime.c_str(), 1);

    const std::string optionSet {
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{}})"};
    LaunchPresets::PerLaunchOptionSetFile file;
    std::string error;
    EXPECT(file.write(optionSet, error));
    EXPECT(error.empty());
    EXPECT(!file.path().empty());
    const fs::path written {file.path()};
    EXPECT(written.parent_path() == runtime);
    EXPECT(fs::is_regular_file(written));
    EXPECT(readText(written) == optionSet);
    const fs::perms mode {fs::status(written).permissions()};
    EXPECT((mode & fs::perms::owner_read) != fs::perms::none);
    EXPECT((mode & fs::perms::group_read) == fs::perms::none);
    EXPECT((mode & fs::perms::others_read) == fs::perms::none);

    file.remove();
    EXPECT(!fs::exists(written));
    EXPECT(file.path().empty());
}

TEST_CASE(integratedRunCommandCarriesProtocolArgumentsInOrder)
{
    const std::string command {LaunchPresets::buildIntegratedRunCommand(
        "python3 /configurator/fake.py --emulator retroarch", "nes", "/run/es-option-set.json",
        "/roms/game.nes")};
    EXPECT(command == "python3 /configurator/fake.py --emulator retroarch run --system nes "
                      "--config /run/es-option-set.json -- /roms/game.nes");
}

TEST_CASE(configuratorErrorTextParsesDocumentedJsonMessage)
{
    Configurator::Error error;
    EXPECT(Configurator::parseErrorText(
        R"({"schema":"nitropie.configurator.error","version":1,"code":"config_error","message":"gamegenie.nes not installed"})",
        error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");
    EXPECT(error.message == "gamegenie.nes not installed");
    EXPECT(!Configurator::parseErrorText("not json", error));
}

TEST_CASE(persistAdHocDefaultStoresConfigurationAndGameDefault)
{
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const std::string sourceUuid {"aaaaaaaa-1111-4111-8111-111111111111"};
    const std::string optionSet {
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{"retroarch.video_threaded":false}}}})"};

    EXPECT(LaunchPresets::persistAdHocDefault(&store, "nes", "Ad Hoc Game.nes", optionSet,
                                              sourceUuid, error));
    EXPECT(error.empty());
    ProfilePresets::AdHocConfiguration adHoc;
    bool found {false};
    EXPECT(store.getAdHocConfiguration("nes", "Ad Hoc Game.nes", adHoc, found, error));
    EXPECT(found && adHoc.optionSetJson == optionSet && adHoc.sourcePresetUuid == sourceUuid);
    ProfilePresets::UserGameDefault gameDefault;
    EXPECT(store.getUserGameDefault("nes", "Ad Hoc Game.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::AdHoc);

    EXPECT(LaunchPresets::discardAdHocDefault(&store, "nes", "Ad Hoc Game.nes", error));
    EXPECT(store.getAdHocConfiguration("nes", "Ad Hoc Game.nes", adHoc, found, error));
    EXPECT(!found);
    EXPECT(store.getUserGameDefault("nes", "Ad Hoc Game.nes", gameDefault, found, error));
    EXPECT(!found);
    EXPECT(!LaunchPresets::persistAdHocDefault(nullptr, "nes", "Ad Hoc Game.nes", optionSet,
                                               sourceUuid, error));
    EXPECT(!error.empty());
}

namespace
{
    std::string shellQuote(const std::string& value)
    {
        std::string quoted {"'"};
        for (const char character : value) {
            if (character == '\'')
                quoted += "'\\''";
            else
                quoted.push_back(character);
        }
        quoted.push_back('\'');
        return quoted;
    }

    std::string fakeConfiguratorPrefix()
    {
        return "python3 " +
               shellQuote((fs::path {ES_APP_TEST_DATA_DIR} / "launch-presets" /
                           "fake_configurator.py")
                              .string());
    }

    std::string optionSet(const std::string& system,
                          const std::string& fakeId,
                          const std::string& status)
    {
        return R"({"schema":"nitropie.option-set","version":1,"system":")" + system +
               R"(","components":{"retroarch":{"version":1,"values":{"fake_id":")" + fakeId +
               R"(","fake_status":")" + status + R"("}}}})";
    }
} // namespace

TEST_CASE(gamelistAdHocMarkerIsDisplayOnlySuffix)
{
    const std::string storedName {"Test Game"};
    EXPECT(LaunchPresets::gamelistDisplayName("Test Game", false) == "Test Game");
    EXPECT(LaunchPresets::gamelistDisplayName("Test Game", true) == "Test Game*");
    EXPECT(LaunchPresets::gamelistDisplayName("", true).empty());
    // The display helper takes the stored name by const reference; the metadata name and sort
    // name stay exactly the stored value.
    const std::string displayName {LaunchPresets::gamelistDisplayName(storedName, true)};
    EXPECT(storedName == "Test Game");
    EXPECT(displayName == "Test Game*");
}

TEST_CASE(activeAdHocCheckFollowsStoredDefaultAndEffectiveResolution)
{
    const fs::path directory {makeTempDirectory()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const std::string sourceUuid {"aaaaaaaa-1111-4111-8111-111111111111"};
    EXPECT(store.createUserPreset(
        {sourceUuid, "Source", "nes", "RetroArch",
         optionSet("nes", "source", "compatible")},
        error));

    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(nullptr, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // An ad-hoc configuration without the ad-hoc game default is not active.
    EXPECT(store.setAdHocConfiguration(
        {"nes", "Ad Hoc Game.nes", optionSet("nes", "ad-hoc", "compatible"), sourceUuid},
        error));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // The ad-hoc default with a compatible configuration resolves as the effective preset.
    EXPECT(store.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::AdHoc, ""}, error));
    EXPECT(LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(LaunchPresets::isAdHocConfigurationEffective(
        &store, fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, "", "nes", "Ad Hoc Game.nes"));

    // A normal preset default overrides the stored ad-hoc row and clears the marker.
    EXPECT(store.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::Preset,
                                         sourceUuid},
        error));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // Restoring the ad-hoc default but with an incompatible option set falls through, so the
    // effective preset is not the ad-hoc configuration and the marker must not show.
    EXPECT(store.setAdHocConfiguration(
        {"nes", "Ad Hoc Game.nes", optionSet("nes", "ad-hoc-bad", "incompatible"), sourceUuid},
        error));
    EXPECT(store.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::AdHoc, ""}, error));
    EXPECT(LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // Resetting/clearing the ad-hoc configuration removes the marker state.
    EXPECT(LaunchPresets::discardAdHocDefault(&store, "nes", "Ad Hoc Game.nes", error));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));
}
