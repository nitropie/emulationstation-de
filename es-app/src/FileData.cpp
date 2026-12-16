//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  FileData.cpp
//
//  Provides game file data structures and functions to access and sort this information.
//  Also provides functions to look up paths to media files and for launching games
//  (launching initiated in ViewController).
//

#include "FileData.h"

#include "AudioManager.h"
#include "CollectionSystemsManager.h"
#include "FileFilterIndex.h"
#include "FileSorts.h"
#include "Log.h"
#include "MameNames.h"
#include "Scripting.h"
#include "SystemData.h"
#include "SystemStatus.h"
#include "UIModeController.h"
#include "Window.h"
#include "utils/FileSystemUtil.h"
#include "utils/PlatformUtil.h"
#include "utils/TimeUtil.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiOptionEditor.h"
#include "views/GamelistView.h"
#include "views/ViewController.h"

#include "profiles/ConfiguratorClient.h"
#include "profiles/DeviceLaunchPresets.h"
#include "profiles/IntegratedLaunch.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/ProfileRecordKey.h"
#include "profiles/SessionAction.h"

#include "rapidjson/document.h"

#include <fstream>
#include <iterator>
#include <algorithm>

#if defined(__ANDROID__)
#include "utils/PlatformUtilAndroid.h"
#endif

#include <assert.h>
#include <regex>

namespace
{
    const FileDataDetail::LaunchTestHooks* sLaunchTestHooks {nullptr};

    void swapLaunchBuffers()
    {
        if (sLaunchTestHooks != nullptr && sLaunchTestHooks->swapBuffers) {
            sLaunchTestHooks->swapBuffers();
            return;
        }
        Renderer::getInstance()->swapBuffers();
    }

    void updateLaunchPlayMetadata(FileData& game)
    {
        if (sLaunchTestHooks != nullptr && sLaunchTestHooks->updatePlayMetadata) {
            sLaunchTestHooks->updatePlayMetadata();
            return;
        }
        game.setPlayMetadata(false);
    }

#if defined(DEINIT_ON_LAUNCH)
    void deinitDisplayForLaunch(Window* window)
    {
        if (sLaunchTestHooks != nullptr && sLaunchTestHooks->audioDeinit)
            sLaunchTestHooks->audioDeinit();
        else
            AudioManager::getInstance().deinit();

        if (sLaunchTestHooks != nullptr && sLaunchTestHooks->windowDeinit)
            sLaunchTestHooks->windowDeinit();
        else
            window->deinit();
    }

    void initDisplayAfterLaunch(Window* window)
    {
        if (sLaunchTestHooks != nullptr && sLaunchTestHooks->audioInit)
            sLaunchTestHooks->audioInit();
        else
            AudioManager::getInstance().init();

        if (sLaunchTestHooks != nullptr && sLaunchTestHooks->windowInit)
            sLaunchTestHooks->windowInit();
        else
            window->init();
    }

    int launchGameWithDisplayHandoff(Window* window,
                                     const bool integratedLaunch,
                                     const std::string& command,
                                     const std::string& startDirectory,
                                     std::string& stderrOutput)
    {
        deinitDisplayForLaunch(window);
        int returnValue {0};
        if (integratedLaunch) {
            returnValue =
                Utils::Platform::launchGameUnixCaptured(command, startDirectory, stderrOutput);
        }
        else {
            returnValue = Utils::Platform::launchGameUnix(command, startDirectory, false);
        }
        initDisplayAfterLaunch(window);
        return returnValue;
    }
#endif
} // namespace

void FileDataDetail::setLaunchTestHooks(const LaunchTestHooks* hooks)
{
    sLaunchTestHooks = hooks;
}

std::string FileDataDetail::substituteFileVariables(const std::string& command,
                                                    const std::string& rom,
                                                    const std::string& baseName,
                                                    const std::string& fileName,
                                                    const bool escapeNames)
{
    std::string expanded {command};

    expanded = Utils::String::replace(expanded, "%ROM%", rom);
    expanded = Utils::String::replace(
        expanded, "%BASENAME%",
        escapeNames ? Utils::FileSystem::getEscapedPath(baseName) : baseName);
    expanded = Utils::String::replace(
        expanded, "%FILENAME%",
        escapeNames ? Utils::FileSystem::getEscapedPath(fileName) : fileName);

    return expanded;
}

std::string FileDataDetail::substituteGameDirectoryVariables(const std::string& command,
                                                             const std::string& gameDirectory,
                                                             const bool windowsSeparators)
{
    std::string expanded {command};
    const std::string escapedDirectory {Utils::FileSystem::getEscapedPath(gameDirectory)};
    const std::string rawDirectory {
        windowsSeparators ? Utils::String::replace(gameDirectory, "/", "\\") : gameDirectory};

    expanded = Utils::String::replace(expanded, "%GAMEDIR%", escapedDirectory);
    expanded = Utils::String::replace(expanded, "%GAMEDIRRAW%", rawDirectory);

    return expanded;
}

FileData::FileData(FileType type,
                   const std::string& path,
                   SystemEnvironmentData* envData,
                   SystemData* system)
    : metadata {type == GAME ? GAME_METADATA : FOLDER_METADATA}
    , mSourceFileData {nullptr}
    , mParent {nullptr}
    , mType {type}
    , mPath {path}
    , mIsDirectory {Utils::FileSystem::isDirectory(path)}
    , mEnvData {envData}
    , mSystem {system}
    , mOnlyFolders {false}
    , mHasFolders {false}
    , mUpdateChildrenLastPlayed {false}
    , mUpdateChildrenMostPlayed {false}
    , mDeletionFlag {false}
    , mNoLoad {false}
{
    // Metadata needs at least a name field (since that's what getName() will return).
    if ((system->hasPlatformId(PlatformIds::ARCADE) ||
         system->hasPlatformId(PlatformIds::SNK_NEO_GEO)) &&
        metadata.getType() != FOLDER_METADATA) {
        // If it's a MAME or Neo Geo game, expand the game name accordingly.
        metadata.set("name", MameNames::getInstance().getCleanName(getCleanName()));
    }
    else {
        // A folder keeps its whole name, a game the stem of its file name, including a directory
        // that is interpreted as a file.
        if (metadata.getType() == FOLDER_METADATA)
            metadata.set("name", Utils::FileSystem::getFileName(mPath));
        else
            metadata.set("name", Utils::FileSystem::getStem(mPath));
    }

    mSystemName = system->getName();
    metadata.resetChangedFlag();
}

FileData::~FileData()
{
    while (mChildren.size() > 0)
        delete (mChildren.front());

    if (mParent)
        mParent->removeChild(this);
}

const std::string& FileData::getSortName()
{
    if (mSystem->isCustomCollection() && mType == GAME) {
        if (!metadata.get("collectionsortname").empty())
            return metadata.get("collectionsortname");
        else if (!metadata.get("sortname").empty())
            return metadata.get("sortname");
        else
            return metadata.get("name");
    }

    if (metadata.get("sortname").empty())
        return metadata.get("name");
    else
        return metadata.get("sortname");
}

std::string FileData::profileGameKey()
{
    FileData* source {getSourceFileData()};
    if (source == nullptr)
        return {};
    SystemData* gameSystem {source->mSystem};
    SystemEnvironmentData* envData {source->mEnvData};
    const std::string systemName {gameSystem != nullptr ? gameSystem->getName() : std::string {}};
    const auto key {ProfileRecordKey::fromRootPath(
        systemName, ProfileRecordType::game, envData != nullptr ? envData->mStartPath : "",
        source->mPath)};
    if (key)
        return key->path();
    std::string relative {source->mPath};
    if (envData != nullptr && !envData->mStartPath.empty() &&
        relative.rfind(envData->mStartPath, 0) == 0)
        relative = relative.substr(envData->mStartPath.size());
    while (!relative.empty() && relative.front() == '/')
        relative.erase(relative.begin());
    return relative;
}

bool FileData::hasActiveAdHocConfiguration()
{
    FileData* source {getSourceFileData()};
    if (source == nullptr || source->getType() != GAME)
        return false;
    SystemData* gameSystem {source->getSystem()};
    SystemEnvironmentData* envData {source->getSystemEnvData()};
    if (gameSystem == nullptr || envData == nullptr)
        return false;
    const std::string systemName {gameSystem->getName()};
    const LaunchCommand* integrated {nullptr};
    for (const LaunchCommand& command : envData->mLaunchCommands) {
        if (command.integrated && (command.system.empty() || command.system == systemName)) {
            integrated = &command;
            break;
        }
    }
    if (integrated == nullptr)
        return false;
    ProfilePresets::Store* store {ProfileMode::presetStore()};
    if (store == nullptr)
        return false;
    const std::string gameKey {source->profileGameKey()};
    if (gameKey.empty())
        return false;
    return LaunchPresets::isAdHocConfigurationEffective(store, integrated->command, systemName,
                                                        gameKey);
}

std::string FileData::getGamelistName()
{
    return LaunchPresets::gamelistDisplayName(metadata.get("name"),
                                              hasActiveAdHocConfiguration());
}

const bool FileData::getFavorite()
{
    if (metadata.get("favorite") == "true")
        return true;
    else
        return false;
}

const bool FileData::getKidgame()
{
    if (metadata.get("kidgame") == "true")
        return true;
    else
        return false;
}

const bool FileData::getHidden()
{
    if (metadata.get("hidden") == "true")
        return true;
    else
        return false;
}

const bool FileData::getCountAsGame()
{
    if (metadata.get("nogamecount") == "true")
        return false;
    else
        return true;
}

const bool FileData::getExcludeFromScraper()
{
    if (metadata.get("nomultiscrape") == "true")
        return true;
    else
        return false;
}

void FileData::setPlayMetadata(const bool writeMetadata)
{
    FileData* gameToUpdate {getSourceFileData()};
    gameToUpdate->metadata.set("lastplayed", Utils::Time::DateTime(Utils::Time::now()));

    // If the cursor is on a folder then a folder link must have been configured, so set the
    // lastplayed timestamp for this folder to the same as the launched game.
    FileData* cursor {
        ViewController::getInstance()->getGamelistView(gameToUpdate->getSystem())->getCursor()};
    if (cursor->getType() == FOLDER)
        cursor->metadata.set("lastplayed", gameToUpdate->metadata.get("lastplayed"));

    // If the parent is a folder and it's not the root of the system, then update its lastplayed
    // timestamp to the same time as the game that was just launched.
    if (gameToUpdate->getParent()->getType() == FOLDER &&
        gameToUpdate->getParent()->getName() != gameToUpdate->getSystem()->getFullName()) {
        gameToUpdate->getParent()->metadata.set("lastplayed",
                                                gameToUpdate->metadata.get("lastplayed"));
    }

    const int startTime {Settings::getInstance()->getInt("GameLaunchTime")};

    if (startTime != 0 && Settings::getInstance()->getInt("MaxPlayTimeTracking") != 0) {
        Settings::getInstance()->setInt("GameLaunchTime", 0);
        int prevPlayTime {gameToUpdate->metadata.getInt("playtime")};

        if (prevPlayTime < 0)
            prevPlayTime = 0;

        const int endTime {static_cast<int>(Utils::Time::DateTime(Utils::Time::now()).getTime())};
        int playTime {endTime - startTime};

        if (playTime < 0)
            playTime = 0;

        const int maxPlayTimeTracking {
            glm::clamp(Settings::getInstance()->getInt("MaxPlayTimeTracking"), 0, 24) * 3600};

        if (maxPlayTimeTracking != 24 * 3600 && playTime > maxPlayTimeTracking) {
            LOG(LogDebug) << "FileData::setPlayMetadata(): Play time was " << playTime
                          << " seconds which exceeds the MaxPlayTimeTracking value of "
                          << maxPlayTimeTracking << ", not updating game metadata";
        }
        else {
            LOG(LogDebug) << "FileData::setPlayMetadata(): Play time was " << playTime
                          << " seconds";

            gameToUpdate->metadata.set(
                "playtime", std::to_string(static_cast<long long>(prevPlayTime + playTime)));
        }
    }
    else {
        LOG(LogDebug) << "FileData::setPlayMetadata(): Play time tracking disabled, not updating "
                         "game metadata";
    }

    if (writeMetadata) {
        CollectionSystemsManager::getInstance()->refreshCollectionSystems(gameToUpdate);
        gameToUpdate->mSystem->onMetaDataSavePoint();
    }
}

const std::string FileData::getPlayTimeString(const std::string& playTimeSeconds)
{
    int playTimeValue {0};

    try {
        if (playTimeSeconds != "") {
            playTimeValue = std::stoi(playTimeSeconds);

            if (playTimeValue < 0)
                playTimeValue = 0;
        }
    }
    catch (...) {
        playTimeValue = 0;
    }

    std::string timeString;
    std::tm time {};

    time.tm_hour = playTimeValue / 3600;
    time.tm_min = (playTimeValue % 3600) / 60;
    time.tm_sec = playTimeValue % 60;

    // The logic is that anything from 1 to 119 seconds will be displayed as "1 minute" and
    // everything from 2 to 119 minutes will be displayed as the number of minutes, such as
    // "94 minutes". Everything from 120 minutes and upwards will be displayed as hours, with
    // fractional values if applicable, such as "12.7 hours". The first six minutes of each
    // hour will lead to the decimal being omitted, such as "79 hours". This way of presenting
    // the play time is mimicking exactly how Steam does it.

    if (time.tm_hour == 0 && time.tm_min == 0 && time.tm_sec == 0) {
        timeString = _p("theme", "unknown");
    }
    else if (time.tm_hour == 0 && time.tm_min == 0 && time.tm_sec > 0) {
        timeString = Utils::String::format(_np("theme", "%i minute", "%i minutes", 1), 1);
    }
    else if (time.tm_hour < 2) {
        int minutes {(time.tm_hour * 60) + time.tm_min};
        timeString =
            Utils::String::format(_np("theme", "%i minute", "%i minutes", minutes), minutes);
    }
    else {
        const std::string hours {std::to_string(time.tm_hour)};
        timeString =
            Utils::String::format(_np("theme", "%i hour", "%i hours", time.tm_hour), time.tm_hour);
        if (time.tm_min >= 6) {
            int fractional {time.tm_min / 6};
            timeString =
                Utils::String::replace(timeString, hours, hours + "." + std::to_string(fractional));
        }
    }

    return timeString;
}

const std::vector<FileData*> FileData::getChildrenRecursive() const
{
    std::vector<FileData*> childrenRecursive;

    for (auto it = mChildrenByFilename.cbegin(); it != mChildrenByFilename.cend(); ++it) {
        childrenRecursive.emplace_back((*it).second);
        // Recurse through any subdirectories.
        if ((*it).second->getType() == FOLDER) {
            std::vector<FileData*> childrenSubdirectory {(*it).second->getChildrenRecursive()};
            childrenRecursive.insert(childrenRecursive.end(), childrenSubdirectory.begin(),
                                     childrenSubdirectory.end());
        }
    }

    return childrenRecursive;
}

