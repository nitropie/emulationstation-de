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

#include "FileData.h"
#include "Log.h"
#include "Settings.h"
#include "SystemData.h"
#include "TestEnvironment.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/IntegratedLaunch.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"

#include "LaunchPresetTestSupport.h"
#include "ProfileDatabaseTestSupport.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using LaunchPresetTestSupport::shellQuote;

    std::string readText(const fs::path& path)
    {
        std::ifstream input {path, std::ios::binary};
        return std::string {std::istreambuf_iterator<char> {input},
                            std::istreambuf_iterator<char> {}};
    }

#if !defined(_WIN64)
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
#endif

    // Saves the process-wide settings the launch tests mutate and restores them on scope exit.
    class ScopedSettings
    {
    public:
        ScopedSettings()
            : mSaveGamelistsMode {Settings::getInstance()->getString("SaveGamelistsMode")}
            , mParseGamelistOnly {Settings::getInstance()->getBool("ParseGamelistOnly")}
            , mIgnoreGamelist {Settings::getInstance()->getBool("IgnoreGamelist")}
            , mRunInBackground {Settings::getInstance()->getBool("RunInBackground")}
            , mAlternativeEmulatorPerGame {Settings::getInstance()->getBool(
                  "AlternativeEmulatorPerGame")}
            , mGameLaunchTime {Settings::getInstance()->getInt("GameLaunchTime")}
        {
        }
        ~ScopedSettings()
        {
            Settings::getInstance()->setString("SaveGamelistsMode", mSaveGamelistsMode);
            Settings::getInstance()->setBool("ParseGamelistOnly", mParseGamelistOnly);
            Settings::getInstance()->setBool("IgnoreGamelist", mIgnoreGamelist);
            Settings::getInstance()->setBool("RunInBackground", mRunInBackground);
            Settings::getInstance()->setBool("AlternativeEmulatorPerGame",
                                             mAlternativeEmulatorPerGame);
            Settings::getInstance()->setInt("GameLaunchTime", mGameLaunchTime);
        }

    private:
        std::string mSaveGamelistsMode;
        bool mParseGamelistOnly {false};
        bool mIgnoreGamelist {false};
        bool mRunInBackground {false};
        bool mAlternativeEmulatorPerGame {false};
        int mGameLaunchTime {0};
    };

    void isolateTestEnvironment() { TestEnvironment::appDataDirectory(); }
} // namespace

