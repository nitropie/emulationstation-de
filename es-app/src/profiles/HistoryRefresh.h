//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  HistoryRefresh.h
//
//  The live-refresh contract for configuration history. One authoritative table maps
//  every ui_settings key the menus write to the effects its menu callback performs. The table is
//  derived from the menu callbacks in es-app/src/guis/*.cpp; es-app/tests/menu_effects_check.py
//  re-checks the setter tables against GuiSettings.h. Each group's source line is in the comments
//  below.
//
//  5b caller obligations: the flags returned by a restore are copied onto the caller's
//  GuiSettings (setNeedsReloading, setNeedsSorting, setNeedsSortingCollections,
//  setNeedsCollectionsUpdate, setNeedsResetFilters, setNeedsGoToStart, setNeedsGoToSystem,
//  setNeedsRescanROMDirectory, and the status-components refresh), and the direct-call effects are
//  wired to the existing calls: Locale -> Utils::Localization::setLocale (GuiMenu.cpp:763),
//  UiMode -> UIModeController::setCurrentUIMode (GuiMenu.cpp:1040), ThemeTransitions ->
//  ThemeData::setThemeTransitions (GuiMenu.cpp:574), MenuColors -> ViewController::setMenuColors
//  (GuiMenu.cpp:931), ReloadAll -> ViewController::reloadAll (GuiMenu.cpp:1894), and the
//  background invalidate. Audio output is not a ui_settings key (AudioOutputManager keeps the Pulse
//  default), so it never fires. Keys with neither a flag nor a call are listed with kNoFlag and
//  kNoDirect: that is an explicit "no live effect", not an omission.
//

#ifndef ES_APP_PROFILES_HISTORY_REFRESH_H
#define ES_APP_PROFILES_HISTORY_REFRESH_H

#include "MetaData.h"
#include "profiles/ProfileRecordKey.h"
#include "profiles/ProfileStateStore.h"

#include "rapidjson/document.h"

#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

class SystemData;

namespace ProfileHistory
{
    enum UiFlag : unsigned {
        kNoFlag = 0,
        kReloading = 1u << 0,
        kSorting = 1u << 1,
        kSortingCollections = 1u << 2,
        kCollectionsUpdate = 1u << 3,
        kResetFilters = 1u << 4,
        kGoToStart = 1u << 5,
        kGoToSystem = 1u << 6,
        kRescanROMDirectory = 1u << 7,
        kUpdateStatusComponents = 1u << 8,
        kCloseMenu = 1u << 9,
        kClearHelpPromptsImageCache = 1u << 10,
        kGoToGroupedCollections = 1u << 11,
    };

    enum UiDirect : unsigned {
        kNoDirect = 0,
        kLocale = 1u << 0,
        kUiMode = 1u << 1,
        kThemeTransitions = 1u << 2,
        kMenuColors = 1u << 3,
        kReloadAll = 1u << 4,
        kInvalidateBackground = 1u << 5,
        kAudioOutput = 1u << 6,
    };

    // Every GuiSettings setter that can follow a ui_settings write, derived from
    // es-app/src/guis/GuiSettings.h. setNeedsSaving and setNeedsCloseMenu are menu mechanics and
    // are deliberately absent; es-app/tests/menu_effects_check.py pins this list against
    // GuiSettings.h so a new setter cannot be forgotten.
    struct UiFlagSetter {
        const char* setter;
        unsigned flag;
    };

    inline const std::vector<UiFlagSetter>& uiFlagSetters()
    {
        static const std::vector<UiFlagSetter> table {
        {"setInvalidateCachedBackground", kInvalidateBackground},
        {"setNeedsClearHelpPromptsImageCache", kClearHelpPromptsImageCache},
        {"setNeedsCollectionsUpdate", kCollectionsUpdate},
        {"setNeedsGoToGroupedCollections", kGoToGroupedCollections},
        {"setNeedsGoToStart", kGoToStart},
        {"setNeedsGoToSystem", kGoToSystem},
        {"setNeedsReloading", kReloading},
        {"setNeedsRescanROMDirectory", kRescanROMDirectory},
        {"setNeedsResetFilters", kResetFilters},
        {"setNeedsSorting", kSorting},
        {"setNeedsSortingCollections", kSortingCollections},
        {"setNeedsUpdateStatusComponents", kUpdateStatusComponents},
        };
        return table;
    }

