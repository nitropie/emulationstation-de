//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ViewControllerLifecycleTests.cpp
//
//  Tests for ViewController instance tracking and SystemData view eviction.
//

#include "TestEnvironment.h"
#include "TestHarness.h"

#include "Settings.h"
#include "SystemData.h"
#include "ThemeData.h"
#include "utils/FileSystemUtil.h"
#include "views/GamelistView.h"
#include "views/ViewController.h"

#include "ProfileDatabaseTestSupport.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>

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
#endif
} // namespace

TEST_CASE(deleteSystemsWithoutViewControllerDoesNotConstructOne)
{
#if defined(__linux__) || defined(__APPLE__)
    if (std::getenv("ES_DE_VIEWCONTROLLER_CHILD") == nullptr) {
        const std::string path {currentExecutablePath()};
        EXPECT(!path.empty());
        if (path.empty())
            return;

        const pid_t pid {fork()};
        EXPECT(pid >= 0);
        if (pid < 0)
            return;
        if (pid == 0) {
            setenv("ES_DE_VIEWCONTROLLER_CHILD", "1", 1);
            setenv("ES_DE_TEST_CASE", "deleteSystemsWithoutViewControllerDoesNotConstructOne", 1);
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
        return;
    }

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
