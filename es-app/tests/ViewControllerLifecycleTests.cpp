//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ViewControllerLifecycleTests.cpp
//
//  Tests for ViewController instance tracking and SystemData view eviction.
//

#include "TestEnvironment.h"
#include "TestHarness.h"

#include "CollectionSystemsManager.h"
#include "Settings.h"
#include "SystemData.h"
#include "ThemeData.h"
#include "utils/FileSystemUtil.h"
#include "views/GamelistView.h"
#include "views/ViewController.h"

#include "ProfileDatabaseTestSupport.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif

#if defined(ES_DE_VIEWCONTROLLER_TEST_ACCESS)
namespace ViewControllerTestAccess
{
    class Access
    {
    public:
        static void setViews(ViewController& controller,
                             const std::shared_ptr<GuiComponent>& currentView,
                             const std::shared_ptr<GuiComponent>& previousView,
                             const std::shared_ptr<GuiComponent>& skipView)
        {
            controller.mCurrentView = currentView;
            controller.mPreviousView = previousView;
            controller.mSkipView = skipView;
        }

        static bool hasViews(const ViewController& controller)
        {
            return controller.mCurrentView != nullptr || controller.mPreviousView != nullptr ||
                   controller.mSkipView != nullptr;
        }

        static bool hasPreviousView(const ViewController& controller)
        {
            return controller.mPreviousView != nullptr;
        }

        static bool hasSkipView(const ViewController& controller)
        {
            return controller.mSkipView != nullptr;
        }

        static void setReloadAllWindowGuardBypassed(const bool bypass)
        {
            ViewController::sTestReloadAllWithoutWindow = bypass;
        }

        static void setViewingState(ViewController& controller,
                                    const ViewController::ViewMode mode,
                                    SystemData* system)
        {
            controller.mState.viewing = mode;
            controller.mState.previouslyViewed = mode;
            controller.mState.system = system;
        }

        static void resetAfterReloadAll(ViewController& controller)
        {
            controller.mGamelistViews.clear();
            controller.mSystemListView.reset();
            controller.mCurrentView.reset();
            controller.mPreviousView.reset();
            controller.mSkipView.reset();
            controller.mState.viewing = ViewController::ViewMode::NOTHING;
            controller.mState.previouslyViewed = ViewController::ViewMode::NOTHING;
            controller.mLastTransitionAnim = ViewTransitionAnimation::INSTANT;
            controller.mFadeOpacity = 0.0f;
            controller.mCancelledTransition = false;
        }
    };
} // namespace ViewControllerTestAccess
#endif

namespace
{
    namespace fs = std::filesystem;

    void writeFile(const fs::path& path, const std::string& contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << contents;
    }

    SystemEnvironmentData* makeEnv(const fs::path& startPath)
    {
        SystemEnvironmentData* env {new SystemEnvironmentData};
        env->mStartPath = startPath.string();
        env->mSearchExtensions = {".wad"};
        env->mLaunchCommands = {{"%EMULATOR% %ROM%", "Default"}};
        return env;
    }

    SystemData* makeSystem(const std::string& name, const fs::path& romsRoot)
    {
        const fs::path systemRoot {romsRoot / name};
        writeFile(systemRoot / "game.wad", "game");
        return new SystemData(name, name, name, makeEnv(systemRoot), name);
    }

    void writeSingleSystemXml(const fs::path& romsRoot, const std::string& name)
    {
        std::ostringstream xml;
        xml << "<systemList>\n"
            << "  <system>\n"
            << "    <name>" << name << "</name>\n"
            << "    <fullname>" << name << "</fullname>\n"
            << "    <path>" << (romsRoot / name).string() << "</path>\n"
            << "    <extension>.sfc</extension>\n"
            << "    <command label=\"Default\">%EMULATOR% %ROM%</command>\n"
            << "    <platform>snes</platform>\n"
            << "    <theme>" << name << "</theme>\n"
            << "  </system>\n"
            << "</systemList>\n"
            << "<loadExclusive/>\n";
        writeFile(TestEnvironment::appDataDirectory() / "custom_systems" / "es_systems.xml",
                  xml.str());
    }