#if !defined(_WIN64)
TEST_CASE(perLaunchOptionSetWritesVerbatimInRuntimeDirAndIsRemoved)
{
    isolateTestEnvironment();
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-integrated-launch"};
    const fs::path runtime {directory.path() / "runtime"};
    fs::create_directories(runtime);
    const ScopedEnvironment guard {"XDG_RUNTIME_DIR"};
    setenv("XDG_RUNTIME_DIR", runtime.c_str(), 1);

    const std::string optionSet {
        R"({"schema":"nitropod.preset","version":1,"uuid":"test","name":"Test","origin":"user","template":"nes-retroarch","selection":{}})"};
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
#endif

TEST_CASE(integratedRunCommandCarriesProtocolArgumentsInOrder)
{
    const std::string command {LaunchPresets::buildIntegratedRunCommand(
        "python3 /configurator/fake.py --emulator retroarch", "nes", "/run/es-option-set.json",
        "/roms/game.nes")};
    EXPECT(command == "python3 /configurator/fake.py --emulator retroarch run --system nes "
                      "--config /run/es-option-set.json -- /roms/game.nes");
}

TEST_CASE(integratedRunCommandEscapesPathsAndSystem)
{
    const std::string command {LaunchPresets::buildIntegratedRunCommand(
        "python3 /configurator/fake.py", "my system", "/run/opt set.json",
        "/roms/Game (USA) 'quoted'.nes")};
#if defined(_WIN64)
    EXPECT(command == "python3 /configurator/fake.py run --system \"my system\" "
                      "--config \"/run/opt set.json\" -- \"/roms/Game (USA) 'quoted'.nes\"");
#else
    EXPECT(command == "python3 /configurator/fake.py run --system my\\ system "
                      "--config /run/opt\\ set.json -- /roms/Game\\ \\(USA\\)\\ \\'quoted\\'.nes");
#endif
}

#if !defined(_WIN64)
TEST_CASE(prepareIntegratedLaunchWritesExactSparseDocumentAndRunArguments)
{
    isolateTestEnvironment();
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-integrated-launch"};
    const fs::path runtime {directory.path() / "runtime"};
    fs::create_directories(runtime);
    const ScopedEnvironment guard {"XDG_RUNTIME_DIR"};
    setenv("XDG_RUNTIME_DIR", runtime.c_str(), 1);

    const std::string optionSet {
        R"({"schema":"nitropod.preset","version":1,"uuid":"22222222-2222-4222-8222-222222222222","name":"Upgradable Choice","origin":"user","template":"nes-retroarch","selection":{"retroarch.video_threaded":"false"}})"};
    LaunchPresets::LaunchSelectionRequest selection;
    selection.launcherLabel = "RetroArch";
    selection.presetUuid = "22222222-2222-4222-8222-222222222222";
    selection.optionSetJson = optionSet;
    LaunchPresets::IntegratedLaunchPlan plan;
    std::string error;
    const std::vector<LaunchCommand> commands {
        {"python3 /configurator/fake.py --emulator retroarch", "RetroArch", true, "nes"}};
    EXPECT(LaunchPresets::prepareIntegratedLaunch(
               "nes", "Test Game.nes", "/roms/Test Game.nes", true, commands, &selection, nullptr,
               plan, error) == LaunchPresets::PrepareIntegratedStatus::Ready);
    EXPECT(error.empty());
    EXPECT(plan.optionSetJson == optionSet);
    EXPECT(!plan.optionSetFile.path().empty());
    EXPECT(readText(plan.optionSetFile.path()) == optionSet);
    EXPECT(plan.command == LaunchPresets::buildIntegratedRunCommand(
                               "python3 /configurator/fake.py --emulator retroarch", "nes",
                               plan.optionSetFile.path(), "/roms/Test Game.nes"));
    EXPECT(plan.command.find(" run --system nes --config ") != std::string::npos);
    EXPECT(plan.command.find(" -- /roms/Test\\ Game.nes") != std::string::npos);
}
#endif

TEST_CASE(configuratorErrorTextParsesDocumentedJsonMessage)
{
    Configurator::Error error;
    EXPECT(Configurator::parseErrorText(
        R"({"schema":"nitropod.error","version":1,"code":"config_error","message":"gamegenie.nes not installed"})",
        error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");
    EXPECT(error.message == "gamegenie.nes not installed");
    EXPECT(!Configurator::parseErrorText("not json", error));
    EXPECT(!Configurator::parseErrorText(
        R"({"schema":"wrong","version":1,"code":"config_error","message":"x"})", error));
    EXPECT(!Configurator::parseErrorText(
        R"({"schema":"nitropie.configurator.error","version":1,"code":"config_error","message":"x"})",
        error));
    EXPECT(!Configurator::parseErrorText(
        R"({"schema":"nitropod.error","version":2,"code":"config_error","message":"x"})", error));
}

TEST_CASE(persistAdHocDefaultStoresConfigurationAndGameDefault)
{
    isolateTestEnvironment();
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-integrated-launch"};
    ProfileDatabase database {(directory.path() / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const std::string sourceUuid {"aaaaaaaa-1111-4111-8111-111111111111"};
    const std::string optionSet {
        R"({"schema":"nitropod.preset","version":1,"uuid":"test","name":"Test","origin":"user","template":"nes-retroarch","selection":{"retroarch.video_threaded":"false"}})"};

    EXPECT(LaunchPresets::persistAdHocDefault(&store, "nes", "Ad Hoc Game.nes", optionSet,
                                              sourceUuid, error));
    EXPECT(error.empty());
    ProfilePresets::AdHocConfiguration adHoc;
    bool found {false};
    EXPECT(store.getAdHocConfiguration("nes", "Ad Hoc Game.nes", adHoc, found, error));
    EXPECT(found && adHoc.optionSetJson == optionSet && adHoc.sourcePresetUuid == sourceUuid);
    Configurator::Preset storedPreset;
    Configurator::Error parseError;
    EXPECT(Configurator::parsePresetText(adHoc.optionSetJson, storedPreset, parseError));
    EXPECT(storedPreset.templateId == "nes-retroarch");
    EXPECT(storedPreset.selection.size() == 1);
    const auto threaded {storedPreset.selection.find("retroarch.video_threaded")};
    EXPECT(threaded != storedPreset.selection.end() && threaded->second == "false");
    EXPECT(adHoc.optionSetJson.find("\"default\"") == std::string::npos);
    ProfilePresets::UserGameDefault gameDefault;
    EXPECT(store.getUserGameDefault("nes", "Ad Hoc Game.nes", gameDefault, found, error));
    EXPECT(found && gameDefault.kind == ProfilePresets::UserGameDefaultKind::adHoc);

    EXPECT(LaunchPresets::discardAdHocDefault(&store, "nes", "Ad Hoc Game.nes", error));
    EXPECT(store.getAdHocConfiguration("nes", "Ad Hoc Game.nes", adHoc, found, error));
    EXPECT(!found);
    EXPECT(store.getUserGameDefault("nes", "Ad Hoc Game.nes", gameDefault, found, error));
    EXPECT(!found);
    EXPECT(!LaunchPresets::persistAdHocDefault(nullptr, "nes", "Ad Hoc Game.nes", optionSet,
                                               sourceUuid, error));
    EXPECT(!error.empty());
    EXPECT(!LaunchPresets::discardAdHocDefault(nullptr, "nes", "Ad Hoc Game.nes", error));
    EXPECT(!error.empty());

    // Only sparse nitropod.preset v1 documents may be stored as ad-hoc configurations.
    const std::string v1OptionSet {
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{}})"};
    EXPECT(!LaunchPresets::persistAdHocDefault(&store, "nes", "Invalid Ad Hoc.nes", v1OptionSet,
                                               sourceUuid, error));
    EXPECT(error.find("nitropod.preset") != std::string::npos);
    LOG(LogInfo) << "invalid ad-hoc rejected: " << error;
    EXPECT(!LaunchPresets::persistAdHocDefault(&store, "nes", "Invalid Ad Hoc.nes", "not json",
                                               sourceUuid, error));
    EXPECT(error.find("nitropod.preset") != std::string::npos);
    ProfilePresets::AdHocConfiguration invalidAdHoc;
    bool invalidFound {false};
    EXPECT(store.getAdHocConfiguration("nes", "Invalid Ad Hoc.nes", invalidAdHoc, invalidFound,
                                       error));
    EXPECT(!invalidFound);
    ProfilePresets::UserGameDefault invalidDefault;
    EXPECT(
        store.getUserGameDefault("nes", "Invalid Ad Hoc.nes", invalidDefault, invalidFound, error));
    EXPECT(!invalidFound);
}

TEST_CASE(gamelistAdHocMarkerIsDisplayOnlySuffix)
{
    isolateTestEnvironment();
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

#if !defined(_WIN64)
TEST_CASE(activeAdHocCheckFollowsStoredDefaultAndEffectiveResolution)
{
    isolateTestEnvironment();
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-integrated-launch"};
    ProfileDatabase database {(directory.path() / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string error;
    const std::string sourceUuid {"aaaaaaaa-1111-4111-8111-111111111111"};
    EXPECT(
        store.createUserPreset({sourceUuid, "Source", "nes", "RetroArch",
                                LaunchPresetTestSupport::presetJson("nes", "source", "compatible")},
                               error));

    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(nullptr, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, LaunchPresetTestSupport::fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // An ad-hoc configuration without the ad-hoc game default is not active.
    EXPECT(store.setAdHocConfiguration(
        {"nes", "Ad Hoc Game.nes",
         LaunchPresetTestSupport::presetJson("nes", "ad-hoc", "compatible"), sourceUuid},
        error));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, LaunchPresetTestSupport::fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // The ad-hoc default with a compatible configuration resolves as the effective preset.
    EXPECT(store.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(LaunchPresets::isAdHocConfigurationEffective(
        &store, LaunchPresetTestSupport::fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(&store, "", "nes", "Ad Hoc Game.nes"));

    // A normal preset default overrides the stored ad-hoc row and clears the marker.
    EXPECT(store.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::preset, sourceUuid},
        error));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, LaunchPresetTestSupport::fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // Restoring the ad-hoc default but with an incompatible option set falls through, so the
    // effective preset is not the ad-hoc configuration and the marker must not show.
    EXPECT(store.setAdHocConfiguration(
        {"nes", "Ad Hoc Game.nes",
         LaunchPresetTestSupport::presetJson("nes", "ad-hoc-bad", "incompatible"), sourceUuid},
        error));
    EXPECT(store.setUserGameDefault(
        "nes", "Ad Hoc Game.nes",
        ProfilePresets::UserGameDefault {ProfilePresets::UserGameDefaultKind::adHoc, ""}, error));
    EXPECT(LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, LaunchPresetTestSupport::fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));

    // Resetting/clearing the ad-hoc configuration removes the marker state.
    EXPECT(LaunchPresets::discardAdHocDefault(&store, "nes", "Ad Hoc Game.nes", error));
    EXPECT(!LaunchPresets::hasStoredAdHocDefault(&store, "nes", "Ad Hoc Game.nes"));
    EXPECT(!LaunchPresets::isAdHocConfigurationEffective(
        &store, LaunchPresetTestSupport::fakeConfiguratorPrefix(), "nes", "Ad Hoc Game.nes"));
}
#endif

#if !defined(_WIN64)
namespace
{
    void appendLaunchEvent(const fs::path& path, const std::string& event)
    {
        std::ofstream output {path, std::ios::app};
        output << event << "\n";
    }

    std::vector<std::string> readLaunchEvents(const fs::path& path)
    {
        std::vector<std::string> events;
        std::ifstream input {path};
        for (std::string line; std::getline(input, line);) {
            if (!line.empty())
                events.push_back(line);
        }
        return events;
    }

    struct ScopedLaunchTestHooks {
        explicit ScopedLaunchTestHooks(const FileDataDetail::LaunchTestHooks& hooks)
            : mHooks {hooks}
        {
            FileDataDetail::setLaunchTestHooks(&mHooks);
        }
        ~ScopedLaunchTestHooks() { FileDataDetail::setLaunchTestHooks(nullptr); }

        FileDataDetail::LaunchTestHooks mHooks;
    };

    std::vector<std::string> captureLaunchEvents(const bool integrated)
    {
        isolateTestEnvironment();
        ProfileDatabaseTestSupport::TempDirectory directory {"es-de-launch-handoff"};
        const fs::path root {directory.path()};
        const fs::path runtime {root / "runtime"};
        fs::create_directories(runtime);
        const ScopedEnvironment runtimeGuard {"XDG_RUNTIME_DIR"};
        setenv("XDG_RUNTIME_DIR", runtime.c_str(), 1);

        const fs::path eventsPath {root / "events.txt"};
        const fs::path script {root / "fake-configurator.sh"};
        {
            std::ofstream file {script};
            file << "printf 'configurator-run\\n' >> " << shellQuote(eventsPath.string()) << "\n";
        }
        const fs::path roms {root / "roms"};
        fs::create_directories(roms);
        const fs::path rom {roms / "Test Game.nes"};
        {
            std::ofstream file {rom};
            file << "rom\n";
        }

        const ScopedSettings settingsGuard;
        Settings::getInstance()->setString("SaveGamelistsMode", "never");
        Settings::getInstance()->setBool("ParseGamelistOnly", true);
        Settings::getInstance()->setBool("IgnoreGamelist", true);
        Settings::getInstance()->setBool("RunInBackground", false);
        Settings::getInstance()->setBool("AlternativeEmulatorPerGame", false);

        SystemEnvironmentData* env {new SystemEnvironmentData};
        env->mStartPath = roms.string();
        env->mSearchExtensions = {".nes"};
        const std::string configuratorCommand {"/bin/sh " + shellQuote(script.string())};
        if (integrated)
            env->mLaunchCommands = {{configuratorCommand, "RetroArch", true, "nes"}};
        else
            env->mLaunchCommands = {{configuratorCommand, "RetroArch", false, ""}};

        SystemData* system {new SystemData("nes", "Nintendo Entertainment System",
                                           "Nintendo Entertainment System", env, "nes", false,
                                           false)};
        FileData* game {new FileData(GAME, rom.string(), env, system)};
        game->metadata.set("name", "Test Game");
        system->getRootFolder()->addChild(game);

        FileDataDetail::LaunchTestHooks hooks;
        hooks.swapBuffers = [&eventsPath] { appendLaunchEvent(eventsPath, "swap-buffers"); };
        hooks.audioDeinit = [&eventsPath] { appendLaunchEvent(eventsPath, "audio-deinit"); };
        hooks.windowDeinit = [&eventsPath] { appendLaunchEvent(eventsPath, "window-deinit"); };
        hooks.audioInit = [&eventsPath] { appendLaunchEvent(eventsPath, "audio-init"); };
        hooks.windowInit = [&eventsPath] { appendLaunchEvent(eventsPath, "window-init"); };
        hooks.updatePlayMetadata = [&eventsPath] {
            appendLaunchEvent(eventsPath, "play-metadata");
        };
        ScopedLaunchTestHooks hookScope {hooks};

        if (integrated) {
            FileData::LaunchSelection selection;
            selection.launcherLabel = "RetroArch";
            selection.presetUuid = "aaaaaaaa-1111-4111-8111-111111111111";
            selection.optionSetJson =
                R"({"schema":"nitropod.preset","version":1,"uuid":"test","name":"Test","origin":"user","template":"nes-retroarch","selection":{}})";
            game->launchGame(selection);
        }
        else {
            game->launchGame();
        }

        const std::vector<std::string> events {readLaunchEvents(eventsPath)};
        delete system;
        return events;
    }
} // namespace
#endif

TEST_CASE(integratedAndNakedLaunchesRunInsideOrderedDisplayHandoff)
{
#if !defined(_WIN64)
#if defined(DEINIT_ON_LAUNCH)
    std::printf("-- launch handoff test: DEINIT_ON_LAUNCH is enabled\n");
    const std::vector<std::string> expected {"swap-buffers",     "audio-deinit", "window-deinit",
                                             "configurator-run", "audio-init",   "window-init",
                                             "play-metadata"};
#else
    std::printf("-- launch handoff test: DEINIT_ON_LAUNCH is not enabled in this build\n");
    const std::vector<std::string> expected {"swap-buffers", "configurator-run", "play-metadata"};
#endif
    const std::vector<std::string> integrated {captureLaunchEvents(true)};
    const std::vector<std::string> naked {captureLaunchEvents(false)};

    const auto expectEvents = [&expected](const char* label,
                                          const std::vector<std::string>& actual) {
        if (actual == expected)
            return;
        std::printf("    %s launch events:", label);
        for (const std::string& event : actual)
            std::printf(" %s", event.c_str());
        std::printf("\n");
    };
    expectEvents("integrated", integrated);
    expectEvents("naked", naked);
    EXPECT(integrated == expected);
    EXPECT(naked == expected);
#endif
}
