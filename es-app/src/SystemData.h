//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SystemData.h
//
//  Provides data structures for the game systems and populates and indexes them based
//  on the configuration in es_systems.xml as well as the presence of game ROM files.
//  Also provides functions to read and write to the gamelist files and to handle theme
//  loading.
//

#ifndef ES_APP_SYSTEM_DATA_H
#define ES_APP_SYSTEM_DATA_H

#include "PlatformId.h"
#include "SystemCommand.h"
#include "ThemeData.h"
#include "profiles/ProfileRecordKey.h"
#include "profiles/ProfileStateStore.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#if !defined(_WIN64)
#include <sys/types.h>
#endif

namespace ProfileState
{
    class Store;
}

class FileData;
class FileFilterIndex;
class ThemeData;
class GuiGameImporter;
class SystemData;

struct SystemEnvironmentData {
    std::string mStartPath;
    std::vector<std::string> mSearchExtensions;
    std::vector<LaunchCommand> mLaunchCommands;
    std::vector<PlatformIds::PlatformId> mPlatformIds;
};

// The ancestor directories of the folder currently being populated, used to recognise a symlink
// cycle without following it. POSIX identifies a directory by its (device, inode) pair; Windows
// has no public equivalent, so the canonical path is recorded and compared with
// std::filesystem::equivalent().
#if defined(_WIN64)
using DirectoryAncestors = std::set<std::string>;
#else
using DirectoryAncestors = std::set<std::pair<dev_t, ino_t>>;
#endif

class FindRules
{
public:
    FindRules();

    void loadFindRules();

private:
    struct EmulatorRules {
#if defined(_WIN64)
        std::vector<std::string> winRegistryPaths;
        std::vector<std::string> winRegistryValues;
#elif defined(__ANDROID__)
        std::vector<std::string> androidPackages;
#endif
        std::vector<std::string> systemPaths;
        std::vector<std::string> staticPaths;
    };

    struct CoreRules {
        std::vector<std::string> corePaths;
    };

    std::map<std::string, struct EmulatorRules> mEmulators;
    std::map<std::string, struct CoreRules> mCores;

    friend FileData;
};

class ImportRules
{
public:
    ImportRules();

    void loadImportRules();

private:
    struct ImportRuleDirectory {
        std::string path;
        std::string filter;
        bool recursive;
        bool gamesOnly;

        ImportRuleDirectory()
            : recursive {false}
            , gamesOnly {false}
        {
        }
    };

    struct ImportRule {
        std::string ruleName;
        std::string ruleType;
        std::string fullName;
        std::string extension;
        std::vector<ImportRuleDirectory> directories;
        bool validSystem;

        ImportRule()
            : validSystem {false}
        {
        }
    };

    std::map<std::string, struct ImportRule> mSystems;

    friend GuiGameImporter;
    friend SystemData;
};

class SystemData
{
public:
    SystemData(const std::string& name,
               const std::string& fullName,
               const std::string& sortName,
               SystemEnvironmentData* envData,
               const std::string& themeFolder,
               bool CollectionSystem = false,
               bool CustomCollectionSystem = false);

    ~SystemData();

    FileData* getRootFolder() const { return mRootFolder; }
    FileData* getPortsRootFolder() const { return mPortsRootFolder; }
    std::vector<FileData*> getAllRootFolders() const;
    const std::string& getName() const { return mName; }
    const std::string& getFullName() const { return mFullName; }
    const std::string& getSortName() const { return mSortName; }
    const std::string& getStartPath() const { return mEnvData->mStartPath; }
    const std::string& getPortsStartPath() const;
    const std::vector<std::string>& getShadowedPortPaths() const { return mShadowedPortPaths; }
    void recordShadowedPortPath(const std::string& relativePath)
    {
        if (std::find(mShadowedPortPaths.cbegin(), mShadowedPortPaths.cend(), relativePath) ==
            mShadowedPortPaths.cend())
            mShadowedPortPaths.emplace_back(relativePath);
    }
    const std::vector<std::string>& getExtensions() const { return mEnvData->mSearchExtensions; }
    const std::string& getThemeFolder() const { return mThemeFolder; }
    SystemEnvironmentData* getSystemEnvData() const { return mEnvData; }
    SystemEnvironmentData* getPortSystemEnvData() const { return mPortEnvData; }
    const std::vector<PlatformIds::PlatformId>& getPlatformIds() const
    {
        return mEnvData->mPlatformIds;
    }
    bool hasPlatformId(PlatformIds::PlatformId id)
    {
        if (!mEnvData)
            return false;
        return std::find(mEnvData->mPlatformIds.cbegin(), mEnvData->mPlatformIds.cend(), id) !=
               mEnvData->mPlatformIds.cend();
    }

    const std::shared_ptr<ThemeData> getTheme() const { return mTheme; }

    std::string getGamelistPath(bool forWrite) const;
    std::string getThemePath() const;

    std::pair<unsigned int, unsigned int> getDisplayedGameCount() const;
    const bool getFlattenFolders() const { return mFlattenFolders; }
    const bool getPortsFlattenFolders() const { return mPortsFlattenFolders; }
    const bool getScrapeFlag() const { return mScrapeFlag; }
    void setScrapeFlag(bool scrapeflag) { mScrapeFlag = scrapeflag; }

    const std::string& getAlternativeEmulator() const { return mAlternativeEmulator; }
    void setAlternativeEmulator(const std::string& command) { mAlternativeEmulator = command; }
    const bool getLaunchOnOtherScreen() const { return mLaunchOnOtherScreen; }
    void setLaunchOnOtherScreen(bool state) { mLaunchOnOtherScreen = state; }
    // Profile mode: writes the current preference to the personal state store and flushes it.
    // The invalid-entry marker is a display state and is refused, never stored (design 6.3).
    // Legacy mode callers keep using the gamelist writer.
    void storeAlternativeEmulator();
    void storeLaunchOnOtherScreen();
    std::string getLaunchCommandFromLabel(const std::string& label);