    struct ScopedCollectionState {
        fs::path customSystemsFile {TestEnvironment::appDataDirectory() / "custom_systems" /
                                    "es_systems.xml"};
        fs::path customCollectionFile;
        std::string savedSaveMode;
        std::string savedAutoCollections;
        std::string savedCustomCollections;
        std::string savedCustomGrouping;
        bool savedParseGamelistOnly;
        bool savedIgnoreGamelist;
        bool savedShowHiddenGames;
        bool savedShowHiddenFiles;
        bool savedSplash;

        explicit ScopedCollectionState(const std::string& collectionName)
            : customCollectionFile {TestEnvironment::appDataDirectory() / "collections" /
                                    ("custom-" + collectionName + ".cfg")}
            , savedSaveMode {Settings::getInstance()->getString("SaveGamelistsMode")}
            , savedAutoCollections {Settings::getInstance()->getString("CollectionSystemsAuto")}
            , savedCustomCollections {Settings::getInstance()->getString("CollectionSystemsCustom")}
            , savedCustomGrouping {Settings::getInstance()->getString("CollectionCustomGrouping")}
            , savedParseGamelistOnly {Settings::getInstance()->getBool("ParseGamelistOnly")}
            , savedIgnoreGamelist {Settings::getInstance()->getBool("IgnoreGamelist")}
            , savedShowHiddenGames {Settings::getInstance()->getBool("ShowHiddenGames")}
            , savedShowHiddenFiles {Settings::getInstance()->getBool("ShowHiddenFiles")}
            , savedSplash {Settings::getInstance()->getBool("SplashScreen")}
        {
            Settings::getInstance()->setString("SaveGamelistsMode", "never");
            Settings::getInstance()->setString("CollectionSystemsAuto", "");
            Settings::getInstance()->setString("CollectionSystemsCustom", "");
            Settings::getInstance()->setString("CollectionCustomGrouping", "never");
            Settings::getInstance()->setBool("ParseGamelistOnly", false);
            Settings::getInstance()->setBool("IgnoreGamelist", true);
            Settings::getInstance()->setBool("ShowHiddenGames", true);
            Settings::getInstance()->setBool("ShowHiddenFiles", true);
            Settings::getInstance()->setBool("SplashScreen", false);
        }

        ~ScopedCollectionState()
        {
            CollectionSystemsManager::getInstance()->deinit(false);
            SystemData::deleteSystems();
            std::error_code ignored;
            fs::remove(customSystemsFile, ignored);
            fs::remove(customCollectionFile, ignored);
            Settings::getInstance()->setString("SaveGamelistsMode", savedSaveMode);
            Settings::getInstance()->setString("CollectionSystemsAuto", savedAutoCollections);
            Settings::getInstance()->setString("CollectionSystemsCustom", savedCustomCollections);
            Settings::getInstance()->setString("CollectionCustomGrouping", savedCustomGrouping);
            Settings::getInstance()->setBool("ParseGamelistOnly", savedParseGamelistOnly);
            Settings::getInstance()->setBool("IgnoreGamelist", savedIgnoreGamelist);
            Settings::getInstance()->setBool("ShowHiddenGames", savedShowHiddenGames);
            Settings::getInstance()->setBool("ShowHiddenFiles", savedShowHiddenFiles);
            Settings::getInstance()->setBool("SplashScreen", savedSplash);
        }
    };

    struct ScopedState {
        std::string savedTheme;
        std::string savedSaveMode;
        bool savedThemeVariantTriggers;
        bool savedIgnoreGamelist;
        bool savedParseGamelistOnly;
        bool savedShowHiddenGames;
        bool savedShowHiddenFiles;
        bool savedSplash;
        int savedTransitionSystemToSystem;
        int savedTransitionSystemToGamelist;
        int savedTransitionGamelistToGamelist;
        int savedTransitionGamelistToSystem;
        int savedTransitionStartupToSystem;
        int savedTransitionStartupToGamelist;