const std::string FileData::getROMDirectory()
{
#if defined(__ANDROID__)
    return AndroidVariables::sROMDirectory;
#elif defined(__IOS__)
    std::string dir {Utils::FileSystem::getHomePath() + "/Documents/ROMs"};
    return dir;
#endif

    const std::string& romDirSetting {Settings::getInstance()->getString("ROMDirectory")};
    std::string romDirPath;

    if (romDirSetting == "") {
        romDirPath = Utils::FileSystem::getHomePath() + "/ROMs/";
    }
    else {
        romDirPath = romDirSetting;
        // Expand home path if ~ is used.
        romDirPath = Utils::FileSystem::expandHomePath(romDirPath);

#if defined(_WIN64)
        if (romDirPath.back() != '\\')
            romDirPath = romDirPath + "\\";
#else
        if (romDirPath.back() != '/')
            romDirPath = romDirPath + "/";
#endif
    }

    // If %ESPATH% is used for the ROM path configuration, then expand it to the binary
    // directory of ES-DE.
    romDirPath = Utils::String::replace(romDirPath, "%ESPATH%", Utils::FileSystem::getExePath());

    return romDirPath;
}

const std::string FileData::getMediaDirectory()
{
#if defined(__IOS__)
    return Utils::FileSystem::getAppDataDirectory() + "/downloaded_media/";
#endif

    const std::string& mediaDirSetting {Settings::getInstance()->getString("MediaDirectory")};
    std::string mediaDirPath;

    if (mediaDirSetting.empty()) {
        mediaDirPath = Utils::FileSystem::getAppDataDirectory() + "/downloaded_media/";
    }
    else {
        mediaDirPath = mediaDirSetting;
        // Expand home path if ~ is used.
        mediaDirPath = Utils::FileSystem::expandHomePath(mediaDirPath);

        // If %ESPATH% is used for the media directory configuration, then expand it to the
        // binary directory of ES-DE.
        mediaDirPath =
            Utils::String::replace(mediaDirPath, "%ESPATH%", Utils::FileSystem::getExePath());

        if (mediaDirPath.back() != '/')
            mediaDirPath = mediaDirPath + "/";
    }

    return mediaDirPath;
}

const std::string FileData::findMediaFile(const std::string& subdirectory,
                                          const std::vector<std::string>& extensions) const
{
    std::string subFolders;

    // Extract the subfolders of the game file below the system root. A directory boundary is
    // required, so a sibling such as a start path prefix match does not contribute anything.
    if (mEnvData->mStartPath != "") {
        bool contains {false};
        const std::string relative {Utils::FileSystem::removeCommonPath(
            Utils::FileSystem::getParent(mPath), mEnvData->mStartPath, contains)};

        if (contains)
            subFolders = "/" + relative;
    }

    const std::string tempPath {getMediaDirectory() + mSystemName + "/" + subdirectory +
                                subFolders + "/" + getDisplayName()};

    // Look for media in the media directory.
    for (const std::string& extension : extensions) {
        const std::string mediaPath {tempPath + extension};
        if (Utils::FileSystem::exists(mediaPath))
            return mediaPath;
    }

    return "";
}

const std::string FileData::getMediafilePath(const std::string& subdirectory) const
{
    return findMediaFile(subdirectory, sImageExtensions);
}

const std::string FileData::getImagePath() const
{
    // Look for a mix image (a combination of screenshot, 2D/3D box and marquee).
    std::string image {getMediafilePath("miximages")};

    if (image != "")
        return image;

    // If no mix image was found, try screenshot instead.
    image = getMediafilePath("screenshots");
    if (image != "")
        return image;

    // If no screenshot image was found, try title screen instead.
    image = getMediafilePath("titlescreens");
    if (image != "")
        return image;

    // If no screenshot was found either, try cover.
    return getMediafilePath("covers");
}

const std::string FileData::get3DBoxPath() const
{
    // Return path to the 3D box image.
    return getMediafilePath("3dboxes");
}

const std::string FileData::getBackCoverPath() const
{
    // Return path to the box back cover image.
    return getMediafilePath("backcovers");
}

const std::string FileData::getCoverPath() const
{
    // Return path to the box cover image.
    return getMediafilePath("covers");
}

const std::string FileData::getFanArtPath() const
{
    // Return path to the fan art image.
    return getMediafilePath("fanart");
}

const std::string FileData::getMarqueePath() const
{
    // Return path to the marquee image.
    return getMediafilePath("marquees");
}

const std::string FileData::getPhysicalMediaPath() const
{
    // Return path to the physical media image.
    return getMediafilePath("physicalmedia");
}

const std::string FileData::getMiximagePath() const
{
    // Return path to the miximage.
    return getMediafilePath("miximages");
}

const std::string FileData::getScreenshotPath() const
{
    // Return path to the screenshot image.
    return getMediafilePath("screenshots");
}

const std::string FileData::getTitleScreenPath() const
{
    // Return path to the title screen image.
    return getMediafilePath("titlescreens");
}

const std::string FileData::getCustomImagePath() const
{
    // Return path to the custom image.
    return getMediafilePath("custom");
}

const std::string FileData::getVideoPath() const
{
    return findMediaFile("videos", sVideoExtensions);
}

const std::string FileData::getManualPath() const
{
    return findMediaFile("manuals", {".pdf"});
}

const std::vector<FileData*>& FileData::getChildrenListToDisplay()
{
    FileFilterIndex* idx {mSystem->getIndex()};
    if (idx->isFiltered() || UIModeController::getInstance()->isUIModeKid()) {
        mFilteredChildren.clear();
        for (auto it = mChildren.cbegin(); it != mChildren.cend(); ++it) {
            if (idx->showFile((*it))) {
                mFilteredChildren.emplace_back(*it);
            }
        }
        return mFilteredChildren;
    }
    else {
        return mChildren;
    }
}

std::vector<FileData*> FileData::getFilesRecursive(unsigned int typeMask,
                                                   bool displayedOnly,
                                                   bool countAllGames) const
{
    std::vector<FileData*> out;
    FileFilterIndex* idx {mSystem->getIndex()};

    for (auto it = mChildren.cbegin(); it != mChildren.cend(); ++it) {
        if ((*it)->getType() & typeMask) {
            if (!displayedOnly || !idx->isFiltered() || idx->showFile(*it)) {
                if (countAllGames)
                    out.emplace_back(*it);
                else if ((*it)->getCountAsGame())
                    out.emplace_back(*it);
            }
        }
        if ((*it)->getChildren().size() > 0) {
            std::vector<FileData*> subChildren {(*it)->getFilesRecursive(typeMask, displayedOnly)};
            if (countAllGames) {
                out.insert(out.cend(), subChildren.cbegin(), subChildren.cend());
            }
            else {
                for (auto it2 = subChildren.cbegin(); it2 != subChildren.cend(); ++it2) {
                    if ((*it2)->getCountAsGame())
                        out.emplace_back(*it2);
                }
            }
        }
    }

    return out;
}

std::vector<FileData*> FileData::getScrapeFilesRecursive(bool includeFolders,
                                                         bool excludeRecursively,
                                                         bool respectExclusions) const
{
    std::vector<FileData*> out;

    for (auto it = mChildren.cbegin(); it != mChildren.cend(); ++it) {
        if (includeFolders && (*it)->getType() == FOLDER) {
            if (!(respectExclusions && (*it)->getExcludeFromScraper()))
                out.emplace_back(*it);
        }
        else if ((*it)->getType() == GAME) {
            if (!(respectExclusions && (*it)->getExcludeFromScraper()))
                out.emplace_back(*it);
        }

        // If the flag has been passed to exclude directories recursively, then skip the entire
        // folder at this point if the folder is marked for scrape exclusion.
        if (excludeRecursively && (*it)->getType() == FOLDER && (*it)->getExcludeFromScraper())
            continue;

        if ((*it)->getChildren().size() > 0) {
            std::vector<FileData*> subChildren {(*it)->getScrapeFilesRecursive(
                includeFolders, excludeRecursively, respectExclusions)};
            out.insert(out.cend(), subChildren.cbegin(), subChildren.cend());
        }
    }

    return out;
}

const bool FileData::isArcadeAsset() const
{
    const std::string& stem {Utils::FileSystem::getStem(mPath)};
    return ((mSystem && (mSystem->hasPlatformId(PlatformIds::ARCADE) ||
                         mSystem->hasPlatformId(PlatformIds::SNK_NEO_GEO))) &&
            (MameNames::getInstance().isBios(stem) || MameNames::getInstance().isDevice(stem)));
}

const bool FileData::isArcadeGame() const
{
    const std::string& stem {Utils::FileSystem::getStem(mPath)};
    return ((mSystem && (mSystem->hasPlatformId(PlatformIds::ARCADE) ||
                         mSystem->hasPlatformId(PlatformIds::SNK_NEO_GEO))) &&
            (!MameNames::getInstance().isBios(stem) && !MameNames::getInstance().isDevice(stem)));
}

void FileData::addChild(FileData* file)
{
    assert(mType == FOLDER);
    if (!mSystem->getFlattenFolders())
        assert(file->getParent() == nullptr);

    const std::string& key {file->getKey()};
    if (mChildrenByFilename.find(key) == mChildrenByFilename.cend()) {
        mChildrenByFilename[key] = file;
        mChildren.emplace_back(file);
        file->mParent = this;
    }
}

void FileData::removeChild(FileData* file)
{
    assert(mType == FOLDER);
    assert(file->getParent() == this);
    mChildrenByFilename.erase(file->getKey());
    for (auto it = mChildren.cbegin(); it != mChildren.cend(); ++it) {
        if (*it == file) {
            file->mParent = nullptr;
            mChildren.erase(it);
            return;
        }
    }

    // File somehow wasn't in our children.
    assert(false);
}

void FileData::sort(ComparisonFunction& comparator,
                    std::pair<unsigned int, unsigned int>& gameCount)
{
    sortImpl(comparator, gameCount, false);
}

void FileData::sortFavoritesOnTop(ComparisonFunction& comparator,
                                  std::pair<unsigned int, unsigned int>& gameCount)
{
    sortImpl(comparator, gameCount, true);
}

void FileData::sortImpl(ComparisonFunction& comparator,
                        std::pair<unsigned int, unsigned int>& gameCount,
                        const bool favoritesOnTop)
{
    mOnlyFolders = true;
    mHasFolders = false;

    const bool foldersOnTop {Settings::getInstance()->getBool("FoldersOnTop")};
    const bool showHiddenGames {Settings::getInstance()->getBool("ShowHiddenGames")};
    const bool isKidMode {UIModeController::getInstance()->isUIModeKid()};
    const bool isGroupedCollection {mSystem->isGroupedCustomCollection()};

    // A hidden game, and a folder whose entries were all hidden, are not sorted. The favourites
    // path also drops an empty folder while hidden games are shown; the other path drops it only
    // together with the hidden entries, and never for a grouped collection.
    const auto isHiddenEntry = [&](FileData* child) {
        if (!showHiddenGames && child->getHidden())
            return true;

        if (child->getType() != FOLDER || !child->getChildren().empty())
            return false;

        if (favoritesOnTop)
            return true;

        return !showHiddenGames && !child->getSystem()->isGroupedCustomCollection();
    };

    if (isGroupedCollection)
        gameCount = {0, 0};

    // The favourites path filters its children after the collections check below, which leaves the
    // main collections view untouched there; the other path filters first.
    if (!favoritesOnTop) {
        mChildren.erase(std::remove_if(mChildren.begin(), mChildren.end(), isHiddenEntry),
                        mChildren.end());
    }

    // The main custom collections view is sorted during startup in CollectionSystemsManager.
    // The individual collections are however sorted as any normal systems/folders.
    if (mSystem->isCollection() && mSystem->getFullName() == "collections") {
        std::pair<unsigned int, unsigned int> tempGameCount {0, 0};
        for (FileData* child : mChildren) {
            if (!child->getChildren().empty())
                child->sortImpl(comparator, gameCount, favoritesOnTop);
            tempGameCount.first += gameCount.first;
            tempGameCount.second += gameCount.second;
            gameCount = {0, 0};
        }
        gameCount = tempGameCount;
        return;
    }

    // The result is a concatenation of up to four groups. The other path fills the folder group
    // and the other group; the favourites path puts the favourite folders and the favourite games
    // in front.
    std::vector<FileData*> favoriteFolders;
    std::vector<FileData*> folders;
    std::vector<FileData*> favorites;
    std::vector<FileData*> others;

    for (FileData* child : mChildren) {
        if (isHiddenEntry(child))
            continue;

        const bool isFolder {child->getType() == FOLDER};

        if (favoritesOnTop && child->getFavorite()) {
            if (foldersOnTop && isFolder)
                favoriteFolders.emplace_back(child);
            else
                favorites.emplace_back(child);
        }
        else if (foldersOnTop && isFolder) {
            folders.emplace_back(child);
        }
        else {
            others.emplace_back(child);
        }

        if (isFolder)
            mHasFolders = true;
        else
            mOnlyFolders = false;

        // Game count, which will be displayed in the system view.
        if (child->getType() == GAME && child->getCountAsGame()) {
            if (!isKidMode || child->getKidgame()) {
                ++gameCount.first;
                if (child->getFavorite())
                    ++gameCount.second;
            }
        }
    }

    // The favourites path publishes the count of this level before recursing into child folders,
    // the other path after it. Both keep their current value for a grouped collection.
    if (isGroupedCollection && favoritesOnTop)
        mGameCount = gameCount;

    // If there are favourite folders and this is a mixed list, then don't handle these
    // separately but instead merge them into the same vector. This is a quite wasteful
    // approach but the scenario where a user has a mixed folder and files list and marks
    // some folders as favorites is probably a rare situation.
    if (favoritesOnTop && !mOnlyFolders && !favoriteFolders.empty()) {
        folders.insert(folders.end(), favoriteFolders.begin(), favoriteFolders.end());
        favoriteFolders.clear();
        std::stable_sort(folders.begin(), folders.end(),
                         getSortTypeFromString("name, ascending").comparisonFunction);
    }

    // If the requested sorting is not by name, then sort in ascending name order as a first
    // step, in order to get a correct secondary sorting.
    ComparisonFunction* const nameAscending {
        getSortTypeFromString("name, ascending").comparisonFunction};
    ComparisonFunction* const nameDescending {
        getSortTypeFromString("name, descending").comparisonFunction};
    const bool secondaryNameSort {&comparator != nameAscending && &comparator != nameDescending};

    const auto sortGroup = [&](std::vector<FileData*>& group) {
        if (secondaryNameSort)
            std::stable_sort(group.begin(), group.end(), nameAscending);
        std::stable_sort(group.begin(), group.end(), comparator);
    };

    sortGroup(favoriteFolders);
    sortGroup(folders);
    sortGroup(favorites);
    sortGroup(others);

    // Iterate through any child folders. The groups are disjoint, so every folder is visited once.
    for (std::vector<FileData*>* group : {&favoriteFolders, &folders, &favorites, &others}) {
        for (FileData* child : *group) {
            if (!child->getChildren().empty())
                child->sortImpl(comparator, gameCount, favoritesOnTop);
        }
    }

    mChildren.clear();
    mChildren.reserve(favoriteFolders.size() + folders.size() + favorites.size() +
                      others.size());
    mChildren.insert(mChildren.end(), favoriteFolders.begin(), favoriteFolders.end());
    mChildren.insert(mChildren.end(), folders.begin(), folders.end());
    mChildren.insert(mChildren.end(), favorites.begin(), favorites.end());
    mChildren.insert(mChildren.end(), others.begin(), others.end());

    if (isGroupedCollection && !favoritesOnTop)
        mGameCount = gameCount;
}