    // The screen-side mirror of Effects.flags: one bool per UiFlag bit. The screens copy these
    // onto themselves through the GuiSettings setters when a restore commits.
    struct ScreenFlags {
        bool reloading {false};
        bool sorting {false};
        bool sortingCollections {false};
        bool collectionsUpdate {false};
        bool resetFilters {false};
        bool goToStart {false};
        bool goToSystem {false};
        bool rescanROMDirectory {false};
        bool updateStatusComponents {false};
        bool clearHelpPromptsImageCache {false};
        bool goToGroupedCollections {false};
    };

    struct ScreenFlagRow {
        unsigned flag;
        bool ScreenFlags::*field;
    };

    // One table, next to uiFlagSetters(), mapping every UiFlag bit to its ScreenFlags field. A
    // test pins that the table covers every bit exactly once.
    inline const std::vector<ScreenFlagRow>& screenFlagRows()
    {
        static const std::vector<ScreenFlagRow> table {
            {kReloading, &ScreenFlags::reloading},
            {kSorting, &ScreenFlags::sorting},
            {kSortingCollections, &ScreenFlags::sortingCollections},
            {kCollectionsUpdate, &ScreenFlags::collectionsUpdate},
            {kResetFilters, &ScreenFlags::resetFilters},
            {kGoToStart, &ScreenFlags::goToStart},
            {kGoToSystem, &ScreenFlags::goToSystem},
            {kRescanROMDirectory, &ScreenFlags::rescanROMDirectory},
            {kUpdateStatusComponents, &ScreenFlags::updateStatusComponents},
            {kClearHelpPromptsImageCache, &ScreenFlags::clearHelpPromptsImageCache},
            {kGoToGroupedCollections, &ScreenFlags::goToGroupedCollections},
        };
        return table;
    }

    // Applies the set bits of `effectsFlags` to `flags`. Applying 0 sets nothing.
    inline void applyFlags(unsigned effectsFlags, ScreenFlags& flags)
    {
        for (const ScreenFlagRow& row : screenFlagRows())
            flags.*(row.field) = (effectsFlags & row.flag) != 0;
    }

    // The goToSystem flag needs a real target: GuiSettings runs ViewController::goToSystem with
    // it on close, and a null target is not safe. Prefer the system currently shown, then the
    // first system, else return nullptr and the caller drops the flag.
    inline SystemData* goToSystemTarget(SystemData* current,
                                 const std::vector<SystemData*>& systems)
    {
        if (current != nullptr)
            return current;
        return systems.empty() ? nullptr : systems.front();
    }

    struct UiEffect {
        const char* key;
        unsigned flags;
        unsigned direct;
    };