        ScopedState()
            : savedTheme {Settings::getInstance()->getString("Theme")}
            , savedSaveMode {Settings::getInstance()->getString("SaveGamelistsMode")}
            , savedThemeVariantTriggers {Settings::getInstance()->getBool("ThemeVariantTriggers")}
            , savedIgnoreGamelist {Settings::getInstance()->getBool("IgnoreGamelist")}
            , savedParseGamelistOnly {Settings::getInstance()->getBool("ParseGamelistOnly")}
            , savedShowHiddenGames {Settings::getInstance()->getBool("ShowHiddenGames")}
            , savedShowHiddenFiles {Settings::getInstance()->getBool("ShowHiddenFiles")}
            , savedSplash {Settings::getInstance()->getBool("SplashScreen")}
            , savedTransitionSystemToSystem {Settings::getInstance()->getInt(
                  "TransitionsSystemToSystem")}
            , savedTransitionSystemToGamelist {Settings::getInstance()->getInt(
                  "TransitionsSystemToGamelist")}
            , savedTransitionGamelistToGamelist {Settings::getInstance()->getInt(
                  "TransitionsGamelistToGamelist")}
            , savedTransitionGamelistToSystem {Settings::getInstance()->getInt(
                  "TransitionsGamelistToSystem")}
            , savedTransitionStartupToSystem {Settings::getInstance()->getInt(
                  "TransitionsStartupToSystem")}
            , savedTransitionStartupToGamelist {
                  Settings::getInstance()->getInt("TransitionsStartupToGamelist")}
        {
            // Resolve bundled resources from the source root beside the test binary.
            Utils::FileSystem::setExePath("");
            Settings::getInstance()->setString("SaveGamelistsMode", "never");
            Settings::getInstance()->setBool("ThemeVariantTriggers", false);
            Settings::getInstance()->setBool("IgnoreGamelist", true);
            Settings::getInstance()->setBool("ParseGamelistOnly", false);
            Settings::getInstance()->setBool("ShowHiddenGames", true);
            Settings::getInstance()->setBool("ShowHiddenFiles", true);
            Settings::getInstance()->setBool("SplashScreen", false);
            Settings::getInstance()->setInt("TransitionsSystemToSystem", 0);
            Settings::getInstance()->setInt("TransitionsSystemToGamelist", 0);
            Settings::getInstance()->setInt("TransitionsGamelistToGamelist", 0);
            Settings::getInstance()->setInt("TransitionsGamelistToSystem", 0);
            Settings::getInstance()->setInt("TransitionsStartupToSystem", 0);
            Settings::getInstance()->setInt("TransitionsStartupToGamelist", 0);

            ThemeData::populateThemes();
            const auto& themes {ThemeData::getThemes()};
            if (!themes.empty())
                Settings::getInstance()->setString("Theme", themes.begin()->first);
        }

        ~ScopedState()
        {
            SystemData::deleteSystems();
            Settings::getInstance()->setString("Theme", savedTheme);
            Settings::getInstance()->setString("SaveGamelistsMode", savedSaveMode);
            Settings::getInstance()->setBool("ThemeVariantTriggers", savedThemeVariantTriggers);
            Settings::getInstance()->setBool("IgnoreGamelist", savedIgnoreGamelist);
            Settings::getInstance()->setBool("ParseGamelistOnly", savedParseGamelistOnly);
            Settings::getInstance()->setBool("ShowHiddenGames", savedShowHiddenGames);
            Settings::getInstance()->setBool("ShowHiddenFiles", savedShowHiddenFiles);
            Settings::getInstance()->setBool("SplashScreen", savedSplash);
            Settings::getInstance()->setInt("TransitionsSystemToSystem",
                                            savedTransitionSystemToSystem);
            Settings::getInstance()->setInt("TransitionsSystemToGamelist",
                                            savedTransitionSystemToGamelist);
            Settings::getInstance()->setInt("TransitionsGamelistToGamelist",
                                            savedTransitionGamelistToGamelist);
            Settings::getInstance()->setInt("TransitionsGamelistToSystem",
                                            savedTransitionGamelistToSystem);
            Settings::getInstance()->setInt("TransitionsStartupToSystem",
                                            savedTransitionStartupToSystem);
            Settings::getInstance()->setInt("TransitionsStartupToGamelist",
                                            savedTransitionStartupToGamelist);
        }
    };

#if defined(__linux__) || defined(__APPLE__)
    std::string currentExecutablePath()
    {
#if defined(__APPLE__)
        uint32_t size {0};
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        if (_NSGetExecutablePath(path.data(), &size) != 0)
            return "";
        while (!path.empty() && path.back() == '\0')
            path.pop_back();
        return path;
#else
        char buffer[4096];
        const ssize_t length {readlink("/proc/self/exe", buffer, sizeof(buffer) - 1)};
        if (length <= 0)
            return "";
        return std::string(buffer, static_cast<size_t>(length));
#endif
    }