void FileData::sort(const SortType& type, bool mFavoritesOnTop)
{
    mGameCount = std::make_pair(0, 0);

    if (mFavoritesOnTop)
        sortFavoritesOnTop(*type.comparisonFunction, mGameCount);
    else
        sort(*type.comparisonFunction, mGameCount);

    updateLastPlayedList();
    updateMostPlayedList();
}

void FileData::countGames(std::pair<unsigned int, unsigned int>& gameCount)
{
    bool isKidMode {(Settings::getInstance()->getString("UIMode") == "kid" ||
                     Settings::getInstance()->getBool("ForceKid"))};

    for (unsigned int i {0}; i < mChildren.size(); ++i) {
        if (mChildren[i]->getType() == GAME && mChildren[i]->getCountAsGame()) {
            if (!isKidMode || (isKidMode && mChildren[i]->getKidgame())) {
                ++gameCount.first;
                if (mChildren[i]->getFavorite())
                    ++gameCount.second;
            }
        }
        // Iterate through any folders.
        else if (mChildren[i]->getType() == FOLDER)
            mChildren[i]->countGames(gameCount);
    }
    mGameCount = gameCount;
}

void FileData::updateLastPlayedList()
{
    if (mUpdateListCallback)
        mUpdateListCallback();

    if (!mUpdateChildrenLastPlayed)
        return;

    mChildrenLastPlayed.clear();
    mChildrenLastPlayed = getChildrenRecursive();

    std::stable_sort(mChildrenLastPlayed.begin(), mChildrenLastPlayed.end());
    std::sort(std::begin(mChildrenLastPlayed), std::end(mChildrenLastPlayed),
              [](FileData* a, FileData* b) {
                  return a->metadata.get("lastplayed") > b->metadata.get("lastplayed");
              });
}

void FileData::updateMostPlayedList()
{
    if (mUpdateListCallback)
        mUpdateListCallback();

    if (!mUpdateChildrenMostPlayed)
        return;

    mChildrenMostPlayed.clear();
    mChildrenMostPlayed = getChildrenRecursive();

    std::stable_sort(mChildrenMostPlayed.begin(), mChildrenMostPlayed.end());
    std::sort(std::begin(mChildrenMostPlayed), std::end(mChildrenMostPlayed),
              [](FileData* a, FileData* b) {
                  return a->metadata.getInt("playcount") > b->metadata.getInt("playcount");
              });
}

const FileData::SortType& FileData::getSortTypeFromString(const std::string& desc) const
{
    std::vector<FileData::SortType> SortTypes {FileSorts::SortTypes};

    for (unsigned int i {0}; i < FileSorts::SortTypes.size(); ++i) {
        const FileData::SortType& sort {FileSorts::SortTypes.at(i)};
        if (sort.description == desc)
            return sort;
    }
    // If no type was found then default to "name, ascending".
    return FileSorts::SortTypes.at(0);
}

std::string FileData::getDefaultLaunchPresetLabel()
{
    // The device configuration provides default launch presets in
    // custom_systems/launch_defaults.json as {system: {relative rom path: label}}.
    const std::string file {Utils::FileSystem::getAppDataDirectory() +
                            "/custom_systems/launch_defaults.json"};

    if (!Utils::FileSystem::exists(file))
        return "";

    SystemData* gameSystem {(mSystem->isCollection() ? SystemData::getSystemByName(mSystemName) :
                                                       mSystem)};

    if (gameSystem == nullptr)
        return "";

    const std::string contents {[&file] {
        std::ifstream inputStream {file};
        if (!inputStream.is_open())
            return std::string {};
        return std::string {std::istreambuf_iterator<char>(inputStream),
                            std::istreambuf_iterator<char>()};
    }()};

    if (contents.empty())
        return "";

    rapidjson::Document document;
    document.Parse(contents.c_str());

    if (document.HasParseError() || !document.IsObject()) {
        LOG(LogWarning) << "Couldn't parse launch_defaults.json";
        return "";
    }

    const char* systemName {gameSystem->getName().c_str()};

    if (!document.HasMember(systemName) || !document[systemName].IsObject())
        return "";

    std::string relativePath {mPath};
    const std::string basePath {mEnvData->mStartPath};

    if (!basePath.empty() && relativePath.find(basePath) == 0)
        relativePath = relativePath.substr(basePath.size());
    if (!relativePath.empty() && relativePath.front() == '/')
        relativePath.erase(0, 1);

    const rapidjson::Value& presets {document[systemName]};

    if (!presets.HasMember(relativePath.c_str()) || !presets[relativePath.c_str()].IsString())
        return "";

    const std::string label {presets[relativePath.c_str()].GetString()};

    LOG(LogDebug) << "FileData::getDefaultLaunchPresetLabel(): Using preset \"" << label
                  << "\" from launch_defaults.json for \"" << relativePath << "\"";

    return label;
}

void FileData::launchGame(const std::string& selectedLabel)
{
    launchGameInternal(selectedLabel, nullptr);
}

void FileData::launchGame(const LaunchSelection& selection)
{
    launchGameInternal("", &selection);
}