    static void deleteSystems();
    // Loads the systems configuration file(s) at getConfigPath() and creates the systems.
    static bool loadConfig();
    static std::vector<std::string> getConfigPath();
    // Parses an optional es_systems_sorting.xml file.
    static void loadSortingConfig();

    // Generates the game system directories and information files based on es_systems.xml.
    static bool createSystemDirectories();

    static inline std::vector<SystemData*> sSystemVector;
    // Non-collection game systems that only have visible entries under ports/<name>. They stay
    // outside sSystemVector so sSystemVector remains the exact displayed carousel.
    static inline std::vector<SystemData*> sHiddenGameSystems;
    // Virtual Ports smart folder system owned by SystemData (also placed in sSystemVector when
    // non-empty so sSystemVector remains the exact displayed carousel).
    static inline SystemData* sPortsSystem {nullptr};
    static SystemData* getPortsSystem() { return sPortsSystem; }
    static bool isHiddenGameSystem(const SystemData* system);
    // Builds, refreshes, or removes sPortsSystem based on allGameSystems()'s port roots.
    static void refreshPortsSystem();
    // Displayed non-collection game systems followed by sHiddenGameSystems, deterministic order.
    static std::vector<SystemData*> allGameSystems();
    // Returns <romsRoot>/ports/<systemName>, or "" when systemName is "ports" or startPath has
    // no valid parent outside a ports/ directory.
    static std::string portsDirectoryForSystem(const std::string& startPath,
                                               const std::string& systemName);
    static bool hasVisibleGames(const FileData* root);
    static inline std::unique_ptr<FindRules> sFindRules;
    static inline std::unique_ptr<ImportRules> sImportRules;
    static inline bool sStartupExitSignal {false};

    const bool isCollection() const { return mIsCollectionSystem; }
    const bool isCustomCollection() const { return mIsCustomCollectionSystem; }
    const bool isGroupedCustomCollection() const { return mIsGroupedCustomCollectionSystem; }
    void setIsGroupedCustomCollection(bool isGroupedCustom)
    {
        mIsGroupedCustomCollectionSystem = isGroupedCustom;
    };
    const bool isGameSystem() const { return mIsGameSystem; }

    static SystemData* getSystemByName(const std::string& systemName);
    SystemData* getNext() const;
    SystemData* getPrev() const;
    static SystemData* getRandomSystem(const SystemData* currentSystem);
    FileData* getRandomGame(const FileData* currentGame = nullptr, bool gameSelectorMode = false);
    FileData* getPlaceholder() { return mPlaceholder; }

    void sortSystem(bool reloadGamelist = true, bool jumpToFirstRow = false);

    // Load or reload theme.
    void loadTheme(ThemeTriggers::TriggerType trigger);

    FileFilterIndex* getIndex() { return mFilterIndex; }
    void onMetaDataSavePoint();
    void writeMetaData();

    // Profile mode: captures every pending node change of this system into the store and flushes
    // it. Returns the store's result, with the reason when the write failed. In legacy mode, and
    // for collection systems, it does nothing.
    ProfileState::FlushResult flushPersonalState();
    // Profile mode: captures the pending node changes without writing. Called before a tree is
    // torn down; the store keeps them until the next flush. Returns the reason when a value could
    // not be stored, empty otherwise.
    std::string capturePersonalState();
    // Profile mode: captures every live system. Collection systems own no store.
    static void captureAllPersonalStates();
    // Logs a failed personal-state write and shows the reason when a window exists.
    static void reportPersonalFlushFailure(const std::string& system, const std::string& reason);

    // The personal state store for this system. Nullptr in legacy mode and for collection systems.
    ProfileState::Store* personalStore() const { return mPersonalStore; }

    void setupSystemSortType(FileData* rootFolder);

private:
    std::string mName;
    std::string mFullName;
    std::string mSortName;
    SystemEnvironmentData* mEnvData;
    SystemEnvironmentData* mPortEnvData {nullptr};
    std::string mAlternativeEmulator;
    std::string mThemeFolder;
    std::shared_ptr<ThemeData> mTheme;

    bool mIsCollectionSystem;
    bool mIsCustomCollectionSystem;
    bool mIsGroupedCustomCollectionSystem;
    bool mIsGameSystem;
    bool mScrapeFlag; // Only used by scraper GUI to remember which systems to scrape.
    bool mFlattenFolders;
    bool mPortsFlattenFolders {false};
    bool mLaunchOnOtherScreen;

    bool populateFolder(FileData* folder, SystemEnvironmentData* envData, bool& flattenFolders);
    bool populateFolder(FileData* folder,
                        DirectoryAncestors& ancestors,
                        SystemEnvironmentData* envData,
                        bool& flattenFolders);
    void indexAllGameFilters(const FileData* folder);
    void setIsGameSystemStatus();

    FileFilterIndex* mFilterIndex;

    FileData* mRootFolder;
    FileData* mPortsRootFolder {nullptr};
    std::vector<std::string> mShadowedPortPaths;
    FileData* mPlaceholder;

    // Profile mode only. Owned by ProfileMode and kept for the whole process.
    ProfileState::Store* mPersonalStore {nullptr};

    void loadPersonalState();
    void applyPersonalState(FileData* record);
    void pruneHiddenEntries();
    std::optional<ProfileRecordKey> personalKey(FileData& record) const;
};

#endif // ES_APP_SYSTEM_DATA_H