    // setNeedsSaving and setNeedsCloseMenu are menu mechanics, not restore effects, so they are
    // not flags here. MenuColorScheme's row is the one hand correction to the extraction: its
    // setMenuColors call sits outside the 40-line window (GuiMenu.cpp:931).
    //
    // The table below: key, GuiSettings needs-flags, direct calls. Each derived row cites the file
    // and line it came from. Eighteen names the menus
    // write but Settings does not register (AntiAliasing, AudioDriver, BackEventAppExit,
    // HideTaskbar, the Importer* keys, InputTouchOverlay*) are not settings at all: setString on
    // an unknown name is a no-op, so they are deliberately absent here.
    inline const std::vector<UiEffect>& uiEffectTable()
    {
        static const std::vector<UiEffect> table {
        {"AlternativeEmulatorPerGame", kInvalidateBackground | kReloading, kNoDirect},
        {"ApplicationLanguage", kClearHelpPromptsImageCache | kCollectionsUpdate | kReloading | kRescanROMDirectory, kLocale},
        {"ApplicationUpdaterFrequency", kNoFlag, kNoDirect},
        {"ApplicationUpdaterPrereleases", kNoFlag, kNoDirect},
        {"BluetoothAudioMode", kNoFlag, kNoDirect},
        {"CollectionCustomGrouping", kCollectionsUpdate | kGoToSystem | kInvalidateBackground | kReloading | kSorting | kSortingCollections, kNoDirect},
        {"CollectionSystemsAuto", kCollectionsUpdate | kInvalidateBackground | kReloading, kNoDirect},
        {"CollectionSystemsCustom", kCollectionsUpdate | kGoToGroupedCollections | kGoToStart | kInvalidateBackground | kReloading, kNoDirect},
        {"CustomEventScripts", kNoFlag, kNoDirect},
        {"CustomEventScriptsBrowsing", kNoFlag, kNoDirect},
        {"CustomEventScriptsBrowsingNonBlocking", kNoFlag, kNoDirect},
        {"Debug", kNoFlag, kNoDirect},
        {"DebugMode", kNoFlag, kNoDirect},
        {"DefaultSortOrder", kInvalidateBackground | kSorting | kSortingCollections, kNoDirect},
        {"DisableComposition", kNoFlag, kNoDirect},
        {"DisplayClock", kNoFlag, kNoDirect},
        {"DisplayGPUStatistics", kNoFlag, kNoDirect},
        {"DisplayIndex", kNoFlag, kNoDirect},
        {"EnableMenuKidMode", kNoFlag, kNoDirect},
        {"FavFirstCustom", kInvalidateBackground | kReloading | kSorting | kSortingCollections, kNoDirect},
        {"FavStarCustom", kInvalidateBackground | kReloading, kNoDirect},
        {"FavoritesAddButton", kNoFlag, kNoDirect},
        {"FavoritesFirst", kInvalidateBackground | kSorting | kSortingCollections, kNoDirect},
        {"FavoritesStar", kInvalidateBackground | kReloading, kNoDirect},
        {"FoldersOnTop", kInvalidateBackground | kSorting, kNoDirect},
        {"ForceFull", kGoToSystem | kInvalidateBackground | kReloading | kResetFilters | kSorting | kSortingCollections, kInvalidateBackground | kReloadAll | kUiMode},
        {"ForceKid", kGoToSystem | kInvalidateBackground | kReloading | kResetFilters | kSorting | kSortingCollections, kInvalidateBackground | kReloadAll | kUiMode},
        {"ForceKiosk", kGoToSystem | kInvalidateBackground | kReloading | kResetFilters | kSorting | kSortingCollections, kInvalidateBackground | kReloadAll | kUiMode},
        {"GamelistFilters", kReloading, kNoDirect},
        {"GroupPortsByEngine", kInvalidateBackground | kReloading, kNoDirect},
        {"ImporterRemoveEntries", kNoFlag, kNoDirect},
        {"ImporterStripSpecialChars", kNoFlag, kNoDirect},
        {"ImporterTargetSystem", kNoFlag, kNoDirect},
        {"InputControllerType", kClearHelpPromptsImageCache, kNoDirect},
        {"InputDeviceNotifications", kNoFlag, kNoDirect},
        {"InputIgnoreKeyboard", kNoFlag, kNoDirect},
        {"InputOnlyFirstController", kNoFlag, kNoDirect},
        {"InputSwapButtons", kNoFlag, kNoDirect},
        {"KeyboardQuitShortcut", kNoFlag, kNoDirect},
        {"LaunchScreenDuration", kNoFlag, kNoDirect},
        {"ListScrollOverlay", kNoFlag, kNoDirect},
        {"MAMENameStripExtraInfo", kNoFlag, kNoDirect},
        {"MaxVRAM", kNoFlag, kNoDirect},
        {"MediaDirectory", kNoFlag, kInvalidateBackground | kReloadAll},
        {"MediaViewerHelpPrompts", kNoFlag, kNoDirect},
        {"MediaViewerKeepVideoRunning", kNoFlag, kNoDirect},
        {"MediaViewerScreenshotScanlines", kNoFlag, kNoDirect},
        {"MediaViewerShowTypes", kNoFlag, kNoDirect},
        {"MediaViewerStretchVideos", kNoFlag, kNoDirect},
        {"MediaViewerVideoAudio", kNoFlag, kNoDirect},
        {"MediaViewerVideoBlur", kNoFlag, kNoDirect},
        {"MediaViewerVideoScanlines", kNoFlag, kNoDirect},
        {"MenuBlurBackground", kInvalidateBackground, kNoDirect},
        {"MenuColorScheme", kNoFlag, kMenuColors},
        {"MenuOpeningEffect", kNoFlag, kNoDirect},
        {"MiximageBoxSize", kNoFlag, kNoDirect},
        {"MiximageCoverFallback", kNoFlag, kNoDirect},
        {"MiximageFileFormat", kNoFlag, kNoDirect},
        {"MiximageGenerate", kNoFlag, kNoDirect},
        {"MiximageIncludeBox", kNoFlag, kNoDirect},
        {"MiximageIncludeMarquee", kNoFlag, kNoDirect},
        {"MiximageIncludePhysicalMedia", kNoFlag, kNoDirect},
        {"MiximageOverwrite", kNoFlag, kNoDirect},
        {"MiximagePhysicalMediaSize", kNoFlag, kNoDirect},
        {"MiximageRemoveLetterboxes", kNoFlag, kNoDirect},
        {"MiximageRemovePillarboxes", kNoFlag, kNoDirect},
        {"MiximageResolution", kNoFlag, kNoDirect},
        {"MiximageRotateHorizontalBoxes", kNoFlag, kNoDirect},
        {"MiximageScreenshotAspectThreshold", kNoFlag, kNoDirect},
        {"MiximageScreenshotBlankAreasColor", kNoFlag, kNoDirect},
        {"MiximageScreenshotHorizontalFit", kNoFlag, kNoDirect},
        {"MiximageScreenshotScaling", kNoFlag, kNoDirect},
        {"MiximageScreenshotVerticalFit", kNoFlag, kNoDirect},
        {"NavigationSounds", kNoFlag, kNoDirect},
        {"ParseGamelistOnly", kRescanROMDirectory, kNoDirect},
        {"QuickSystemSelect", kNoFlag, kNoDirect},
        {"RandomEntryButton", kNoFlag, kNoDirect},
        {"RunInBackground", kNoFlag, kNoDirect},
        {"SaveGamelistsMode", kNoFlag, kNoDirect},
        {"Scrape3DBoxes", kNoFlag, kNoDirect},
        {"ScrapeBackCovers", kNoFlag, kNoDirect},
        {"ScrapeCovers", kNoFlag, kNoDirect},
        {"ScrapeFanArt", kNoFlag, kNoDirect},
        {"ScrapeGameNames", kNoFlag, kNoDirect},
        {"ScrapeManuals", kNoFlag, kNoDirect},
        {"ScrapeMarquees", kNoFlag, kNoDirect},
        {"ScrapeMetadata", kNoFlag, kNoDirect},
        {"ScrapePhysicalMedia", kNoFlag, kNoDirect},
        {"ScrapeRatings", kNoFlag, kNoDirect},
        {"ScrapeScreenshots", kNoFlag, kNoDirect},
        {"ScrapeTitleScreens", kNoFlag, kNoDirect},
        {"ScrapeVideos", kNoFlag, kNoDirect},
        {"Scraper", kNoFlag, kNoDirect},
        {"ScraperAutomaticRemoveDots", kNoFlag, kNoDirect},
        {"ScraperConvertUnderscores", kNoFlag, kNoDirect},
        {"ScraperExcludeRecursively", kNoFlag, kNoDirect},
        {"ScraperFilter", kNoFlag, kNoDirect},
        {"ScraperIncludeFolders", kNoFlag, kNoDirect},
        {"ScraperInteractive", kNoFlag, kNoDirect},
        {"ScraperLanguage", kNoFlag, kNoDirect},
        {"ScraperOverwriteData", kNoFlag, kNoDirect},
        {"ScraperPasswordScreenScraper", kNoFlag, kNoDirect},
        {"ScraperRegion", kNoFlag, kNoDirect},
        {"ScraperRegionFallback", kNoFlag, kNoDirect},
        {"ScraperRespectExclusions", kNoFlag, kNoDirect},
        {"ScraperRetryOnErrorTimer", kNoFlag, kNoDirect},
        {"ScraperSearchFileHash", kNoFlag, kNoDirect},
        {"ScraperSearchFileHashMaxSize", kNoFlag, kNoDirect},
        {"ScraperSearchMetadataName", kNoFlag, kNoDirect},
        {"ScraperSemiautomatic", kNoFlag, kNoDirect},
        {"ScraperUseAccountScreenScraper", kNoFlag, kNoDirect},
        {"ScraperUsernameScreenScraper", kNoFlag, kNoDirect},
        {"ScreenRotate", kNoFlag, kNoDirect},
        {"ScreensaverControls", kNoFlag, kNoDirect},
        {"ScreensaverSlideshowCustomDir", kNoFlag, kNoDirect},
        {"ScreensaverSlideshowCustomImages", kNoFlag, kNoDirect},
        {"ScreensaverSlideshowGameInfo", kNoFlag, kNoDirect},
        {"ScreensaverSlideshowOnlyFavorites", kNoFlag, kNoDirect},
        {"ScreensaverSlideshowRecurse", kNoFlag, kNoDirect},
        {"ScreensaverSlideshowScanlines", kNoFlag, kNoDirect},
        {"ScreensaverStretchImages", kNoFlag, kNoDirect},
        {"ScreensaverStretchVideos", kNoFlag, kNoDirect},
        {"ScreensaverType", kNoFlag, kNoDirect},
        {"ScreensaverVideoAudio", kNoFlag, kNoDirect},
        {"ScreensaverVideoBlur", kNoFlag, kNoDirect},
        {"ScreensaverVideoGameInfo", kNoFlag, kNoDirect},
        {"ScreensaverVideoOnlyFavorites", kNoFlag, kNoDirect},
        {"ScreensaverVideoScanlines", kNoFlag, kNoDirect},
        {"ShowHelpPrompts", kNoFlag, kNoDirect},
        {"ShowHiddenFiles", kRescanROMDirectory, kNoDirect},
        {"ShowHiddenGames", kRescanROMDirectory, kNoDirect},
        {"ShowQuitMenu", kNoFlag, kNoDirect},
        {"SoundVolumeNavigation", kNoFlag, kNoDirect},
        {"SoundVolumeVideos", kNoFlag, kNoDirect},
        {"StartupSystem", kGoToStart, kNoDirect},
        {"StartupView", kNoFlag, kNoDirect},
        {"SystemStatusBattery", kUpdateStatusComponents, kNoDirect},
        {"SystemStatusBatteryPercentage", kUpdateStatusComponents, kNoDirect},
        {"SystemStatusBluetooth", kUpdateStatusComponents, kNoDirect},
        {"SystemStatusCellular", kUpdateStatusComponents, kNoDirect},
        {"SystemStatusEthernet", kUpdateStatusComponents, kNoDirect},
        {"SystemStatusWifi", kUpdateStatusComponents, kNoDirect},
        {"SystemsSorting", kRescanROMDirectory, kNoDirect},
        {"Theme", kClearHelpPromptsImageCache | kCollectionsUpdate | kGoToStart | kInvalidateBackground | kReloading, kNoDirect},
        {"ThemeAspectRatio", kClearHelpPromptsImageCache | kInvalidateBackground | kReloading, kNoDirect},
        {"ThemeColorScheme", kClearHelpPromptsImageCache | kInvalidateBackground | kReloading, kNoDirect},
        {"ThemeFontSize", kClearHelpPromptsImageCache | kInvalidateBackground | kReloading, kNoDirect},
        {"ThemeLanguage", kClearHelpPromptsImageCache | kInvalidateBackground | kReloading, kNoDirect},
        {"ThemeTransitions", kNoFlag, kThemeTransitions},
        {"ThemeVariant", kClearHelpPromptsImageCache | kInvalidateBackground | kReloading, kNoDirect},
        {"ThemeVariantTriggers", kInvalidateBackground | kReloading, kNoDirect},
        {"UIMode", kGoToSystem | kInvalidateBackground | kReloading | kResetFilters | kSorting | kSortingCollections, kInvalidateBackground | kReloadAll | kUiMode},
        {"VideoUpscaleFrameRate", kNoFlag, kNoDirect},
        {"ViewsVideoAudio", kNoFlag, kNoDirect},
        {"VirtualKeyboard", kInvalidateBackground, kNoDirect},
        };
        return table;
    }

