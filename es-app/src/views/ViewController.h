//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ViewController.h
//
//  Handles overall system navigation including animations and transitions.
//  Creates the gamelist views and handles refresh and reloads of these when needed
//  (for example when metadata has been changed or when a list sorting has taken place).
//  Initiates the launching of games, calling FileData to do the actual launch.
//  Displays a dialog when there are no games found on startup.
//

#ifndef ES_APP_VIEWS_VIEW_CONTROLLER_H
#define ES_APP_VIEWS_VIEW_CONTROLLER_H

#include "FileData.h"
#include "GuiComponent.h"
#include "guis/GuiMsgBox.h"
#include "renderers/Renderer.h"
#include "utils/StringUtil.h"

#include <vector>

class GamelistView;
class SystemData;
class SystemView;

#if defined(ES_DE_VIEWCONTROLLER_TEST_ACCESS)
namespace ViewControllerTestAccess
{
    class Access;
}
#endif

// Handles transitions between views, e.g. from system to system and from gamelist to gamelist.
// Also sets up the initial gamelists and refreshes and reloads them as required.
class ViewController : public GuiComponent
{
public:
    static ViewController* getInstance();
    static bool hasInstance();

    // These functions are called from main().
    void setMenuColors();
    void migratedAppDataFilesDialog();
    void unsafeUpgradeDialog();
    void invalidSystemsFileDialog();
    void noGamesDialog();
    void invalidAlternativeEmulatorDialog();
    // Profile mode only: the personal state could not be resolved, so the library is not shown.
    void profileUnresolvedDialog();
    void updateAvailableDialog();

    // Try to completely populate the GamelistView map.
    // Caches things so there's no pauses during transitions.
    void preload();

    // Launch a game with a specific launch preset, used by GuiLaunchPresets.
    void launchGameWithPreset(FileData* game, const std::string& label);
    // Launch a game with an explicit integrated preset or edited ad-hoc selection.
    void launchGameWithSelection(FileData* game, const FileData::LaunchSelection& selection);

    // If a basic view detected a metadata change, it can request to recreate
    // the current gamelist view (as it may change to be detailed).
    void reloadGamelistView(GamelistView* gamelist, bool reloadTheme = false);
    void reloadGamelistView(SystemData* system, bool reloadTheme = false)
    {
        reloadGamelistView(getGamelistView(system).get(), reloadTheme);
    }
    // Reload everything with a theme, used when the "Theme" setting changes.
    void reloadAll();

    // Recomputes the cached ad-hoc gamelist markers without touching rendering.
    void refreshAdHocMarkers();
    // Refreshes the source system and collection views after an ad-hoc default changed.
    void refreshAdHocGameViews(FileData* game);

    // On window size changes we need to deinit/init the application, reload the systems etc.
    void setWindowSizeChanged(const int width, const int height);
    void checkWindowSizeChanged();

    // Rescan the ROM directory for any changes to games and systems.
    void rescanROMDirectory();

    // Navigation.
    void goToNextGamelist();
    void goToPrevGamelist();
    void goToGamelist(SystemData* system);
    void goToSystemView(SystemData* system, bool playTransition);
    void goToSystem(SystemData* system, bool animate);
    void goToStart(bool playTransition);
    void ReloadAndGoToStart();

    // Functions to make the GUI behave properly.
    bool isCameraMoving();
    void cancelViewTransitions();
    void stopScrolling();
    void resetCamera()
    {
        if (mCurrentView != nullptr) {
            mCamera[3].x = -mCurrentView->getPosition().x;
            mCamera[3].y = -mCurrentView->getPosition().y;
        }
    }

    // Basic video controls.
    // The chooser and the onboarding wizard run before ViewController owns a view, and the
    // screensaver still has to start and stop there.
    void startViewVideos() override
    {
        if (mCurrentView != nullptr)
            mCurrentView->startViewVideos();
    }
    void stopViewVideos() override
    {
        if (mCurrentView != nullptr)
            mCurrentView->stopViewVideos();
    }
    void pauseViewVideos() override
    {
        if (mCurrentView != nullptr)
            mCurrentView->pauseViewVideos();
    }
    void muteViewVideos() override
    {
        if (mCurrentView != nullptr)
            mCurrentView->muteViewVideos();
    }
    void resetViewVideosTimer() override
    {
        if (mCurrentView != nullptr)
            mCurrentView->resetViewVideosTimer();
    }

    void onFileChanged(FileData* file, bool reloadGamelist);
    void triggerGameLaunch(FileData* game) { mGameToLaunch = game; };
    const bool getGameLaunchTriggered() { return (mGameToLaunch != nullptr); }

    bool input(InputConfig* config, Input input) override;
    void update(int deltaTime) override;
    void render(const glm::mat4& parentTrans) override;

    enum class ViewMode {
        NOTHING,
        SYSTEM_SELECT,
        GAMELIST
    };

    struct State {
        ViewMode viewing;
        ViewMode previouslyViewed;

        SystemData* getSystem() const
        {
            assert(viewing == ViewMode::GAMELIST || viewing == ViewMode::SYSTEM_SELECT);
            return system;
        }

    private:
        friend ViewController;
#if defined(ES_DE_VIEWCONTROLLER_TEST_ACCESS)
        friend class ViewControllerTestAccess::Access;
#endif
        SystemData* system;
    };

    const State& getState() const { return mState; }

    std::vector<HelpPrompt> getHelpPrompts() override;