    bool isChildProcessFor(const char* testCaseName)
    {
        if (std::getenv("ES_DE_VIEWCONTROLLER_CHILD") != nullptr)
            return true;

        const std::string path {currentExecutablePath()};
        EXPECT(!path.empty());
        if (path.empty())
            return false;

        const pid_t pid {fork()};
        EXPECT(pid >= 0);
        if (pid < 0)
            return false;
        if (pid == 0) {
            setenv("ES_DE_VIEWCONTROLLER_CHILD", "1", 1);
            setenv("ES_DE_TEST_CASE", testCaseName, 1);
            execl(path.c_str(), path.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }

        int childStatus {0};
        pid_t waited {-1};
        do {
            waited = waitpid(pid, &childStatus, 0);
        } while (waited < 0 && errno == EINTR);
        EXPECT(waited == pid);
        EXPECT(WIFEXITED(childStatus) && WEXITSTATUS(childStatus) == 0);
        return false;
    }
#endif
} // namespace

TEST_CASE(deleteSystemsWithoutViewControllerDoesNotConstructOne)
{
#if defined(__linux__) || defined(__APPLE__)
    if (!isChildProcessFor("deleteSystemsWithoutViewControllerDoesNotConstructOne"))
        return;

    ScopedState state;
    EXPECT(!ViewController::hasInstance());
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-delete-systems-no-vc"};
    const fs::path roms {temp.path() / "roms"};
    SystemData::sSystemVector.push_back(makeSystem("displayed", roms));
    SystemData::sHiddenGameSystems.push_back(makeSystem("hidden", roms));

    SystemData::deleteSystems();

    EXPECT(SystemData::sSystemVector.empty());
    EXPECT(SystemData::sHiddenGameSystems.empty());
    EXPECT(!ViewController::hasInstance());
#else
    // Self-exec isolation is only implemented for POSIX platforms; the full suite may already
    // have constructed ViewController before this case runs.
#endif
}

TEST_CASE(deleteSystemsEvictsViewsFromViewController)
{
    ScopedState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-delete-systems-views"};
    const fs::path roms {temp.path() / "roms"};

    SystemData* displayed {makeSystem("displayed", roms)};
    SystemData* hidden {makeSystem("hidden", roms)};
    SystemData* ports {makeSystem("ports", roms)};
    SystemData::sSystemVector.push_back(displayed);
    SystemData::sSystemVector.push_back(ports);
    SystemData::sHiddenGameSystems.push_back(hidden);
    SystemData::sPortsSystem = ports;

    ViewController* controller {ViewController::getInstance()};
    EXPECT(ViewController::hasInstance());
    if (controller == nullptr)
        return;

    std::shared_ptr<GamelistView> currentView {controller->getGamelistView(displayed)};
    std::shared_ptr<GamelistView> previousView {controller->getGamelistView(hidden)};
    std::shared_ptr<GamelistView> skipView {controller->getGamelistView(ports)};
    EXPECT(currentView != nullptr);
    EXPECT(previousView != nullptr);
    EXPECT(skipView != nullptr);
    EXPECT(controller->hasGamelistView(displayed));
    EXPECT(controller->hasGamelistView(hidden));
    EXPECT(controller->hasGamelistView(ports));

#if defined(ES_DE_VIEWCONTROLLER_TEST_ACCESS)
    ViewControllerTestAccess::Access::setViews(*controller, currentView, previousView, skipView);
    EXPECT(ViewControllerTestAccess::Access::hasViews(*controller));
#else
#error "ES_DE_VIEWCONTROLLER_TEST_ACCESS must be defined for the es-app-tests target"
#endif

    std::weak_ptr<GamelistView> weakCurrent {currentView};
    std::weak_ptr<GamelistView> weakPrevious {previousView};
    std::weak_ptr<GamelistView> weakSkip {skipView};
    currentView.reset();
    previousView.reset();
    skipView.reset();
    EXPECT(!weakCurrent.expired());
    EXPECT(!weakPrevious.expired());
    EXPECT(!weakSkip.expired());

    SystemData::deleteSystems();

    EXPECT(!controller->hasGamelistView(displayed));
    EXPECT(!controller->hasGamelistView(hidden));
    EXPECT(!controller->hasGamelistView(ports));
    EXPECT(SystemData::getPortsSystem() == nullptr);
    EXPECT(weakCurrent.expired());
    EXPECT(weakPrevious.expired());
    EXPECT(weakSkip.expired());
#if defined(ES_DE_VIEWCONTROLLER_TEST_ACCESS)
    EXPECT(!ViewControllerTestAccess::Access::hasViews(*controller));
#endif

    SystemData* fresh {makeSystem("displayed", roms)};
    SystemData::sSystemVector.push_back(fresh);
    EXPECT(!controller->hasGamelistView(fresh));
}

TEST_CASE(reloadAllClearsPreviousAndSkipViews)
{
    ScopedState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-reload-all-views"};
    const fs::path roms {temp.path() / "roms"};
    SystemData* first {makeSystem("first", roms)};
    SystemData* second {makeSystem("second", roms)};
    SystemData* third {makeSystem("third", roms)};
    SystemData::sSystemVector.push_back(first);
    SystemData::sSystemVector.push_back(second);
    SystemData::sSystemVector.push_back(third);

    ViewController* controller {ViewController::getInstance()};
    EXPECT(ViewController::hasInstance());
    if (controller == nullptr)
        return;

    std::shared_ptr<GamelistView> currentView {controller->getGamelistView(first)};
    std::shared_ptr<GamelistView> previousView {controller->getGamelistView(second)};
    std::shared_ptr<GamelistView> skipView {controller->getGamelistView(third)};
    EXPECT(currentView != nullptr);
    EXPECT(previousView != nullptr);
    EXPECT(skipView != nullptr);

#if defined(ES_DE_VIEWCONTROLLER_TEST_ACCESS)
    std::weak_ptr<GamelistView> weakPrevious {previousView};
    std::weak_ptr<GamelistView> weakSkip {skipView};
    ViewControllerTestAccess::Access::setViews(*controller, currentView, previousView, skipView);
    EXPECT(ViewControllerTestAccess::Access::hasPreviousView(*controller));
    EXPECT(ViewControllerTestAccess::Access::hasSkipView(*controller));
    currentView.reset();
    previousView.reset();
    skipView.reset();

    ViewControllerTestAccess::Access::setViewingState(*controller,
                                                      ViewController::ViewMode::GAMELIST, first);
    ViewControllerTestAccess::Access::setReloadAllWindowGuardBypassed(true);
    controller->reloadAll();
    ViewControllerTestAccess::Access::setReloadAllWindowGuardBypassed(false);
    const bool previousCleared {!ViewControllerTestAccess::Access::hasPreviousView(*controller)};
    const bool skipCleared {!ViewControllerTestAccess::Access::hasSkipView(*controller)};
    const bool previousReleased {weakPrevious.expired()};
    const bool skipReleased {weakSkip.expired()};
    ViewControllerTestAccess::Access::resetAfterReloadAll(*controller);
    EXPECT(previousCleared);
    EXPECT(skipCleared);
    EXPECT(previousReleased);
    EXPECT(skipReleased);
#else
#error "ES_DE_VIEWCONTROLLER_TEST_ACCESS must be defined for the es-app-tests target"
#endif
}

TEST_CASE(deinitEvictsCollectionViewsAndSurvivesHeapReuse)
{
    ScopedState state;
    ScopedCollectionState collectionState {"fixture"};
    Settings::getInstance()->setString("CollectionSystemsAuto", "all,favorites,recent");
    Settings::getInstance()->setString("CollectionSystemsCustom", "fixture");
    Settings::getInstance()->setString("CollectionCustomGrouping", "never");

    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-deinit-collections"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "snes" / "game.sfc", "rom");
    writeSingleSystemXml(roms, "snes");
    writeFile(collectionState.customCollectionFile, "");

    SystemData::loadConfig();
    EXPECT(SystemData::sSystemVector.size() > 0);

    CollectionSystemsManager* manager {CollectionSystemsManager::getInstance()};
    const auto& customCollections {manager->getCustomCollectionSystems()};
    auto customIt {customCollections.find("fixture")};
    EXPECT(customIt != customCollections.cend());
    SystemData* customSystem {customIt != customCollections.cend() ? customIt->second.system :
                                                                     nullptr};
    SystemData* bundle {manager->getCustomCollectionsBundle()};
    const auto& autoCollections {manager->getAutoCollectionSystems()};
    EXPECT(customSystem != nullptr);
    EXPECT(bundle != nullptr);
    EXPECT(!autoCollections.empty());

    std::vector<SystemData*> collectionSystems;
    if (customSystem != nullptr)
        collectionSystems.push_back(customSystem);
    if (bundle != nullptr)
        collectionSystems.push_back(bundle);
    for (const auto& entry : autoCollections) {
        if (entry.second.system != nullptr)
            collectionSystems.push_back(entry.second.system);
    }
    EXPECT(collectionSystems.size() >= 5);

    ViewController* controller {ViewController::getInstance()};
    EXPECT(ViewController::hasInstance());
    if (controller == nullptr)
        return;

    std::vector<std::weak_ptr<GamelistView>> weakViews;
    std::vector<uintptr_t> deletedAddresses;
    for (SystemData* system : collectionSystems) {
        std::shared_ptr<GamelistView> view {controller->getGamelistView(system)};
        EXPECT(view != nullptr);
        EXPECT(controller->hasGamelistView(system));
        weakViews.emplace_back(view);
        deletedAddresses.push_back(reinterpret_cast<uintptr_t>(system));
    }

    // Move base systems out of the displayed list so deinit skips
    // removeCollectionsFromDisplayedSystems() and each collection container's eviction is
    // exercised by deinit() itself.
    for (SystemData* system : SystemData::sSystemVector) {
        if (system != nullptr && !system->isCollection())
            SystemData::sHiddenGameSystems.push_back(system);
    }
    SystemData::sSystemVector.clear();

    manager->deinit(false);

    bool allEvicted {true};
    for (uintptr_t address : deletedAddresses) {
        SystemData* key {reinterpret_cast<SystemData*>(address)};
        if (controller->hasGamelistView(key))
            allEvicted = false;
    }
    bool allViewsReleased {true};
    for (const auto& weakView : weakViews) {
        if (!weakView.expired())
            allViewsReleased = false;
    }
    EXPECT(allEvicted);
    EXPECT(allViewsReleased);

    // Allocate fresh systems; if the allocator hands back a deleted address, the new system must
    // not match any stale map entry.
    SystemEnvironmentData sharedEnv;
    SystemData* reusedSystem {nullptr};
    std::vector<SystemData*> freshSystems;
    for (int index {0}; index < 64; ++index) {
        const std::string name {"fresh" + std::to_string(index)};
        SystemData* candidate {new SystemData(name, name, name, &sharedEnv, "snes", true, false)};
        freshSystems.push_back(candidate);
        const uintptr_t address {reinterpret_cast<uintptr_t>(candidate)};
        if (std::find(deletedAddresses.cbegin(), deletedAddresses.cend(), address) !=
            deletedAddresses.cend())
            reusedSystem = candidate;
    }
    SystemData* freshSystem {reusedSystem != nullptr ? reusedSystem : freshSystems.front()};
    EXPECT(!controller->hasGamelistView(freshSystem));
    std::shared_ptr<GamelistView> freshView {controller->getGamelistView(freshSystem)};
    EXPECT(freshView != nullptr);
    EXPECT(controller->hasGamelistView(freshSystem));
    for (SystemData* allocated : freshSystems) {
        controller->removeGamelistView(allocated);
        delete allocated;
    }
}

TEST_CASE(deinitWithoutViewControllerDoesNotConstructOne)
{
#if defined(__linux__) || defined(__APPLE__)
    if (!isChildProcessFor("deinitWithoutViewControllerDoesNotConstructOne"))
        return;

    ScopedState state;
    ScopedCollectionState collectionState {"fixture"};
    Settings::getInstance()->setString("CollectionSystemsAuto", "all,favorites,recent");
    Settings::getInstance()->setString("CollectionSystemsCustom", "fixture");
    Settings::getInstance()->setString("CollectionCustomGrouping", "never");

    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-deinit-no-vc"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "snes" / "game.sfc", "rom");
    writeSingleSystemXml(roms, "snes");
    writeFile(collectionState.customCollectionFile, "");

    SystemData::loadConfig();
    EXPECT(!SystemData::sSystemVector.empty());
    EXPECT(!ViewController::hasInstance());

    CollectionSystemsManager::getInstance()->deinit(false);
    EXPECT(!ViewController::hasInstance());

    SystemData::deleteSystems();
    EXPECT(!ViewController::hasInstance());
#else
#endif
}