    inline const UiEffect* uiEffectFor(const std::string& key)
    {
        for (const UiEffect& entry : uiEffectTable()) {
            if (key == entry.key)
                return &entry;
        }
        return nullptr;
    }

    // The effects of a changed-key set: the union of the flags and direct calls of those keys.
    // A key that is not in the table is rejected, never silently treated as "no effect": the
    // completeness test pins the key list.
    struct Effects {
        unsigned flags {kNoFlag};
        unsigned direct {kNoDirect};
        bool known {true};
    };

    inline Effects effectsFor(const std::set<std::string>& changed)
    {
        Effects effects;
        for (const std::string& key : changed) {
            const UiEffect* entry = uiEffectFor(key);
            if (entry == nullptr) {
                effects.known = false;
                continue;
            }
            effects.flags |= entry->flags;
            effects.direct |= entry->direct;
        }
        return effects;
    }

    struct UiSettingsRefresh {
        // Caller obligations per class: locale -> Utils::Localization::setLocale();
        // uiMode -> UIModeController::setCurrentUIMode(); themeTransitions ->
        // ThemeData::setThemeTransitions(); menuColors -> ViewController::setMenuColors();
        // reloadAll -> ViewController::reloadAll(); invalidateBackground ->
        // Window::invalidateCachedBackground(); audioOutput is not keyed, see above.
        // No-live-effect keys (kNoFlag/kNoDirect) must NOT get a callback.
        std::function<void()> locale;
        std::function<void()> uiMode;
        std::function<void()> themeTransitions;
        std::function<void()> menuColors;
        std::function<void()> reloadAll;
        std::function<void()> invalidateBackground;
    };