    void setHelpComponentsVisibility(const bool state) override
    {
        if (mCurrentView != nullptr)
            mCurrentView->setHelpComponentsVisibility(state);
    }

    std::shared_ptr<GamelistView> getGamelistView(SystemData* system);
    bool hasGamelistView(SystemData* system) const;
    std::shared_ptr<SystemView> getSystemListView();
    void removeGamelistView(SystemData* system);

    // Font Awesome and NotoEmoji symbols.
#if defined(_MSC_VER) // MSVC compiler.
    static inline const std::string ARROW_LEFT_CHAR {Utils::String::wideStringToString(L"\uf104")};
    static inline const std::string ARROW_RIGHT_CHAR {Utils::String::wideStringToString(L"\uf105")};
    static inline const std::string BRANCH_CHAR {Utils::String::wideStringToString(L"\uf18c")};
    static inline const std::string CONTROLLER_CHAR {Utils::String::wideStringToString(L"\uf11b")};
    static inline const std::string CROSSEDCIRCLE_CHAR {
        Utils::String::wideStringToString(L"\uf05e")};
    static inline const std::string DISC_CHAR {Utils::String::wideStringToString(L"\U0001F4BF")};
    static inline const std::string EXCLAMATION_CHAR {Utils::String::wideStringToString(L"\uf06a")};
    static inline const std::string FAVORITE_CHAR {Utils::String::wideStringToString(L"\uf005")};
    static inline const std::string FILTER_CHAR {Utils::String::wideStringToString(L"\uf0b0")};
    static inline const std::string FOLDER_CHAR {Utils::String::wideStringToString(L"\uf07C")};
    static inline const std::string FOLDERLINK_CHAR {Utils::String::wideStringToString(L"\uf090")};
    static inline const std::string GEAR_CHAR {Utils::String::wideStringToString(L"\uf013")};
    static inline const std::string KEYBOARD_CHAR {Utils::String::wideStringToString(L"\uf11c")};
    static inline const std::string SHIELD_CHAR {Utils::String::wideStringToString(L"\uf132")};
    static inline const std::string TICKMARK_CHAR {Utils::String::wideStringToString(L"\uf14A")};
    static inline const std::string USER_CHAR {Utils::String::wideStringToString(L"\uf007")};
#else
    static inline const std::string ARROW_LEFT_CHAR {"\uf104"};
    static inline const std::string ARROW_RIGHT_CHAR {"\uf105"};
    static inline const std::string BRANCH_CHAR {"\uf18c"};
    static inline const std::string CONTROLLER_CHAR {"\uf11b"};
    static inline const std::string CROSSEDCIRCLE_CHAR {"\uf05e"};
    static inline const std::string DISC_CHAR {"\U0001F4BF"};
    static inline const std::string EXCLAMATION_CHAR {"\uf06a"};
    static inline const std::string FAVORITE_CHAR {"\uf005"};
    static inline const std::string FILTER_CHAR {"\uf0b0"};
    static inline const std::string FOLDER_CHAR {"\uf07C"};
    static inline const std::string FOLDERLINK_CHAR {"\uf090"};
    static inline const std::string GEAR_CHAR {"\uf013"};
    static inline const std::string KEYBOARD_CHAR {"\uf11c"};
    static inline const std::string SHIELD_CHAR {"\uf132"};
    static inline const std::string TICKMARK_CHAR {"\uf14a"};
    static inline const std::string USER_CHAR {"\uf007"};
#endif

private:
#if defined(ES_DE_VIEWCONTROLLER_TEST_ACCESS)
    friend class ViewControllerTestAccess::Access;
    static inline bool sTestReloadAllWithoutWindow {false};
#endif
    ViewController() noexcept;
    ~ViewController();

    void launch(FileData* game);
    void launchGameWithOverrides(FileData* game,
                                 const std::string& label,
                                 const FileData::LaunchSelection* selection);
    void doLaunch(FileData* game,
                  const std::string& label,
                  const FileData::LaunchSelection* selection = nullptr);
    void presentLaunchOutcome(FileData* game, const LaunchPresets::LaunchOutcome& outcome);
    void cancelSplashLaunch();

    Renderer* mRenderer;
    std::string mNoGamesErrorMessage;
    std::string mRomDirectory;
    GuiMsgBox* mNoGamesMessageBox;

    void playViewTransition(ViewTransition transitionType, bool instant = false);
    int getSystemId(SystemData* system);
    // Restore view position if it was moved during wrap around.
    void restoreViewPosition();

    std::shared_ptr<GuiComponent> mCurrentView;
    std::shared_ptr<GuiComponent> mPreviousView;
    std::shared_ptr<GuiComponent> mSkipView;
    std::map<SystemData*, std::shared_ptr<GamelistView>> mGamelistViews;
    std::shared_ptr<SystemView> mSystemListView;
    ViewTransitionAnimation mLastTransitionAnim;

    FileData* mGameToLaunch;
    FileData* mSplashGame {nullptr};
    int mSplashTimer {0};
    int mSplashDuration {0};
    bool mSplashActive {false};
    State mState;

    glm::mat4 mCamera;
    bool mSystemViewTransition;
    bool mWrappedViews;
    float mWrapPreviousPositionX;
    float mFadeOpacity;
    bool mCancelledTransition; // Needed only for the Fade transition style.
    bool mNextSystem;
    int mWindowChangedWidth;
    int mWindowChangedHeight;
};

#endif // ES_APP_VIEWS_VIEW_CONTROLLER_H