void FileData::launchGameInternal(const std::string& selectedLabel,
                                  const LaunchSelection* selection)
{
    // The emulator must not inherit the session nonce or the daemon socket:
    // either would let it speak for the live child. The values are cached
    // first, so a later live mutation in this process still works.
    SessionAction::scrubForEmulators();

    // A launch is a save boundary for the profile settings. A failed commit is logged and never
    // blocks the launch: the game is the user's intent, the setting change is not.
    if (ProfileMode::isMode() && Settings::getInstance()->hasUnsavedChanges()) {
        if (!Settings::getInstance()->saveFile())
            LOG(LogWarning) << "FileData::launchGame(): could not save the profile settings";
    }

    Window* window {Window::getInstance()};

    LOG(LogInfo) << "Launching game \"" << this->metadata.get("name") << "\" from system \""
                 << getSourceFileData()->getSystem()->getFullName() << " ("
                 << getSourceFileData()->getSystem()->getName() << ")\"...";

    SystemData* gameSystem {nullptr};
    std::string command;
    std::string alternativeEmulator;
#if defined(__ANDROID__)
    bool launchOnOtherScreen {false};
#endif

    if (mSystem->isCollection())
        gameSystem = SystemData::getSystemByName(mSystemName);
    else
        gameSystem = mSystem;

    // This is just a precaution as getSystemByName() should always return a valid result.
    if (gameSystem == nullptr)
        gameSystem = mSystem;

    alternativeEmulator = gameSystem->getAlternativeEmulator();

    const std::string systemName {gameSystem->getName()};
    SystemEnvironmentData* envData {gameSystem->getSystemEnvData()};
    LaunchPresets::PerLaunchOptionSetFile integratedOptionSetFile;
    bool integratedLaunch {false};
    bool integratedAdHoc {false};
    bool integratedEditedAdHoc {false};
    std::string integratedPrefix;
    std::string integratedSystem;
    std::string integratedLauncherLabel;
    std::string integratedSourcePresetUuid;
    std::string integratedOptionSetJson;
    std::string integratedGameKey;

    const auto profileGameKey = [&]() -> std::string {
        const auto key {ProfileRecordKey::fromRootPath(
            systemName, ProfileRecordType::game, envData != nullptr ? envData->mStartPath : "",
            mPath)};
        if (key)
            return key->path();
        std::string relative {mPath};
        if (envData != nullptr && !envData->mStartPath.empty() &&
            relative.rfind(envData->mStartPath, 0) == 0)
            relative = relative.substr(envData->mStartPath.size());
        while (!relative.empty() && relative.front() == '/')
            relative.erase(relative.begin());
        return relative;
    };

    const auto findIntegratedCommand =
        [&](const std::string& preferredLabel) -> const LaunchCommand* {
        const LaunchCommand* fallback {nullptr};
        for (const LaunchCommand& entry : envData->mLaunchCommands) {
            if (!entry.integrated || (!entry.system.empty() && entry.system != systemName))
                continue;
            if (fallback == nullptr)
                fallback = &entry;
            if (!preferredLabel.empty() && entry.label == preferredLabel)
                return &entry;
        }
        return preferredLabel.empty() ? fallback : nullptr;
    };

    const LaunchCommand* integratedCommand {nullptr};
    if (selection != nullptr) {
        integratedCommand = findIntegratedCommand(selection->launcherLabel);
        if (integratedCommand == nullptr)
            integratedCommand = findIntegratedCommand("");
        if (integratedCommand != nullptr) {
            integratedLaunch = true;
            integratedPrefix = integratedCommand->command;
            integratedSystem = systemName;
            integratedLauncherLabel = selection->launcherLabel.empty() ?
                                          integratedCommand->label :
                                          selection->launcherLabel;
            integratedSourcePresetUuid = selection->presetUuid;
            integratedOptionSetJson = selection->optionSetJson;
            integratedAdHoc = selection->adHoc;
            integratedEditedAdHoc = selection->editedAdHoc;
            integratedGameKey = profileGameKey();
            LOG(LogInfo) << "FileData::launchGame(): Using selected integrated preset \""
                         << integratedLauncherLabel << "\" for system \"" << systemName << "\"";
        }
    }
    else {
        integratedCommand = findIntegratedCommand("");
        if (integratedCommand != nullptr) {
            LaunchPresets::DevicePresetReader devices;
            std::string deviceError;
            (void)devices.loadFile(LaunchPresets::DevicePresetReader::defaultPresetsPath(),
                                   deviceError);
            std::string defaultsError;
            (void)devices.loadLaunchDefaultsFile(
                LaunchPresets::DevicePresetReader::defaultLaunchDefaultsPath(), defaultsError);
            ProfilePresets::Store* store {ProfileMode::presetStore()};
            Configurator::Client client;
            LaunchPresets::Resolver resolver {client, devices, store};
            const std::string gameKey {profileGameKey()};
            LaunchPresets::ResolvedPreset resolved;
            std::string resolveError;
            if (!resolver.resolve(integratedCommand->command, systemName, gameKey, resolved,
                                  resolveError)) {
                LOG(LogError) << "FileData::launchGame(): " << resolveError;
                window->pushGui(new GuiMsgBox(std::string {_("CONFIGURATION ERROR")} + "\n\n" +
                                              resolveError));
                return;
            }
            const LaunchCommand* chosen {findIntegratedCommand(resolved.launcherLabel)};
            if (chosen == nullptr)
                chosen = integratedCommand;
            integratedLaunch = true;
            integratedPrefix = chosen->command;
            integratedSystem = systemName;
            integratedLauncherLabel =
                resolved.launcherLabel.empty() ? chosen->label : resolved.launcherLabel;
            integratedSourcePresetUuid = resolved.presetUuid;
            integratedOptionSetJson = resolved.optionSetJson;
            integratedAdHoc = resolved.isAdHoc;
            integratedEditedAdHoc = false;
            integratedGameKey = gameKey;
            LOG(LogInfo) << "FileData::launchGame(): Resolved integrated preset \""
                         << resolved.name << "\" (" << LaunchPresets::presetSourceName(
                                                        resolved.source)
                         << ") for system \"" << systemName << "\"";
        }
    }

    if (integratedLaunch) {
        std::string writeError;
        if (!integratedOptionSetFile.write(integratedOptionSetJson, writeError)) {
            LOG(LogError) << "FileData::launchGame(): " << writeError;
            window->pushGui(new GuiMsgBox(std::string {_("CONFIGURATION ERROR")} + "\n\n" +
                                          writeError));
            return;
        }
        command = LaunchPresets::buildIntegratedRunCommand(
            integratedPrefix, integratedSystem, integratedOptionSetFile.path(), mPath);
    }
    else {
        const std::string legacySelectedLabel {
            selection != nullptr && !selection->launcherLabel.empty() ? selection->launcherLabel :
                                                                       selectedLabel};
        // A preset was selected explicitly, for example from GuiLaunchPresets.
        if (!legacySelectedLabel.empty()) {
            command = gameSystem->getLaunchCommandFromLabel(legacySelectedLabel);
            if (command.empty())
                LOG(LogWarning) << "Invalid launch preset \"" << legacySelectedLabel << "\"";
            else
                LOG(LogDebug) << "FileData::launchGame(): Using launch preset \""
                              << legacySelectedLabel << "\"";
        }

        // Check if there is a game-specific alternative emulator configured.
        // This takes precedence over any system-wide alternative emulator configuration.
        if (legacySelectedLabel.empty() &&
            Settings::getInstance()->getBool("AlternativeEmulatorPerGame") &&
            !metadata.get("altemulator").empty()) {
            command = gameSystem->getLaunchCommandFromLabel(metadata.get("altemulator"));
            if (command == "") {
                LOG(LogWarning) << "Invalid alternative emulator \"" << metadata.get("altemulator")
                                << "\" configured for game";
            }
            else {
                LOG(LogDebug) << "FileData::launchGame(): Using alternative emulator \""
                              << metadata.get("altemulator")
                              << "\" as configured for the specific game";
            }
        }
        // Check if there is a system-wide alternative emulator configured.
        else if (legacySelectedLabel.empty() && command == "" && alternativeEmulator != "") {
            command = gameSystem->getLaunchCommandFromLabel(alternativeEmulator);
            if (command == "") {
                LOG(LogWarning) << "Invalid alternative emulator \""
                                << alternativeEmulator.substr(9, alternativeEmulator.length() - 9)
                                << "\" configured for system \"" << gameSystem->getName() << "\"";
            }
            else {
                LOG(LogDebug) << "FileData::launchGame(): Using alternative emulator \""
                              << gameSystem->getAlternativeEmulator() << "\""
                              << " as configured for system \"" << gameSystem->getName() << "\"";
            }
        }
        else {
            if (!mEnvData->mLaunchCommands.front().label.empty()) {
                LOG(LogDebug) << "FileData::launchGame(): Using default emulator \""
                              << mEnvData->mLaunchCommands.front().label << "\"";
            }
            else {
                LOG(LogDebug) << "FileData::launchGame(): Using default emulator";
            }
        }

#if defined(__ANDROID__)
        if (Settings::getInstance()->getBool("LaunchOnOtherScreen")) {
            launchOnOtherScreen = gameSystem->getLaunchOnOtherScreen();
            std::string screenValue {metadata.get("screen")};

            if (screenValue != "" && screenValue != "other" && screenValue != "primary")
                screenValue = "";

            if (screenValue == "") {
                if (launchOnOtherScreen) {
                    LOG(LogDebug)
                        << "FileData::launchGame(): Launching game on other screen as configured "
                           "for system \""
                        << gameSystem->getName() << "\"";
                }
                else {
                    LOG(LogDebug)
                        << "FileData::launchGame(): Launching game on primary screen as "
                           "configured for system \""
                        << gameSystem->getName() << "\"";
                }
            }
            else if (screenValue == "other") {
                LOG(LogDebug) << "FileData::launchGame(): Launching on other screen as configured "
                                 "for the specific game";
                launchOnOtherScreen = true;
            }
            else if (screenValue == "primary") {
                LOG(LogDebug) << "FileData::launchGame(): Launching on primary screen as "
                                 "configured for the specific game";
                launchOnOtherScreen = false;
            }
        }
#endif

        if (command.empty()) {
            const std::string launchDefault {getDefaultLaunchPresetLabel()};

            if (!launchDefault.empty())
                command = gameSystem->getLaunchCommandFromLabel(launchDefault);

            if (command.empty())
                command = mEnvData->mLaunchCommands.front().command;
        }
    }

    std::string commandRaw {command};
    std::string romPath {Utils::FileSystem::getEscapedPath(mPath)};
    // The unescaped path, which the launch variables that are not shell-escaped are derived from.
    std::string romPathRaw {mPath};
    std::string baseName {Utils::FileSystem::getStem(mPath)};
    std::string romRaw {Utils::FileSystem::getPreferredPath(mPath)};
#if !defined(_WIN64)
    std::string romRawWindows {
        Utils::String::replace(Utils::FileSystem::getPreferredPath(mPath), "/", "\\")};
#endif

    // For the special case where a directory has a supported file extension and is therefore
    // interpreted as a file, check if there is a matching filename inside the directory.
    // This is used as a shortcut to be able to launch games directly inside folders.
    if (mType == GAME && Utils::FileSystem::isDirectory(mPath)) {
        for (std::string& file : Utils::FileSystem::getDirContent(mPath)) {
            if (Utils::FileSystem::getFileName(file) == Utils::FileSystem::getFileName(mPath) &&
                (Utils::FileSystem::isRegularFile(file) || Utils::FileSystem::isSymlink(file))) {
#if defined(__ANDROID__)
                romRaw = file;
#else
                romPath = Utils::FileSystem::getEscapedPath(file);
#endif
                romPathRaw = file;
                baseName = baseName.substr(0, baseName.find("."));
                break;
            }
        }
    }

    const std::string fileName {baseName + Utils::FileSystem::getExtension(romPathRaw)};
    const std::string esPath {Utils::FileSystem::getExePath()};

#if defined(__ANDROID__)
    // On Android we always run in the background, although the logic is a bit different
    // as we don't need to wake up the application manually.
    bool runInBackground {true};
#else
    bool runInBackground {false};

    // In addition to the global RunInBackground setting it's possible to define this flag
    // per launch command in es_systems.xml.
    size_t inBackgroundPos {command.find("%RUNINBACKGROUND%")};

    if (inBackgroundPos != std::string::npos) {
        runInBackground = true;
        command = Utils::String::replace(command, "%RUNINBACKGROUND%", "");
        // Trim any leading whitespaces as they could cause the script execution to fail.
        command.erase(command.begin(), std::find_if(command.begin(), command.end(), [](char c) {
                          return !std::isspace(static_cast<unsigned char>(c));
                      }));
    }

    // The global setting always applies.
    if (Settings::getInstance()->getBool("RunInBackground"))
        runInBackground = true;
#endif

#if !defined(_WIN64)
    // Whether to parse .desktop files on Unix or open apps or alias files on macOS.
    bool isShortcut {false};
    size_t enableShortcutsPos {command.find("%ENABLESHORTCUTS%")};

    if (enableShortcutsPos != std::string::npos) {
#if defined(__APPLE__)
        if (Utils::FileSystem::getExtension(romRaw) == ".app")
#else
        if (Utils::FileSystem::getExtension(romRaw) == ".desktop")
#endif
            isShortcut = true;

        command = Utils::String::replace(command, "%ENABLESHORTCUTS%", "");
        // Trim any leading whitespaces as they could cause the script execution to fail.
        command.erase(command.begin(), std::find_if(command.begin(), command.end(), [](char c) {
                          return !std::isspace(static_cast<unsigned char>(c));
                      }));
    }
#endif

    std::string coreEntry;
    std::string coreName;
    size_t coreEntryPos {0};
    size_t coreFilePos {0};
    bool foundCoreFile {false};
    std::vector<std::string> emulatorCorePaths;
    bool isAndroidApp {false};

#if defined(__ANDROID__)
    std::string androidPackage;
    std::string androidActivity;
    std::string androidAction;
    std::string androidCategory;
    std::string androidMimeType;
    std::string androidData;
    std::map<std::string, std::string> androidExtrasString;
    std::map<std::string, std::string> androidExtrasStringArray;
    std::map<std::string, std::string> androidExtrasInteger;
    std::map<std::string, std::string> androidExtrasBool;
    std::vector<std::string> androidActivityFlags;
#endif

#if defined(_WIN64)
    bool hideWindow {false};

    // If the %HIDEWINDOW% variable is defined, we pass a flag to launchGameWindows() to
    // hide the window. This is intended primarily for hiding console windows when launching
    // scripts (used for example by Steam games and source ports).
    if (command.find("%HIDEWINDOW%") != std::string::npos) {
        hideWindow = true;
        command = Utils::String::replace(command, "%HIDEWINDOW%", "");
        // Trim any leading whitespaces as they could cause the script execution to fail.
        command.erase(command.begin(), std::find_if(command.begin(), command.end(), [](char c) {
                          return !std::isspace(static_cast<unsigned char>(c));
                      }));
    }

    bool escapeSpecials {false};

    // If calling scripts and links using some binaries like cmd.exe then the special characters
    // &()^=;, must be escaped.
    if (command.find("%ESCAPESPECIALS%") != std::string::npos) {
        escapeSpecials = true;
        command = Utils::String::replace(command, "%ESCAPESPECIALS%", "");
        // Trim any leading whitespaces as they could cause the script execution to fail.
        command.erase(command.begin(), std::find_if(command.begin(), command.end(), [](char c) {
                          return !std::isspace(static_cast<unsigned char>(c));
                      }));
    }
#endif

    // If there's a quotation mark before the %CORE_ variable, then remove it.
    // The closing quotation mark will be removed later below.
    bool hasCoreQuotation {false};
    if (command.find("\"%CORE_") != std::string::npos) {
        command = Utils::String::replace(command, "\"%CORE_", "%CORE_");
        hasCoreQuotation = true;
    }

    coreEntryPos = command.find("%CORE_");
    if (coreEntryPos != std::string::npos) {
        coreFilePos = command.find("%", coreEntryPos + 6);
        if (coreFilePos != std::string::npos)
            coreEntry = command.substr(coreEntryPos + 6, coreFilePos - (coreEntryPos + 6));
    }

    if (coreEntry != "")
        emulatorCorePaths = SystemData::sFindRules.get()->mCores[coreEntry].corePaths;

    // Expand home path if ~ is used.
    command = Utils::FileSystem::expandHomePath(command);

    // Check for any pre-command entry, and if it exists then expand it using the find rules.
    if (command.find("%PRECOMMAND_") != std::string::npos) {
        const std::pair<std::string, FileData::findEmulatorResult> preCommand {
            findEmulator(command, true)};
        // Show an error message if there was no matching emulator entry in es_find_rules.xml.
        if (preCommand.second == FileData::findEmulatorResult::NO_RULES) {
            LOG(LogError)
                << "Couldn't launch game, either there is no emulator entry for pre-command \""
                << preCommand.first << "\" in es_find_rules.xml or there are no rules defined";
            LOG(LogError) << "Raw emulator launch command:";
            LOG(LogError) << commandRaw;

            window->queueInfoPopup(
                Utils::String::format(
                    _("ERROR: MISSING PRE-COMMAND FIND RULES CONFIGURATION FOR '%s'"),
                    preCommand.first.c_str()),
                6000);
            window->setAllowTextScrolling(true);
            window->setAllowFileAnimation(true);
            return;
        }
        else if (preCommand.first.empty()) {
            LOG(LogError) << "Couldn't launch game, pre-command not found";
            LOG(LogError) << "Raw emulator launch command:";
            LOG(LogError) << commandRaw;

            std::string emulatorName;
            size_t startPos {0};
            size_t endPos {0};

            if ((startPos = command.find("%PRECOMMAND_")) != std::string::npos) {
                endPos = command.find("%", startPos + 1);
                if (endPos != std::string::npos)
                    emulatorName = command.substr(startPos + 12, endPos - startPos - 12);
            }

            if (emulatorName == "")
                window->queueInfoPopup(
                    _("ERROR: COULDN'T FIND PRE-COMMAND, HAS IT BEEN PROPERLY INSTALLED?"), 6000);
            else
                window->queueInfoPopup(
                    Utils::String::format(
                        _("ERROR: COULDN'T FIND PRE-COMMAND '%s', HAS IT BEEN PROPERLY INSTALLED?"),
                        emulatorName.c_str()),
                    6000);

            window->setAllowTextScrolling(true);
            window->setAllowFileAnimation(true);
            return;
        }
        else {
            LOG(LogDebug) << "FileData::launchGame(): Pre-command set to \"" << preCommand.first
                          << "\"";
        }
    }

    // Check that the emulator actually exists, and if so, get its path.
    std::pair<std::string, FileData::findEmulatorResult> emulator;

#if defined(__ANDROID__)
    // Native Android apps and games.
    if (command.find("%ANDROIDAPP%=") != std::string::npos) {
        std::string packageName;
        size_t startPos {command.find("%ANDROIDAPP%=")};
        size_t endPos {command.find(" ", startPos)};
        if (endPos == std::string::npos)
            endPos = command.length();

        packageName = command.substr(startPos + 13, endPos - startPos - 13);
        isAndroidApp = true;

        if (packageName == "%FILEINJECT%") {
            LOG(LogDebug) << "Injecting app info from file \"" + fileName + "\"";
            std::string appString;
            std::ifstream injectFileStream;

            injectFileStream.open(romRaw);
            for (std::string line; getline(injectFileStream, line);) {
                // Remove Windows carriage return characters.
                line = Utils::String::replace(line, "\r", "");
                appString += line;
                if (appString.size() > 4096)
                    break;
            }
            injectFileStream.close();

            if (appString.empty()) {
                LOG(LogDebug) << "FileData::launchGame(): File empty or insufficient permissions, "
                                 "nothing to inject";
                packageName = "";
            }
            else if (appString.size() > 4096) {
                LOG(LogWarning) << "FileData::launchGame(): Injection file exceeding maximum "
                                   "allowed size of 4096 bytes, skipping \""
                                << fileName << "\"";
                packageName = "";
            }
            else {
                packageName = appString;
            }
        }

        if (packageName != "" && packageName != "%FILEINJECT%") {
            LOG(LogInfo) << "Game entry is an Android app: " << packageName;

            size_t separatorPos {packageName.find('/')};

            if (separatorPos != std::string::npos) {
                androidActivity = packageName.substr(separatorPos + 1);
                packageName = packageName.substr(0, separatorPos);
            }

            if (Utils::Platform::Android::checkEmulatorInstalled(packageName, androidActivity)) {
                emulator = std::make_pair(packageName,
                                          FileData::findEmulatorResult::FOUND_ANDROID_PACKAGE);
            }
            else {
                emulator = std::make_pair(packageName, FileData::findEmulatorResult::NOT_FOUND);
            }
        }
        else {
            emulator = std::make_pair(packageName, FileData::findEmulatorResult::NOT_FOUND);
        }
    }
    else {
        emulator = findEmulator(command, false);
    }
#else
    emulator = findEmulator(command, false);
#endif

    // Show an error message if there was no matching emulator entry in es_find_rules.xml.
    if (emulator.second == FileData::findEmulatorResult::NO_RULES) {
        LOG(LogError) << "Couldn't launch game, either there is no emulator entry for \""
                      << emulator.first << "\" in es_find_rules.xml or there are no rules defined";
        LOG(LogError) << "Raw emulator launch command:";
        LOG(LogError) << commandRaw;

        window->queueInfoPopup(
            Utils::String::format(_("ERROR: MISSING EMULATOR FIND RULES CONFIGURATION FOR '%s'"),
                                  emulator.first.c_str()),
            6000);
        window->setAllowTextScrolling(true);
        window->setAllowFileAnimation(true);
        return;
    }
    else if (emulator.second == FileData::findEmulatorResult::NOT_FOUND) {
        if (isAndroidApp) {
            LOG(LogError) << "Couldn't launch app as it does not seem to be installed";
        }
        else {
            LOG(LogError) << "Couldn't launch game, emulator not found";
        }
        LOG(LogError) << "Raw emulator launch command:";
        LOG(LogError) << commandRaw;

        std::string emulatorName;
        size_t startPos {0};
        size_t endPos {0};

        if ((startPos = command.find("%EMULATOR_")) != std::string::npos) {
            endPos = command.find("%", startPos + 1);
            if (endPos != std::string::npos)
                emulatorName = command.substr(startPos + 10, endPos - startPos - 10);
        }
#if defined(__ANDROID__)
        else if ((startPos = command.find("%ANDROIDAPP%=")) != std::string::npos) {
            endPos = command.find(" ", startPos);
            if (endPos == std::string::npos)
                endPos = command.length();

            emulatorName = command.substr(startPos + 13, endPos - startPos - 13);
        }
#endif
        if (isAndroidApp) {
            if (emulatorName == "" || emulatorName == "%FILEINJECT%") {
                window->queueInfoPopup(
                    _("ERROR: COULDN'T FIND APP, HAS IT BEEN PROPERLY INSTALLED?"), 6000);
            }
            else {
                window->queueInfoPopup(
                    Utils::String::format(
                        _("ERROR: COULDN'T FIND APP '%s', HAS IT BEEN PROPERLY INSTALLED?"),
                        emulatorName.c_str()),
                    6000);
            }
        }
        else {
            if (emulatorName == "") {
                window->queueInfoPopup(
                    _("ERROR: COULDN'T FIND EMULATOR, HAS IT BEEN PROPERLY INSTALLED?"), 6000);
            }
            else {
                window->queueInfoPopup(
                    Utils::String::format(
                        _("ERROR: COULDN'T FIND EMULATOR '%s', HAS IT BEEN PROPERLY INSTALLED?"),
                        emulatorName.c_str()),
                    6000);
            }
        }

        window->setAllowTextScrolling(true);
        window->setAllowFileAnimation(true);
        return;
    }
#if defined(_WIN64)
    else {
        std::string emulatorLogPath {Utils::String::replace(
            Utils::String::replace(emulator.first, "%ESPATH%", esPath), "/", "\\")};
        if (emulatorLogPath.front() != '\"' && emulatorLogPath.back() != '\"')
            emulatorLogPath = "\"" + emulatorLogPath + "\"";
        LOG(LogDebug) << "FileData::launchGame(): Emulator set to " << emulatorLogPath;
#else
#if defined(__ANDROID__)
    else if (emulator.second == FileData::findEmulatorResult::FOUND_ANDROID_PACKAGE) {
        androidPackage = emulator.first;
        size_t separatorPos {androidPackage.find('/')};

        if (separatorPos != std::string::npos) {
            androidActivity = androidPackage.substr(separatorPos + 1);
            androidPackage = androidPackage.substr(0, separatorPos);
        }

        LOG(LogDebug) << "FileData::launchGame(): Found emulator package \"" << androidPackage
                      << "\"";
    }
#endif
    else if (!isShortcut) {
        LOG(LogDebug) << "FileData::launchGame(): Emulator set to \""
                      << Utils::String::replace(emulator.first, "%ESPATH%", esPath) << "\"";
#endif
    }

    // If %EMUPATH% is used in es_systems.xml for this system, then check that the core
    // file actually exists.
    size_t emuPathPos {command.find("%EMUPATH%")};
    if (emuPathPos != std::string::npos) {
        bool hasQuotationMark {false};
        unsigned int quotationMarkPos {0};
        if (command.find("\"%EMUPATH%", emuPathPos - 1) != std::string::npos) {
            hasQuotationMark = true;
            quotationMarkPos =
                static_cast<unsigned int>(command.find("\"", emuPathPos + 9) - emuPathPos);
        }
        const size_t spacePos {command.find(" ", emuPathPos + quotationMarkPos)};
        std::string coreRaw;
        std::string coreFile;
        if (spacePos != std::string::npos) {
            coreRaw = command.substr(emuPathPos, spacePos - emuPathPos);
#if defined(_WIN64)
            coreFile =
                Utils::FileSystem::getParent(Utils::String::replace(emulator.first, "\"", "")) +
                command.substr(emuPathPos + 9, spacePos - emuPathPos - 9);
            coreFile = Utils::String::replace(coreFile, "/", "\\");
#else
            coreFile = Utils::FileSystem::getParent(emulator.first) +
                       command.substr(emuPathPos + 9, spacePos - emuPathPos - 9);
#endif
            if (hasQuotationMark) {
                coreRaw.pop_back();
                coreFile.pop_back();
            }
            if (!Utils::FileSystem::isRegularFile(coreFile) &&
                !Utils::FileSystem::isSymlink(coreFile)) {
                LOG(LogError) << "Couldn't launch game, emulator core file \""
                              << Utils::FileSystem::getFileName(coreFile) << "\" not found";
                LOG(LogError) << "Raw emulator launch command:";
                LOG(LogError) << commandRaw;

                window->queueInfoPopup(
                    Utils::String::format(
                        _("ERROR: COULDN'T FIND EMULATOR CORE FILE '%s'"),
                        Utils::String::toUpper(Utils::FileSystem::getFileName(coreFile)).c_str()),
                    6000);
                window->setAllowTextScrolling(true);
                window->setAllowFileAnimation(true);
                return;
            }
            else {
                if (hasQuotationMark) {
                    command = command.replace(emuPathPos + quotationMarkPos, 1, "");
                    --emuPathPos;
                    command = command.replace(emuPathPos, 1, "");
                }
                coreFile = Utils::FileSystem::getEscapedPath(coreFile);
                command = command.replace(emuPathPos, coreRaw.size(), coreFile);
            }
        }
        else {
            LOG(LogError) << "Invalid entry in systems configuration file es_systems.xml";
            LOG(LogError) << "Raw emulator launch command:";
            LOG(LogError) << commandRaw;

            window->queueInfoPopup(_("ERROR: INVALID ENTRY IN SYSTEMS CONFIGURATION FILE"), 6000);
            window->setAllowTextScrolling(true);
            window->setAllowFileAnimation(true);
            return;
        }
    }

    // Error handling in case of no core find rule.
    if (coreEntry != "" && emulatorCorePaths.empty()) {
        LOG(LogError) << "Couldn't launch game, either there is no core entry for \"" << coreEntry
                      << "\" in es_find_rules.xml or there are no corepath rules defined";
        LOG(LogError) << "Raw emulator launch command:";
        LOG(LogError) << commandRaw;

        window->queueInfoPopup(
            Utils::String::format(_("ERROR: MISSING CORE CONFIGURATION FOR '%s'"),
                                  coreEntry.c_str()),
            6000);
        window->setAllowTextScrolling(true);
        window->setAllowFileAnimation(true);
        return;
    }

    // If a %CORE_ find rule entry is used in es_systems.xml for this system, then try to find
    // the emulator core using the rules defined in es_find_rules.xml.
    for (std::string& path : emulatorCorePaths) {
        // The position of the %CORE_ variable could have changed as there may have been an
        // %EMULATOR_ variable that was substituted for the actual emulator.
        coreEntryPos = command.find("%CORE_");
        coreFilePos = command.find("%", coreEntryPos + 6);

        size_t separatorPos;
        size_t quotePos {hasCoreQuotation ? command.find("\"", coreFilePos) : std::string::npos};
        if (quotePos == std::string::npos)
            separatorPos = command.find(" ", coreFilePos);
        else
            separatorPos = quotePos;

        if (separatorPos != std::string::npos) {
            coreName = command.substr(coreFilePos + 2, separatorPos - (coreFilePos + 2));

#if defined(_WIN64)
            std::string coreFile {Utils::FileSystem::expandHomePath(path + "\\" + coreName)};
#else
            std::string coreFile {Utils::FileSystem::expandHomePath(path + "/" + coreName)};
#endif

            // Expand %EMUPATH% if it has been used in the %CORE_ variable.
            size_t stringPos {coreFile.find("%EMUPATH%")};
            if (stringPos != std::string::npos) {
#if defined(_WIN64)
                coreFile = coreFile.replace(
                    stringPos, 9,
                    Utils::FileSystem::getParent(Utils::String::replace(emulator.first, "\"", "")));
                coreFile = Utils::String::replace(coreFile, "/", "\\");
#else
                coreFile =
                    coreFile.replace(stringPos, 9, Utils::FileSystem::getParent(emulator.first));
#endif
            }

            // Expand %ESPATH% if it has been used in the %CORE_ variable.
            stringPos = coreFile.find("%ESPATH%");
            if (stringPos != std::string::npos) {
                coreFile = coreFile.replace(stringPos, 8, esPath);
#if defined(_WIN64)
                coreFile = Utils::String::replace(coreFile, "/", "\\");
#endif
            }

            if (Utils::FileSystem::isRegularFile(coreFile) ||
                Utils::FileSystem::isSymlink(coreFile)) {
                foundCoreFile = true;
                // Escape any blankspaces.
                if (coreFile.find(" ") != std::string::npos)
                    coreFile = Utils::FileSystem::getEscapedPath(coreFile);
                command.replace(coreEntryPos,
                                separatorPos - coreEntryPos + (hasCoreQuotation ? 1 : 0), coreFile);
                break;
            }
        }
        else {
            LOG(LogError) << "Invalid entry in systems configuration file es_systems.xml";
            LOG(LogError) << "Raw emulator launch command:";
            LOG(LogError) << commandRaw;

            window->queueInfoPopup(_("ERROR: INVALID ENTRY IN SYSTEMS CONFIGURATION FILE"), 6000);
            window->setAllowTextScrolling(true);
            window->setAllowFileAnimation(true);
            return;
        }
    }
    if (!foundCoreFile && coreName.size() > 0) {
        LOG(LogError) << "Couldn't launch game, emulator core file \""
                      << coreName.substr(0, coreName.size()) << "\" not found";
        LOG(LogError) << "Raw emulator launch command:";
        LOG(LogError) << commandRaw;
        LOG(LogError)
            << "Tried to find the core file using these paths as defined by es_find_rules.xml:";
        LOG(LogError) << Utils::String::vectorToDelimitedString(emulatorCorePaths, ", ");

        window->queueInfoPopup(
            Utils::String::format(
                _("ERROR: COULDN'T FIND EMULATOR CORE FILE '%s'"),
                Utils::String::toUpper(coreName.substr(0, coreName.size())).c_str()),
            6000);
        window->setAllowTextScrolling(true);
        window->setAllowFileAnimation(true);
        return;
    }

    std::string startDirectory;
    const size_t startDirPos {command.find("%STARTDIR%")};

    if (startDirPos != std::string::npos) {
        bool invalidEntry {false};

        if (startDirPos + 12 >= command.size())
            invalidEntry = true;
        else if (command[startDirPos + 10] != '=')
            invalidEntry = true;

        if (!invalidEntry && command[startDirPos + 11] == '\"') {
            size_t closingQuotation {command.find("\"", startDirPos + 12)};

            if (closingQuotation != std::string::npos) {
                startDirectory =
                    command.substr(startDirPos + 12, closingQuotation - startDirPos - 12);
                command = command.replace(startDirPos, closingQuotation - startDirPos + 2, "");
            }
            else {
                invalidEntry = true;
            }
        }
        else if (!invalidEntry) {
            const size_t spacePos {command.find(" ", startDirPos)};
            if (spacePos != std::string::npos) {
                startDirectory = command.substr(startDirPos + 11, spacePos - startDirPos - 11);
                command = command.replace(startDirPos, spacePos - startDirPos + 1, "");
            }
            else {
                startDirectory = command.substr(startDirPos + 11, command.size() - startDirPos);
                command = command.replace(startDirPos, command.size() - startDirPos, "");
            }
        }

        if (invalidEntry) {
            LOG(LogError) << "Couldn't launch game, invalid %STARTDIR% entry";
            LOG(LogError) << "Raw emulator launch command:";
            LOG(LogError) << commandRaw;

            window->queueInfoPopup(
                Utils::String::format(_("ERROR: INVALID %s VARIABLE ENTRY"), "%STARTDIR%"), 6000);
            window->setAllowTextScrolling(true);
            window->setAllowFileAnimation(true);
            return;
        }

        if (startDirectory != "") {
            startDirectory = Utils::FileSystem::expandHomePath(startDirectory);
#if defined(_WIN64)
            startDirectory = Utils::String::replace(
                startDirectory, "%EMUDIR%",
                Utils::FileSystem::getParent(Utils::String::replace(emulator.first, "\"", "")));

            startDirectory = Utils::String::replace(
                startDirectory, "%GAMEDIR%",
                Utils::FileSystem::getParent(romPathRaw));

            startDirectory = Utils::String::replace(startDirectory, "%GAMEENTRYDIR%", romPathRaw);
#else
            startDirectory = Utils::String::replace(
                startDirectory, "%EMUDIR%",
                Utils::FileSystem::getParent(Utils::String::replace(emulator.first, "\\", "")));

            startDirectory = Utils::String::replace(
                startDirectory, "%GAMEDIR%",
                Utils::FileSystem::getParent(romPathRaw));

            startDirectory = Utils::String::replace(startDirectory, "%GAMEENTRYDIR%", romPathRaw);
#endif
            if (!Utils::FileSystem::isDirectory(startDirectory)) {
                Utils::FileSystem::createDirectory(startDirectory);

                if (!Utils::FileSystem::isDirectory(startDirectory)) {
                    LOG(LogError) << "Couldn't launch game, directory \"" << startDirectory
                                  << "\" defined by %STARTDIR% could not be created, "
                                     "permission problems?";
                    LOG(LogError) << "Raw emulator launch command:";
                    LOG(LogError) << commandRaw;

                    window->queueInfoPopup(
                        Utils::String::format(_("ERROR: DIRECTORY DEFINED BY %s COULD NOT BE "
                                                "CREATED, PERMISSION PROBLEMS?"),
                                              "%STARTDIR%"),
                        6000);
                    window->setAllowTextScrolling(true);
                    window->setAllowFileAnimation(true);
                    return;
                }
            }
#if defined(_WIN64)
            startDirectory = Utils::String::replace(startDirectory, "/", "\\");
#else
            startDirectory = Utils::FileSystem::getEscapedPath(startDirectory);
#endif
            LOG(LogDebug) << "FileData::launchGame(): Setting start directory to \""
                          << startDirectory << "\"";
        }
    }

    std::string injectFile;
    size_t injectPos {command.find("%INJECT%")};

    while (injectPos != std::string::npos) {
        if (injectPos != std::string::npos) {
            bool invalidEntry {false};

            if (injectPos + 10 >= command.size())
                invalidEntry = true;
            else if (command[injectPos + 8] != '=')
                invalidEntry = true;

            if (!invalidEntry && command[injectPos + 9] == '\"') {
                size_t closingQuotation {command.find("\"", injectPos + 10)};

                if (closingQuotation != std::string::npos) {
                    injectFile = command.substr(injectPos + 10, closingQuotation - injectPos - 10);
                    command = command.replace(injectPos, closingQuotation - injectPos + 2, "");
                }
                else {
                    invalidEntry = true;
                }
            }
            else if (!invalidEntry) {
                const size_t spacePos {command.find(" ", injectPos)};
                if (spacePos != std::string::npos) {
                    injectFile = command.substr(injectPos + 9, spacePos - injectPos - 9);
                    command = command.replace(injectPos, spacePos - injectPos + 1, "");
                }
                else {
                    injectFile = command.substr(injectPos + 9, command.size() - injectPos);
                    command = command.replace(injectPos, command.size() - injectPos, "");
                }
            }

            if (invalidEntry) {
                LOG(LogError) << "Couldn't launch game, invalid %INJECT% entry";
                LOG(LogError) << "Raw emulator launch command:";
                LOG(LogError) << commandRaw;

                window->queueInfoPopup(
                    Utils::String::format(_("ERROR: INVALID %s VARIABLE ENTRY"), "%INJECT%"), 6000);
                window->setAllowTextScrolling(true);
                window->setAllowFileAnimation(true);
                return;
            }
        }

        if (injectFile != "") {
#if defined(_WIN64)
            injectFile = Utils::String::replace(injectFile, "\\", "/");
            injectFile = Utils::String::replace(injectFile, "%BASENAME%",
                                                Utils::String::replace(baseName, "\"", ""));
            if (injectFile == "%ROM%") {
                injectFile = Utils::String::replace(injectFile, "%ROM%",
                                                    Utils::String::replace(romRaw, "\"", ""));
            }
            else {
                if (injectFile.size() < 3 || !(injectFile[1] == ':' && injectFile[2] == '/'))
                    injectFile = Utils::FileSystem::getParent(romPathRaw) + "/" + injectFile;
            }
            injectFile = Utils::String::replace(injectFile, "/", "\\");
#else
            injectFile = Utils::String::replace(injectFile, "%BASENAME%",
                                                Utils::String::replace(baseName, "\\", ""));
            if (injectFile == "%ROM%") {
                injectFile = Utils::String::replace(injectFile, "%ROM%",
                                                    Utils::String::replace(romRaw, "\\", ""));
            }
            else {
                if (injectFile.front() != '/')
                    injectFile = Utils::FileSystem::getParent(romPathRaw) + "/" + injectFile;
            }
#endif
            if (Utils::FileSystem::isRegularFile(injectFile) ||
                Utils::FileSystem::isSymlink(injectFile)) {
                LOG(LogDebug) << "FileData::launchGame(): Injecting from file \"" << injectFile
                              << "\"";
                std::string arguments;
                std::ifstream injectFileStream;
#if defined(_WIN64)
                injectFileStream.open(Utils::String::stringToWideString(injectFile));
#else
                injectFileStream.open(injectFile);
#endif
                for (std::string line; getline(injectFileStream, line);) {
                    // Remove Windows carriage return characters.
                    line = Utils::String::replace(line, "\r", "");
                    arguments += line;
                    if (arguments.size() > 4096)
                        break;
                }
                injectFileStream.close();

                if (arguments.empty()) {
                    LOG(LogDebug)
                        << "FileData::launchGame(): File empty or insufficient permissions, "
                           "nothing to inject";
                }
                else if (arguments.size() > 4096) {
                    LOG(LogWarning) << "FileData::launchGame(): Injection file exceeding maximum "
                                       "allowed size of 4096 bytes, skipping \""
                                    << injectFile << "\"";
                }
                else {
                    command.insert(injectPos, arguments + " ");
                }
            }
            else {
                LOG(LogDebug) << "FileData::launchGame(): File \"" << injectFile
                              << "\" does not exist, nothing to inject";
            }
        }

        injectPos = command.find("%INJECT%");
    }

#if defined(_WIN64)
    if (escapeSpecials) {
        bool foundSpecial {false};

        // The special characters need to be procesed in this order.
        std::string specialCharacters {"^&()=;,"};

        for (size_t i {0}; i < specialCharacters.size(); ++i) {
            // Don't modify this code, it breaks easily.
            const std::string special(1, specialCharacters[i]);
            if (romPath.find(special) != std::string::npos) {
                romPath = Utils::String::replace(romPath, special, "^" + special);
                foundSpecial = true;
            }
        }

        if (foundSpecial)
            romPath = Utils::String::replace(romPath, " ", "^ ");
    }
#endif

#if !defined(_WIN64)
#if defined(__APPLE__)
    if (isShortcut) {
        if (Utils::FileSystem::exists(romPathRaw)) {
            LOG(LogInfo) << "Opening app or alias file \"" << romPathRaw << "\"";
            command = Utils::String::replace(command, emulator.first, "open -W -a");
        }
        else {
            LOG(LogError) << "App or alias file \"" << romPath
                          << "\" doesn't exist or is unreadable";
            window->queueInfoPopup(_("ERROR: APP OR ALIAS FILE DOESN'T EXIST OR IS UNREADABLE"),
                                   6000);
            window->setAllowTextScrolling(true);
            window->setAllowFileAnimation(true);
            return;
        }
    }
#else
    if (isShortcut) {
        // Note that the following is not an attempt to implement the entire FreeDesktop standard
        // for .desktop files, for example argument parsing is not really usable in this context.
        if (Utils::FileSystem::exists(romPathRaw) &&
            !Utils::FileSystem::isDirectory(romPathRaw)) {
            LOG(LogInfo) << "Parsing desktop file \"" << romPathRaw << "\"";
            bool validFile {false};
            bool execEntry {false};
            std::ifstream desktopFileStream;
            desktopFileStream.open(romPathRaw);
            for (std::string line; getline(desktopFileStream, line);) {
                // Some non-standard .desktop files add a leading line such as
                // "#!/usr/bin/env xdg-open" and some lines may also be indented by
                // whitespace characters. So we need to handle such oddities in order
                // to parse and run these files.
                line = Utils::String::trim(line);
                if (line.substr(0, 2) == "#!")
                    continue;
                if (line.find("[Desktop Entry]") != std::string::npos) {
                    validFile = true;
                    continue;
                }
                if (line.substr(0, 5) == "Path=" && startDirectory == "") {
                    // We only parse the Path key if the %STARTDIR% variable has not been set in
                    // es_systems.xml.
                    const std::string startDirectoryTemp {
                        Utils::FileSystem::expandHomePath(line.substr(5, line.size() - 5))};
                    if (startDirectoryTemp.empty())
                        continue;
                    if (!Utils::FileSystem::isDirectory(startDirectoryTemp)) {
                        LOG(LogWarning) << "Path key set to nonexistent directory \""
                                        << startDirectoryTemp << "\"";
                    }
                    else {
                        LOG(LogDebug) << "FileData::launchGame(): Setting start directory to \""
                                      << startDirectoryTemp << "\" as defined by the Path key";
                        startDirectory = Utils::FileSystem::getEscapedPath(startDirectoryTemp);
                    }
                }
                if (line.substr(0, 5) == "Exec=") {
                    romPath = {line.substr(5, line.size() - 5)};
                    const std::string regexString {"[^%]%"};
                    // Field codes, some of these are deprecated but may still exist in older
                    // .desktop files. Any matching codes escaped by double %% characters will
                    // be left as-is.
                    std::string codeCharacters {"fFuUdDnNickvm"};
                    std::smatch searchResult;
                    while (!codeCharacters.empty()) {
                        while (std::regex_search(romPath, searchResult,
                                                 std::regex(regexString + codeCharacters.back())))
                            romPath.replace(searchResult.position(0) + 1, searchResult.length() - 1,
                                            "");
                        codeCharacters.pop_back();
                    }
                    romPath = Utils::String::replace(romPath, "%%", "%");
                    romPath = Utils::String::trim(romPath);
                    // The Exec line replaces the emulator command, so the raw form of the launch
                    // path is the unescaped Exec text from here on, exactly as the downstream
                    // %GAMEDIR% derivation has always read it.
                    romPathRaw = Utils::String::replace(romPath, "\\", "");
                    command = Utils::String::replace(command, emulator.first, "");
                    execEntry = true;
                }
            }
            desktopFileStream.close();
            if (!validFile || !execEntry) {
                LOG(LogError) << "File is invalid or unreadable";
                window->queueInfoPopup(_("ERROR: DESKTOP FILE IS INVALID OR UNREADABLE"), 6000);
                window->setAllowTextScrolling(true);
                window->setAllowFileAnimation(true);
                return;
            }
        }
        else {
            LOG(LogError) << "Desktop file \"" << romPath << "\" doesn't exist or is unreadable";
            window->queueInfoPopup(_("ERROR: DESKTOP FILE DOESN'T EXIST OR IS UNREADABLE"), 6000);
            window->setAllowTextScrolling(true);
            window->setAllowFileAnimation(true);
            return;
        }
    }
#endif
#endif

#if !defined(__ANDROID__)
    // Replace the remaining variables with their actual values. On Windows the names are
    // substituted verbatim; elsewhere they are shell-escaped like the ROM path, as both end up
    // inside the command line.
#if defined(_WIN64)
    command = FileDataDetail::substituteFileVariables(command, romPath, baseName, fileName, false);
#else
    command = FileDataDetail::substituteFileVariables(command, romPath, baseName, fileName, true);
#endif
    command = Utils::String::replace(command, "%ROMRAW%", romRaw);
#if !defined(_WIN64)
    command = Utils::String::replace(command, "%ROMRAWWIN%", romRawWindows);
#endif
    command = Utils::String::replace(command, "%ROMPATH%",
                                     Utils::FileSystem::getEscapedPath(getROMDirectory()));
#else
    command = Utils::String::replace(command, "%ANDROIDPACKAGE%", androidPackage);
    // Escaped quotation marks should only be used for Extras on Android so it should be safe to
    // just change them to temporary variables and convert them back to the escaped quotation
    // marks when parsing the Extras.
    command = Utils::String::replace(command, "\\\"", "%QUOTATION%");

    // This is expanded to /data/user/<userid> and /storage/emulated/<userid> respectively.
    command = Utils::String::replace(command, "%INTERNALDATA%",
                                     Utils::Platform::Android::getInternalDirectory());
    command = Utils::String::replace(command, "%EXTERNALDATA%",
                                     Utils::Platform::Android::getExternalDirectory());

    const std::vector<std::string> androidVariabels {
        "%ACTION%=", "%CATEGORY%=", "%MIMETYPE%=", "%DATA%="};

    for (std::string variable : androidVariabels) {
        size_t dataPos {command.find(variable)};
        if (dataPos != std::string::npos) {
            bool invalidEntry {false};
            bool isQuoted {(command.length() > dataPos + variable.length() &&
                            command[dataPos + variable.length()] == '\"')};
            std::string value;

            if (isQuoted) {
                const size_t closeQuotePos {command.find("\"", dataPos + variable.length() + 1)};
                if (closeQuotePos != std::string::npos)
                    value = command.substr(dataPos + variable.length() + 1,
                                           closeQuotePos - (dataPos + variable.length() + 1));
                else
                    invalidEntry = true;
            }
            else {
                const size_t spacePos {command.find(" ", dataPos)};
                if (spacePos != std::string::npos)
                    value = command.substr(dataPos + variable.length(),
                                           spacePos - (dataPos + variable.length()));
                else
                    value = command.substr(dataPos + variable.length(),
                                           command.size() - dataPos + variable.length());
            }

            if (invalidEntry) {
                LOG(LogError) << "Invalid entry in systems configuration file es_systems.xml";
                LOG(LogError) << "Raw emulator launch command:";
                LOG(LogError) << commandRaw;

                window->queueInfoPopup(_("ERROR: INVALID ENTRY IN SYSTEMS CONFIGURATION FILE"),
                                       6000);
                window->setAllowTextScrolling(true);
                window->setAllowFileAnimation(true);
                return;
            }

            if (variable == "%ACTION%=")
                androidAction = value;
            else if (variable == "%DATA%=")
                androidData = value;
            else if (variable == "%CATEGORY%=")
                androidCategory = value;
            else if (variable == "%MIMETYPE%=")
                androidMimeType = value;
        }
    }

    std::vector<std::string> extraVariabels {"%EXTRA_", "%EXTRAARRAY_", "%EXTRAINTEGER_",
                                             "%EXTRABOOL_"};

    for (std::string variable : extraVariabels) {
        size_t extraPos {command.find(variable)};
        while (extraPos != std::string::npos) {
            if (extraPos != std::string::npos) {
                bool invalidEntry {false};
                bool isQuoted {false};
                std::string extraName;
                std::string extraValue;

                size_t equalPos {command.find("=", extraPos)};
                if (equalPos == std::string::npos)
                    invalidEntry = true;

                if (!invalidEntry && extraPos + variable.length() + 1 >= command.size())
                    invalidEntry = true;

                if (!invalidEntry) {
                    if (command.length() > equalPos && command[equalPos + 1] == '\"')
                        isQuoted = true;

                    extraName = command.substr(extraPos + variable.length(),
                                               equalPos - (extraPos + variable.length() + 1));

                    if (isQuoted) {
                        const size_t closeQuotePos {command.find("\"", equalPos + 2)};
                        if (closeQuotePos != std::string::npos)
                            extraValue =
                                command.substr(equalPos + 2, closeQuotePos - (equalPos + 2));
                        else
                            invalidEntry = true;
                    }
                    else {
                        const size_t spacePos {command.find(" ", extraPos)};
                        if (spacePos != std::string::npos)
                            extraValue = command.substr(equalPos + 1, spacePos - (equalPos + 1));
                        else
                            extraValue = command.substr(equalPos + 1, command.size() - equalPos);
                    }

                    if (invalidEntry) {
                        LOG(LogError)
                            << "Invalid entry in systems configuration file es_systems.xml";
                        LOG(LogError) << "Raw emulator launch command:";
                        LOG(LogError) << commandRaw;

                        window->queueInfoPopup(
                            _("ERROR: INVALID ENTRY IN SYSTEMS CONFIGURATION FILE"), 6000);
                        window->setAllowTextScrolling(true);
                        window->setAllowFileAnimation(true);
                        return;
                    }

                    if (extraName != "" && extraValue != "") {
                        // Expand the unescaped game directory path and ROM directory as well as
                        // the raw path to the game file if the corresponding variables have been
                        // used in the Extra definition. We also change back any temporary quotation
                        // mark variables to actual escaped quotation marks so they can be passed
                        // in the Intent.
                        extraValue = Utils::String::replace(extraValue, "%QUOTATION%", "\\\"");
                        extraValue =
                            Utils::String::replace(extraValue, "%GAMEDIRRAW%",
                                                   Utils::FileSystem::getParent(romPathRaw));
                        extraValue =
                            Utils::String::replace(extraValue, "%ROMPATHRAW%", getROMDirectory());
                        extraValue = Utils::String::replace(extraValue, "%ROMRAW%", romRaw);
                        extraValue =
                            Utils::String::replace(extraValue, "%ROMRAWWIN%", romRawWindows);
                        extraValue = Utils::String::replace(extraValue, "%BASENAME%", baseName);
                        extraValue = Utils::String::replace(extraValue, "//", "/");
                        // This is mostly intended for escaping double forward slashes as \/\/.
                        extraValue = Utils::String::replace(extraValue, "\\/", "/");

                        if (variable == "%EXTRA_")
                            androidExtrasString[extraName] = extraValue;
                        else if (variable == "%EXTRAARRAY_")
                            androidExtrasStringArray[extraName] = extraValue;
                        else if (variable == "%EXTRAINTEGER_")
                            androidExtrasInteger[extraName] = extraValue;
                        else if (variable == "%EXTRABOOL_")
                            androidExtrasBool[extraName] = extraValue;
                    }
                }
            }
            extraPos = command.find(variable, extraPos + 1);
        }
    }

    if (command.find("%ACTIVITY_CLEAR_TASK%") != std::string::npos)
        androidActivityFlags.emplace_back("%ACTIVITY_CLEAR_TASK%");
    if (command.find("%ACTIVITY_CLEAR_TOP%") != std::string::npos)
        androidActivityFlags.emplace_back("%ACTIVITY_CLEAR_TOP%");
    if (command.find("%ACTIVITY_NO_HISTORY%") != std::string::npos)
        androidActivityFlags.emplace_back("%ACTIVITY_NO_HISTORY%");
#endif

#if defined(_WIN64)
    // Hack to remove double quotation marks as these can occur under some special circumstances.
    const int quotationCount {static_cast<int>(
        std::count_if(command.cbegin(), command.cend(), [](char c) { return c == '\"'; }))};
    if (quotationCount % 2 != 0)
        command = Utils::String::replace(command, "\"\"", "\"");

    command = Utils::String::replace(
        command, "%ESPATH%", Utils::String::replace(Utils::FileSystem::getExePath(), "/", "\\"));
    command = Utils::String::replace(command, "%EMUDIR%",
                                     Utils::FileSystem::getEscapedPath(Utils::FileSystem::getParent(
                                         Utils::String::replace(emulator.first, "\"", ""))));
    command = FileDataDetail::substituteGameDirectoryVariables(
        command, Utils::FileSystem::getParent(romPathRaw), true);
#else
    command = Utils::String::replace(command, "%ESPATH%", Utils::FileSystem::getExePath());
    command = Utils::String::replace(command, "%EMUDIR%",
                                     Utils::FileSystem::getEscapedPath(Utils::FileSystem::getParent(
                                         Utils::String::replace(emulator.first, "\\", ""))));
    command = FileDataDetail::substituteGameDirectoryVariables(
        command, Utils::FileSystem::getParent(romPathRaw), false);
#endif

    // Trim any leading and trailing whitespace characters as they could cause launch issues.
    command = Utils::String::trim(command);

#if defined(DEINIT_ON_LAUNCH)
    runInBackground = false;
#endif

    // swapBuffers() is called here to turn the screen black to eliminate some potential
    // flickering and to avoid showing the game launch message briefly when returning
    // from the game.
    if (!runInBackground)
        swapLaunchBuffers();

    Scripting::fireEvent("game-start", romPath, getSourceFileData()->metadata.get("name"),
                         getSourceFileData()->getSystem()->getName(),
                         getSourceFileData()->getSystem()->getFullName());
    int returnValue {0};

    LOG(LogDebug) << "Raw emulator launch command:";
    LOG(LogDebug) << commandRaw;
#if defined(__ANDROID__)
    LOG(LogInfo) << "Expanded emulator launch arguments:";
    LOG(LogInfo) << "Package: " << androidPackage;
    if (androidActivity != "") {
        LOG(LogInfo) << "Activity: " << androidActivity;
    }
    if (androidAction != "") {
        LOG(LogInfo) << "Action: " << androidAction;
    }
    if (androidCategory != "") {
        LOG(LogInfo) << "Category: " << androidCategory;
    }
    if (androidMimeType != "") {
        LOG(LogInfo) << "MIME type: " << androidMimeType;
    }
    if (androidData != "") {
        LOG(LogInfo) << "Data: " << androidData;
    }
    for (auto& extra : androidExtrasString) {
        LOG(LogInfo) << "Extra name: " << extra.first;
        LOG(LogInfo) << "Extra value: " << extra.second;
    }
    for (auto& extra : androidExtrasStringArray) {
        LOG(LogInfo) << "Extra array name: " << extra.first;
        LOG(LogInfo) << "Extra array value: " << extra.second;
    }
    for (auto& extra : androidExtrasInteger) {
        LOG(LogInfo) << "Extra integer name: " << extra.first;
        LOG(LogInfo) << "Extra integer value: " << extra.second;
    }
    for (auto& extra : androidExtrasBool) {
        LOG(LogInfo) << "Extra bool name: " << extra.first;
        LOG(LogInfo) << "Extra bool value: " << extra.second;
    }

    if (Settings::getInstance()->getBool("RetroArchCoreQueryExperimental") &&
        androidPackage.substr(0, 13) == "com.retroarch") {
        std::string coreFile;

        for (auto& extra : androidExtrasString) {
            if (extra.first == "LIBRETRO")
                coreFile = extra.second;
        }

        if (coreFile != "") {
            const size_t pos {coreFile.find_last_of("/")};

            if (pos != std::string::npos && pos != coreFile.length() - 1) {
                coreFile = coreFile.substr(pos + 1, coreFile.length() - pos);
                LOG(LogInfo) << "Checking whether the RetroArch core \"" << coreFile
                             << "\" is installed";
            }
            else {
                coreFile = "";
            }
        }

        if (coreFile == "") {
            LOG(LogWarning) << "Could not check for installed RetroArch core as no core path "
                               "could be found in launch command";
        }
        else {
            const int returnValue {
                Utils::Platform::Android::checkRACoreInstalled(androidPackage, coreFile)};

            if (returnValue == 1) {
                LOG(LogInfo) << "Emulator core is installed, proceeding with game launch";
            }
            else if (returnValue == 0) {
                LOG(LogError) << "Couldn't launch game, emulator core is not installed";

                window->queueInfoPopup(
                    Utils::String::format(
                        _("ERROR: COULDN'T FIND EMULATOR CORE FILE '%s'"),
                        Utils::String::toUpper(Utils::FileSystem::getFileName(coreFile)).c_str()),
                    6000);
                window->setAllowTextScrolling(true);
                window->setAllowFileAnimation(true);
                return;
            }
            else if (returnValue == -1) {
                LOG(LogWarning) << "Timed out attempting to query RetroArch, proceeding with game "
                                   "launch anyway";
            }
            else if (returnValue == -2) {
                LOG(LogError) << "Unknown issue triggered an exception when querying RetroArch, "
                                 "proceeding with game launch anyway";
            }
        }
    }

#else
    LOG(LogInfo) << "Expanded emulator launch command:";
    LOG(LogInfo) << command;
#endif

#if defined(FLATPAK_BUILD)
    // Break out of the sandbox.
    command = "flatpak-spawn --host " + command;
#endif

    // Integrated launches always wait for the launcher so its exit status can drive the
    // configuration-error and ad-hoc success rules.
    if (integratedLaunch)
        runInBackground = false;

    // Flush the log buffer to es_log.txt, otherwise game launch logging will only be written
    // once we have returned from the game.
    if (!runInBackground) {
        Log::flush();
    }

    // Possibly keep ES-DE running in the background while the game is launched.

    Settings::getInstance()->setInt(
        "GameLaunchTime", static_cast<int>(Utils::Time::DateTime(Utils::Time::now()).getTime()));

    std::string integratedStderr;
#if defined(_WIN64)
    if (integratedLaunch) {
        returnValue = -1;
    }
    else {
        returnValue = Utils::Platform::launchGameWindows(
            Utils::String::stringToWideString(command),
            Utils::String::stringToWideString(startDirectory), runInBackground, hideWindow);
    }
#elif defined(__ANDROID__)
    returnValue = Utils::Platform::Android::launchGame(
        androidPackage, androidActivity, androidAction, androidCategory, androidMimeType,
        androidData, mEnvData->mStartPath, romRaw, androidExtrasString, androidExtrasStringArray,
        androidExtrasInteger, androidExtrasBool, androidActivityFlags, launchOnOtherScreen);
#else
#if defined(DEINIT_ON_LAUNCH)
    returnValue = launchGameWithDisplayHandoff(window, integratedLaunch, command, startDirectory,
                                               integratedStderr);
#else
    if (integratedLaunch) {
        returnValue =
            Utils::Platform::launchGameUnixCaptured(command, startDirectory, integratedStderr);
    }
    else {
        returnValue = Utils::Platform::launchGameUnix(command, startDirectory, runInBackground);
    }
#endif
#endif

    bool integratedConfigurationError {false};
    std::string integratedConfigError;
    bool integratedAdHocFailure {false};
    std::string integratedAdHocPersistError;
    if (integratedLaunch) {
        if (returnValue == 78) {
            integratedConfigurationError = true;
            Configurator::Error parsed;
            if (Configurator::parseErrorText(integratedStderr, parsed)) {
                integratedConfigError = parsed.message;
            }
            else {
                integratedConfigError = Utils::String::trim(integratedStderr);
                if (integratedConfigError.empty()) {
                    integratedConfigError = Utils::String::format(
                        _("the configurator rejected the launch (exit %i)"), returnValue);
                }
            }
            LOG(LogError) << "FileData::launchGame(): configuration error: "
                          << integratedConfigError;
        }
        else if (integratedAdHoc && returnValue == 0) {
            ProfilePresets::Store* store {ProfileMode::presetStore()};
            std::string persistError;
            if (!LaunchPresets::persistAdHocDefault(store, integratedSystem, integratedGameKey,
                                                    integratedOptionSetJson,
                                                    integratedSourcePresetUuid, persistError)) {
                LOG(LogError) << "FileData::launchGame(): could not persist the ad-hoc "
                                 "configuration: "
                              << persistError;
                integratedAdHocPersistError = persistError;
            }
        }
        else if (integratedAdHoc && returnValue != 0) {
            integratedAdHocFailure = true;
        }
    }

    // Notify the user in case of a failed game launch using a popup window.
    if (returnValue != 0) {
        LOG(LogWarning) << "Launch terminated with nonzero return value " << returnValue;

        if (!integratedConfigurationError && !integratedAdHocFailure) {
            window->queueInfoPopup(
                Utils::String::format(_("ERROR LAUNCHING GAME '%s' (ERROR CODE %i)"),
                                      Utils::String::toUpper(metadata.get("name")).c_str(),
                                      returnValue),
                6000);
        }
        window->setAllowTextScrolling(true);
        window->setAllowFileAnimation(true);
    }
    else {
        // Stop showing the game launch notification.
        window->stopInfoPopup();
#if defined(_WIN64)
        // If the RunInBackground setting has been enabled or if the %RUNINBACKGROUND% variable has
        // been set for the specific launch command, then block the video player, stop scrolling
        // game names and descriptions and keep the screensaver from getting activated.
        if (runInBackground)
            window->setLaunchedGame(true);
        else
            // Normalize deltaTime so that the screensaver does not start immediately
            // when returning from the game.
            window->normalizeNextUpdate();
#else
        // For some game systems we need to keep ES-DE running while the game is launched.
        // This blocks the video player, stops the scrolling of game names and descriptions and
        // keeps the screensaver from getting activated.
        if (runInBackground)
            window->setLaunchedGame(true);
        // Normalize deltaTime so that the screensaver does not start immediately
        // when returning from the game.
        window->normalizeNextUpdate();
#endif
    }

    // If running in the background then don't trigger the game-end event, which will instead be
    // triggered in ViewController when manually waking up the application.
    if (!runInBackground) {
        Scripting::fireEvent("game-end", romPath, getSourceFileData()->metadata.get("name"),
                             getSourceFileData()->getSystem()->getName(),
                             getSourceFileData()->getSystem()->getFullName());
    }
    else {
        std::vector<std::string>& gameEndParams {window->getGameEndEventParams()};
        gameEndParams.emplace_back("game-end");
        gameEndParams.emplace_back(romPath);
        gameEndParams.emplace_back(getSourceFileData()->metadata.get("name"));
        gameEndParams.emplace_back(getSourceFileData()->getSystem()->getName());
        gameEndParams.emplace_back(getSourceFileData()->getSystem()->getFullName());
    }

    // Unless we're running in the background while the game is launched, re-enable the text
    // scrolling that was disabled in ViewController. Also poll the system status immediately
    // in case something changed while the game was running.
    if (!runInBackground) {
        window->setAllowTextScrolling(true);
        window->setAllowFileAnimation(true);
        SystemStatus::getInstance().setPollImmediately(true);
    }

    // Update number of times the game has been launched.
    FileData* gameToUpdate {getSourceFileData()};

    const int timesPlayed {gameToUpdate->metadata.getInt("playcount") + 1};
    gameToUpdate->metadata.set("playcount", std::to_string(static_cast<long long>(timesPlayed)));

    // This sets the lastplayed and playtime metadata values.
    if (!runInBackground)
        updateLaunchPlayMetadata(*this);

    // We make an explicit call to close the launch screen instead of waiting for
    // AnimationController to do it as that would be done too late. This is so because on
    // gamelist reload the helpsystem uses the state of the launch screen to select between
    // the dimmed and undimmed element properties.
    window->closeLaunchScreen();

    CollectionSystemsManager::getInstance()->refreshCollectionSystems(gameToUpdate);
    gameToUpdate->mSystem->onMetaDataSavePoint();

    if (integratedConfigurationError) {
        window->pushGui(new GuiMsgBox(std::string {_("CONFIGURATION ERROR")} + "\n\n" +
                                      integratedConfigError));
    }
    else if (integratedAdHocFailure) {
        const bool editedAdHoc {integratedEditedAdHoc};
        const std::string system {integratedSystem};
        const std::string gameKey {integratedGameKey};
        const std::string sourceUuid {integratedSourcePresetUuid};
        const std::string launcherLabel {integratedLauncherLabel};
        const std::string optionSetJson {integratedOptionSetJson};
        const int exitStatus {returnValue};
        FileData* game {this};
        const std::string dialogText {Utils::String::format(
            _("AD-HOC LAUNCH FAILED\n\nEXIT STATUS %i"), exitStatus)};
        const std::function<void()> resetCallback {
            [editedAdHoc, system, gameKey, game] {
                if (editedAdHoc) {
                    // The edited copy was never persisted, so the previous game default is
                    // still intact; discarding the copy is enough.
                    return;
                }
                ProfilePresets::Store* store {ProfileMode::presetStore()};
                std::string resetError;
                if (!LaunchPresets::discardAdHocDefault(store, system, gameKey, resetError)) {
                    LOG(LogWarning) << "FileData::launchGame(): could not discard the ad-hoc "
                                       "configuration: "
                                    << resetError;
                }
                ViewController::getInstance()->onFileChanged(game, true);
            }};
        const std::function<void()> reconfigureCallback {
            [game, sourceUuid, launcherLabel, optionSetJson] {
                std::string openError;
                if (!OptionEditor::openAdHoc(game, sourceUuid, launcherLabel, optionSetJson,
                                             openError)) {
                    if (!openError.empty()) {
                        LOG(LogWarning) << "FileData::launchGame(): could not reopen the option "
                                           "editor: "
                                        << openError;
                    }
                }
            }};
        window->pushGui(new GuiMsgBox(dialogText, _("RESET"), resetCallback, _("RECONFIGURE"),
                                      reconfigureCallback));
    }
    else if (!integratedAdHocPersistError.empty()) {
        window->pushGui(new GuiMsgBox(std::string {_("THE AD-HOC CONFIGURATION COULD NOT BE "
                                                     "SAVED")} +
                                      "\n\n" + integratedAdHocPersistError));
    }
}

const std::pair<std::string, FileData::findEmulatorResult> FileData::findEmulator(
    std::string& command, const bool preCommand)
{
    // Extract the emulator executable from the launch command string. There are two ways
    // that the emulator can be defined in es_systems.xml, either using the find rules in
    // es_find_rules.xml or via the explicit emulator name. In the former case, we
    // need to process any configured systempath and staticpath rules (and for Windows also
    // winregistrypath and winregistryvalue rules), and in the latter case we simply search
    // for the emulator in the system path.

    std::string emuExecutable;
    std::string exePath;

    // Method 1, emulator is defined using find rules:

#if defined(_WIN64)
    std::vector<std::string> emulatorWinRegistryPaths;
    std::vector<std::string> emulatorWinRegistryValues;
#endif
#if defined(__ANDROID__)
    std::vector<std::string> emulatorAndroidPackages;
#endif
    std::vector<std::string> emulatorSystemPaths;
    std::vector<std::string> emulatorStaticPaths;
    std::string emulatorEntry;
    size_t startPos {0};
    size_t endPos {0};

    if (preCommand) {
        if ((startPos = command.find("%PRECOMMAND_")) != std::string::npos) {
            endPos = command.find("%", startPos + 1);
            if (endPos != std::string::npos)
                emulatorEntry = command.substr(startPos + 12, endPos - startPos - 12);
        }
    }
    else {
        if ((startPos = command.find("%EMULATOR_")) != std::string::npos) {
            endPos = command.find("%", startPos + 1);
            if (endPos != std::string::npos)
                emulatorEntry = command.substr(startPos + 10, endPos - startPos - 10);
        }
    }

    if (emulatorEntry != "") {
#if defined(_WIN64)
        emulatorWinRegistryPaths =
            SystemData::sFindRules.get()->mEmulators[emulatorEntry].winRegistryPaths;
        emulatorWinRegistryValues =
            SystemData::sFindRules.get()->mEmulators[emulatorEntry].winRegistryValues;
#endif
#if defined(__ANDROID__)
        emulatorAndroidPackages =
            SystemData::sFindRules.get()->mEmulators[emulatorEntry].androidPackages;
#endif
        emulatorSystemPaths = SystemData::sFindRules.get()->mEmulators[emulatorEntry].systemPaths;

        emulatorStaticPaths = SystemData::sFindRules.get()->mEmulators[emulatorEntry].staticPaths;
    }

    // Error handling in case of no emulator find rule.
#if defined(_WIN64)
    if (emulatorEntry != "" && emulatorWinRegistryPaths.empty() &&
        emulatorWinRegistryValues.empty() && emulatorSystemPaths.empty() &&
        emulatorStaticPaths.empty())
#elif defined(__ANDROID__)
    if (emulatorEntry != "" && emulatorAndroidPackages.empty() && emulatorSystemPaths.empty() &&
        emulatorStaticPaths.empty())
#else
    if (emulatorEntry != "" && emulatorSystemPaths.empty() && emulatorStaticPaths.empty())
#endif
        return std::make_pair(emulatorEntry, FileData::findEmulatorResult::NO_RULES);

#if defined(_WIN64)
    for (std::string& path : emulatorWinRegistryPaths) {
        // Search for the emulator using the App Paths keys in the Windows Registry.
        const std::string& registryKeyPath {
            "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + path};

        HKEY registryKey;
        LSTATUS keyStatus {-1};
        LSTATUS pathStatus {-1};
        std::wstring registryPath(1024, 0);
        DWORD pathSize {1024};

        // First look in HKEY_CURRENT_USER.
        keyStatus = RegOpenKeyExW(HKEY_CURRENT_USER,
                                  Utils::String::stringToWideString(registryKeyPath).c_str(), 0,
                                  KEY_QUERY_VALUE, &registryKey);

        // If not found, then try in HKEY_LOCAL_MACHINE.
        if (keyStatus != ERROR_SUCCESS) {
            keyStatus = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                      Utils::String::stringToWideString(registryKeyPath).c_str(), 0,
                                      KEY_QUERY_VALUE, &registryKey);
        }

        // If the key exists, then try to retrieve its default value.
        if (keyStatus == ERROR_SUCCESS) {
            pathStatus = RegGetValue(registryKey, nullptr, nullptr, RRF_RT_REG_SZ, nullptr,
                                     &registryPath[0], &pathSize);
            registryPath.erase(std::find(registryPath.begin(), registryPath.end(), '\0'),
                               registryPath.end());
        }
        else {
            RegCloseKey(registryKey);
            continue;
        }

        // That a value was found does not guarantee that the emulator actually exists, so
        // check for that as well.
        if (pathStatus == ERROR_SUCCESS) {
            if (Utils::FileSystem::isRegularFile(Utils::String::wideStringToString(registryPath)) ||
                Utils::FileSystem::isSymlink(Utils::String::wideStringToString(registryPath))) {
                LOG(LogDebug) << "FileData::findEmulator(): "
                              << (preCommand ? "Pre-command" : "Emulator")
                              << " found via winregistrypath rule";
                exePath = Utils::FileSystem::getEscapedPath(
                    Utils::String::wideStringToString(registryPath));
                command.replace(startPos, endPos - startPos + 1, exePath);
                RegCloseKey(registryKey);
                return std::make_pair(exePath, FileData::findEmulatorResult::FOUND_FILE);
            }
        }
        RegCloseKey(registryKey);
    }

    for (std::string& value : emulatorWinRegistryValues) {
        // If the pipe character is found, then the string following this should be appended
        // to the key value, assuming the key is found.
        std::string appendString;
        const size_t pipePos {value.find('|')};

        if (pipePos != std::string::npos) {
            appendString = value.substr(pipePos + 1, std::string::npos);
            value = value.substr(0, pipePos);
        }

        // Search for the defined value in the Windows Registry.
        const std::string& registryValueKey {
            Utils::String::replace(Utils::FileSystem::getParent(value), "/", "\\")};
        const std::string& registryValue {Utils::FileSystem::getFileName(value)};

        HKEY registryKey;
        LSTATUS keyStatus {-1};
        LSTATUS pathStatus {-1};
        std::wstring path(1024, 0);
        DWORD pathSize {1024};

        // First look in HKEY_CURRENT_USER.
        keyStatus = RegOpenKeyExW(HKEY_CURRENT_USER,
                                  Utils::String::stringToWideString(registryValueKey).c_str(), 0,
                                  KEY_QUERY_VALUE, &registryKey);

        // If not found, then try in HKEY_LOCAL_MACHINE.
        if (keyStatus != ERROR_SUCCESS) {
            keyStatus = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                      Utils::String::stringToWideString(registryValueKey).c_str(),
                                      0, KEY_QUERY_VALUE, &registryKey);
        }

        // If the key exists, then try to retrieve the defined value.
        if (keyStatus == ERROR_SUCCESS) {
            pathStatus = RegGetValueW(registryKey, nullptr,
                                      Utils::String::stringToWideString(registryValue).c_str(),
                                      RRF_RT_REG_SZ, nullptr, &path[0], &pathSize);
            path.erase(std::find(path.begin(), path.end(), '\0'), path.end());
        }
        else {
            RegCloseKey(registryKey);
            continue;
        }

        if (path.empty()) {
            RegCloseKey(registryKey);
            continue;
        }

        if (!appendString.empty())
            path.append(Utils::String::stringToWideString(appendString));

        // That a value was found does not guarantee that the emulator actually exists,
        // so check for that as well.
        if (pathStatus == ERROR_SUCCESS) {
            if (Utils::FileSystem::isRegularFile(Utils::String::wideStringToString(path)) ||
                Utils::FileSystem::isSymlink(Utils::String::wideStringToString(path))) {
                LOG(LogDebug) << "FileData::findEmulator(): "
                              << (preCommand ? "Pre-command" : "Emulator")
                              << " found via winregistryvalue rule";
                exePath =
                    Utils::FileSystem::getEscapedPath(Utils::String::wideStringToString(path));
                command.replace(startPos, endPos - startPos + 1, exePath);
                RegCloseKey(registryKey);
                return std::make_pair(exePath, FileData::findEmulatorResult::FOUND_FILE);
            }
        }
        RegCloseKey(registryKey);
    }
#endif

#if defined(__ANDROID__)
    for (std::string& androidpackage : emulatorAndroidPackages) {
        // If a forward slash character is present in the androidpackage entry it means an explicit
        // Intent activity should be used rather than the default one. The checkEmulatorInstalled()
        // Java function will check for the activity as well and if it's not found it flags the
        // overall emulator entry as not found.
        std::string packageName {androidpackage};
        std::string activity;
        size_t separatorPos {packageName.find('/')};

        if (separatorPos != std::string::npos) {
            activity = packageName.substr(separatorPos + 1);
            packageName = packageName.substr(0, separatorPos);
        }

        if (Utils::Platform::Android::checkEmulatorInstalled(packageName, activity)) {
            return std::make_pair(androidpackage,
                                  FileData::findEmulatorResult::FOUND_ANDROID_PACKAGE);
        }
    }
#endif

    for (std::string& path : emulatorSystemPaths) {
#if defined(_WIN64)
        std::wstring pathWide {Utils::String::stringToWideString(path)};
        // Search for the emulator using the PATH environment variable.
        DWORD size {SearchPathW(nullptr, pathWide.c_str(), L".exe", 0, nullptr, nullptr)};

        if (size) {
            std::vector<wchar_t> pathBuffer(static_cast<size_t>(size) + 1);
            wchar_t* fileName {nullptr};

            SearchPathW(nullptr, pathWide.c_str(), L".exe", size + 1, pathBuffer.data(), &fileName);
            std::wstring pathString {pathBuffer.data()};

            if (pathString.length()) {
                exePath = Utils::String::wideStringToString(
                    pathString.substr(0, pathString.size() - std::wstring(fileName).size()));
                exePath.pop_back();
            }
        }
        if (exePath != "") {
            LOG(LogDebug) << "FileData::findEmulator(): "
                          << (preCommand ? "Pre-command" : "Emulator")
                          << " found via systempath rule";
            exePath += "\\" + path;
            exePath = Utils::FileSystem::getEscapedPath(exePath);
            command.replace(startPos, endPos - startPos + 1, exePath);
            return std::make_pair(exePath, FileData::findEmulatorResult::FOUND_FILE);
        }
#else
        exePath = Utils::FileSystem::getPathToBinary(path);
        if (exePath != "") {
            LOG(LogDebug) << "FileData::findEmulator(): "
                          << (preCommand ? "Pre-command" : "Emulator")
                          << " found via systempath rule";
            exePath += "/" + path;
            command.replace(startPos, endPos - startPos + 1, exePath);
            return std::make_pair(exePath, FileData::findEmulatorResult::FOUND_FILE);
        }
#endif
    }

    for (std::string& path : emulatorStaticPaths) {
        // If a pipe character is present in the staticpath entry it means we should substitute
        // the emulator with whatever is defined after the pipe character.
        std::string replaceCommand;
        const size_t pipePos {path.find('|')};

        if (pipePos != std::string::npos) {
            replaceCommand = path.substr(pipePos + 1);
            path = path.substr(0, pipePos);
        }

        path = Utils::FileSystem::expandHomePath(path);
        // If %ESPATH% is used for the rule, then expand it to the binary directory of ES-DE.
        path = Utils::String::replace(path, "%ESPATH%", Utils::FileSystem::getExePath());
        // Likewise for the %ROMPATH% variable which expands to the configured ROM directory.
        path = Utils::String::replace(path, "%ROMPATH%", getROMDirectory());

        // Find the first matching file if a wildcard was used for the emulator entry.
        if (path.find('*') != std::string::npos) {
#if defined(_WIN64)
            Utils::FileSystem::StringList files {
                Utils::FileSystem::getMatchingFiles(Utils::String::replace(path, "\\", "/"))};
            if (files.size() > 0)
                path = Utils::String::replace(files.front(), "/", "\\");
#else
            Utils::FileSystem::StringList files {Utils::FileSystem::getMatchingFiles(path)};
            if (files.size() > 0)
                path = files.front();
#endif
        }

        if (Utils::FileSystem::isRegularFile(path) || Utils::FileSystem::isSymlink(path)) {
            LOG(LogDebug) << "FileData::findEmulator(): "
                          << (preCommand ? "Pre-command" : "Emulator")
                          << " found via staticpath rule";
            if (replaceCommand == "") {
                exePath = Utils::FileSystem::getEscapedPath(path);
            }
            else {
                LOG(LogDebug) << "FileData::findEmulator(): Replacing emulator in "
                                 "staticpath rule with explicitly defined command";
                exePath = replaceCommand;
            }
            command.replace(startPos, endPos - startPos + 1, exePath);
            return std::make_pair(exePath, FileData::findEmulatorResult::FOUND_FILE);
        }
    }

    // Method 2, exact emulator name:

    // If %ESPATH% is used, then expand it to the binary directory of ES-DE.
    command = Utils::String::replace(command, "%ESPATH%", Utils::FileSystem::getExePath());

    // If the first character is a quotation mark, then we need to extract up to the
    // next quotation mark, otherwise we'll only extract up to the first space character.
    if (command.front() == '\"') {
        const std::string& emuTemp {command.substr(1, std::string::npos)};
        emuExecutable = emuTemp.substr(0, emuTemp.find('"'));
    }
    else {
        emuExecutable = command.substr(0, command.find(' '));
    }

    if (emuExecutable.find('*') != std::string::npos) {
        Utils::FileSystem::StringList files {Utils::FileSystem::getMatchingFiles(emuExecutable)};
        if (files.size() > 0) {
            command = Utils::String::replace(command, emuExecutable, files.front());
            emuExecutable = files.front();
        }
    }

#if defined(_WIN64)
    std::wstring emuExecutableWide {Utils::String::stringToWideString(emuExecutable)};
    // Search for the emulator using the PATH environment variable.
    const DWORD size {
        SearchPathW(nullptr, emuExecutableWide.c_str(), L".exe", 0, nullptr, nullptr)};

    if (size) {
        std::vector<wchar_t> pathBuffer(static_cast<size_t>(size) + 1);
        wchar_t* fileName {nullptr};

        SearchPathW(nullptr, emuExecutableWide.c_str(), L".exe", size + 1, pathBuffer.data(),
                    &fileName);

        exePath = Utils::String::wideStringToString(pathBuffer.data());
    }
#elif !defined(__ANDROID__)
    if (Utils::FileSystem::isRegularFile(emuExecutable) ||
        Utils::FileSystem::isSymlink(emuExecutable)) {
        exePath = Utils::FileSystem::getEscapedPath(emuExecutable);
    }
    else {
        exePath =
            Utils::FileSystem::getEscapedPath(Utils::FileSystem::getPathToBinary(emuExecutable));
        if (exePath != "")
            exePath += "/" + emuExecutable;
    }
#endif

    if (exePath.empty())
        return std::make_pair("", FileData::findEmulatorResult::NOT_FOUND);
    else
        return std::make_pair(exePath, FileData::findEmulatorResult::FOUND_FILE);
}

CollectionFileData::CollectionFileData(FileData* file, SystemData* system)
    : FileData(file->getSourceFileData()->getType(),
               file->getSourceFileData()->getPath(),
               file->getSourceFileData()->getSystemEnvData(),
               system)
{
    // We use this constructor to create a clone of the filedata, and change its system.
    mSourceFileData = file->getSourceFileData();
    mParent = nullptr;
    metadata = mSourceFileData->metadata;
    mSystemName = mSourceFileData->getSystem()->getName();
}

CollectionFileData::~CollectionFileData()
{
    // Need to remove collection file data at the collection object destructor.
    if (mParent)
        mParent->removeChild(this);
    mParent = nullptr;
}