    struct Refresh {
        UiSettingsRefresh uiSettings;
        // SystemData::setAlternativeEmulator/setLaunchOnOtherScreen from the store, then
        // ViewController::reloadGamelistView(system).
        std::function<void(SystemData* system)> systemPrefs;
        // The affected records re-applied through the store, then the system's gamelist view
        // reloaded.
        std::function<void(SystemData* system,
                           const std::vector<ProfileRecordKey>& records)> gamePrefs;
        // ProfileMode::reloadMetadata() and the menu/background refresh.
        std::function<void()> profileMeta;
    };

    // Re-applies the stored personal fields of each record. This is the same overlay the runtime
    // uses when it loads a record, not a copy.
    inline void applyGamePrefs(
        ProfileState::Store& store,
        const std::vector<std::pair<ProfileRecordKey, MetaDataList*>>& records)
    {
        for (const auto& record : records) {
            if (record.second != nullptr)
                store.apply(record.first, *record.second);
        }
    }

    // The keys whose effective value differs between two canonical payloads.
    inline std::set<std::string> changedUiSettings(const std::string& before,
                                                   const std::string& after)
    {
        auto members = [](const std::string& payload) {
            std::map<std::string, std::string> result;
            rapidjson::Document document;
            document.Parse(payload.c_str(), payload.size());
            if (document.HasParseError() || !document.IsObject())
                return result;
            for (rapidjson::Value::ConstMemberIterator member {document.MemberBegin()};
                 member != document.MemberEnd(); ++member) {
                const rapidjson::Value::ConstMemberIterator value {
                    member->value.FindMember("value")};
                result[member->name.GetString()] =
                    value != member->value.MemberEnd() && value->value.IsString()
                        ? value->value.GetString() : std::string();
            }
            return result;
        };
        const std::map<std::string, std::string> first {members(before)};
        const std::map<std::string, std::string> second {members(after)};
        std::set<std::string> changed;
        for (const auto& entry : second) {
            const auto found {first.find(entry.first)};
            if (found == first.end() || found->second != entry.second)
                changed.insert(entry.first);
        }
        for (const auto& entry : first) {
            if (second.find(entry.first) == second.end())
                changed.insert(entry.first);
        }
        return changed;
    }

    // Fires each direct call at most once, and only for a direct bit in the effect set.
    inline void applyDirectEffects(const UiSettingsRefresh& refresh, const Effects& effects)
    {
        if ((effects.direct & kLocale) && refresh.locale)
            refresh.locale();
        if ((effects.direct & kUiMode) && refresh.uiMode)
            refresh.uiMode();
        if ((effects.direct & kThemeTransitions) && refresh.themeTransitions)
            refresh.themeTransitions();
        if ((effects.direct & kMenuColors) && refresh.menuColors)
            refresh.menuColors();
        if ((effects.direct & kReloadAll) && refresh.reloadAll)
            refresh.reloadAll();
        if ((effects.direct & kInvalidateBackground) && refresh.invalidateBackground)
            refresh.invalidateBackground();
    }
} // namespace ProfileHistory

#endif // ES_APP_PROFILES_HISTORY_REFRESH_H
