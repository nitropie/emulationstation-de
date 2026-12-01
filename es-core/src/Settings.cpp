//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  Settings.cpp
//
//  Functions to read from and write to the configuration file es_settings.xml.
//  The default values for the application settings are defined here as well.
//  This class is not thread safe.
//

#include "Settings.h"

#include "GuiComponent.h"
#include "Log.h"
#include "Scripting.h"
#include "utils/FileSystemUtil.h"
#include "utils/StringUtil.h"

#include <algorithm>
#include <pugixml.hpp>
#include <utility>
#include <vector>

namespace
{
    // These settings are not saved to es_settings.xml. Most can be set using command-line
    // arguments but a couple are debug flags or used for other application-internal purposes.
    std::vector<std::string> settingsSkipSaving {
        // clang-format off
        // These options can be set using command-line arguments:
        "ScreenWidth",          // Set via --resolution [width] [height]
        "ScreenHeight",         // set via --resolution [width] [height]
        "ScreenOffsetX",        // Set via --screenoffset [horiz.] [vert.]
        "ScreenOffsetY",        // Set via --screenoffset [horiz.] [vert.]
        "FullscreenPadding",    // Set via --fullscreen-padding [1/on or 0/off]
        "VSync",                // --vsync [1/on or 0/off]
        "IgnoreGamelist",       // --ignore-gamelist
        "SplashScreen",         // --no-splash
        "ForceFull",            // --force-full
        "ForceKiosk",           // --force-kiosk
        "ForceKid",             // --force-kid
        "Debug",                // Whether we're in debug mode.
        "DebugFlag",            // Whether the --debug flag was passed.

        // These options are only used internally during the application session:
        "PortableMode",
        "DetectedLocale",
        "DebugGrid",
        "DebugText",
        "DebugImage",
        "ScraperFilter",
        "GameLaunchTime",
        "TransitionsSystemToSystem",
        "TransitionsSystemToGamelist",
        "TransitionsGamelistToGamelist",
        "TransitionsGamelistToSystem",
        "TransitionsStartupToSystem",
        "TransitionsStartupToGamelist"
        // clang-format on
    };

    template <typename K, typename V>
    void saveMap(pugi::xml_document& doc, std::map<K, V>& map, const std::string& type)
    {
        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            // Key is on the "don't save" list, so don't save it.
            if (std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), it->first) !=
                settingsSkipSaving.cend()) {
                continue;
            }

            pugi::xml_node node {doc.append_child(type.c_str())};
            node.append_attribute("name").set_value(it->first.c_str());
            node.append_attribute("value").set_value(it->second.second);
        }
    }
    void collectEntries(pugi::xml_document& doc, std::vector<Settings::XmlEntry>& entries)
    {
        auto collect = [&entries](pugi::xml_node node) {
            for (; node; node = node.next_sibling(node.name())) {
                Settings::XmlEntry entry;
                entry.name = node.attribute("name").as_string();
                entry.value = node.attribute("value").as_string();
                const std::string tag {node.name()};
                if (tag == "bool") {
                    entry.type = Settings::Type::Bool;
                    entry.boolValue = node.attribute("value").as_bool();
                }
                else if (tag == "int") {
                    entry.type = Settings::Type::Int;
                    entry.intValue = node.attribute("value").as_int();
                }
                else if (tag == "float") {
                    entry.type = Settings::Type::Float;
                    entry.floatValue = node.attribute("value").as_float();
                }
                else {
                    entry.type = Settings::Type::String;
                    entry.stringValue = node.attribute("value").as_string();
                }
                entries.push_back(std::move(entry));
            }
        };

        // The transition period order: every node inside a <settings> root first, then every
        // top-level node. The last occurrence of a name wins within each pass, and a top-level
        // node always overrides a root child of the same name.
        const pugi::xml_node& root {doc.child("settings")};
        if (root != nullptr) {
            for (const char* tag : {"bool", "int", "float", "string"})
                collect(root.child(tag));
        }
        for (const char* tag : {"bool", "int", "float", "string"})
            collect(doc.child(tag));
    }
} // namespace

bool Settings::sSkipInitialLoad {false};

Settings::Settings()
{
    mWasChanged = false;
    setDefaults();
    if (!sSkipInitialLoad)
        loadFile();
}

void Settings::skipInitialLoad()
{
    sSkipInitialLoad = true;
}

bool Settings::initialLoadSkipped()
{
    return sSkipInitialLoad;
}

Settings* Settings::getInstance()
{
    static Settings instance;
    return &instance;
}

void Settings::setDefaults()
{
    mBoolMap.clear();
    mIntMap.clear();
    mFloatMap.clear();
    mStringMap.clear();

    // All settings are in pairs of default values and current values.
    // As such, in this function we set these pairs identically.

    //
    // Settings configured via the in-program settings menu.
    //

    // Scraper.
    mStringMap["Scraper"] = {"screenscraper", "screenscraper"};
    mStringMap["ScraperUsernameScreenScraper"] = {"", ""};
    mStringMap["ScraperPasswordScreenScraper"] = {"", ""};
    mBoolMap["ScraperUseAccountScreenScraper"] = {true, true};

    mBoolMap["ScrapeGameNames"] = {true, true};
    mBoolMap["ScrapeRatings"] = {true, true};
    // ScreenScraper controller scraping is currently broken, it's unclear if they will fix it.
    // mBoolMap["ScrapeControllers"] = {true, true};
    mBoolMap["ScrapeMetadata"] = {true, true};
    mBoolMap["ScrapeVideos"] = {true, true};
    mBoolMap["ScrapeScreenshots"] = {true, true};
    mBoolMap["ScrapeTitleScreens"] = {true, true};
    mBoolMap["ScrapeCovers"] = {true, true};
    mBoolMap["ScrapeBackCovers"] = {true, true};
    mBoolMap["ScrapeMarquees"] = {true, true};
    mBoolMap["Scrape3DBoxes"] = {true, true};
    mBoolMap["ScrapePhysicalMedia"] = {true, true};
    mBoolMap["ScrapeFanArt"] = {true, true};
    mBoolMap["ScrapeManuals"] = {true, true};

    mStringMap["MiximageResolution"] = {"1280x960", "1280x960"};
    mStringMap["MiximageFileFormat"] = {"png", "png"};
    mStringMap["MiximageScreenshotHorizontalFit"] = {"crop", "crop"};
    mStringMap["MiximageScreenshotVerticalFit"] = {"contain", "contain"};
    mStringMap["MiximageScreenshotAspectThreshold"] = {"high", "high"};
    mStringMap["MiximageScreenshotBlankAreasColor"] = {"black", "black"};
    mStringMap["MiximageScreenshotScaling"] = {"sharp", "sharp"};
    mStringMap["MiximageBoxSize"] = {"medium", "medium"};
    mStringMap["MiximagePhysicalMediaSize"] = {"medium", "medium"};
    mBoolMap["MiximageGenerate"] = {true, true};
    mBoolMap["MiximageOverwrite"] = {true, true};
    mBoolMap["MiximageRemoveLetterboxes"] = {true, true};
    mBoolMap["MiximageRemovePillarboxes"] = {true, true};
    mBoolMap["MiximageRotateHorizontalBoxes"] = {true, true};
    mBoolMap["MiximageIncludeMarquee"] = {true, true};
    mBoolMap["MiximageIncludeBox"] = {true, true};
    mBoolMap["MiximageCoverFallback"] = {true, true};
    mBoolMap["MiximageIncludePhysicalMedia"] = {true, true};

    mStringMap["ScraperRegion"] = {"eu", "eu"};
    mStringMap["ScraperLanguage"] = {"en", "en"};
    mIntMap["ScraperRetryOnErrorCount"] = {3, 3};
    mIntMap["ScraperRetryOnErrorTimer"] = {3, 3};
    mIntMap["ScraperSearchFileHashMaxSize"] = {384, 384};
    mBoolMap["ScraperOverwriteData"] = {true, true};
    mBoolMap["ScraperIgnoreHTTP404Errors"] = {true, true};
    mBoolMap["ScraperSearchFileHash"] = {true, true};
    mBoolMap["ScraperSearchMetadataName"] = {true, true};
    mBoolMap["ScraperIncludeFolders"] = {true, true};
    mBoolMap["ScraperInteractive"] = {false, false};
    mBoolMap["ScraperSemiautomatic"] = {true, true};
    mBoolMap["ScraperRespectExclusions"] = {true, true};
    mBoolMap["ScraperExcludeRecursively"] = {true, true};
    mBoolMap["ScraperConvertUnderscores"] = {true, true};
    mBoolMap["ScraperAutomaticRemoveDots"] = {true, true};
    mBoolMap["ScraperRegionFallback"] = {true, true};

    // UI settings.
    mStringMap["Theme"] = {"linear-es-de", "linear-es-de"};
    mStringMap["ThemeVariant"] = {"", ""};
    mStringMap["ThemeColorScheme"] = {"", ""};
    mStringMap["ThemeFontSize"] = {"", ""};
    mStringMap["ThemeAspectRatio"] = {"automatic", "automatic"};
    mStringMap["ThemeTransitions"] = {"automatic", "automatic"};
    mStringMap["ThemeLanguage"] = {"automatic", "automatic"};
    mStringMap["ApplicationLanguage"] = {"automatic", "automatic"};
    mStringMap["QuickSystemSelect"] = {"leftrightshoulders", "leftrightshoulders"};
    mStringMap["StartupSystem"] = {"", ""};
    mStringMap["StartupView"] = {"system", "system"};
    mStringMap["SystemsSorting"] = {"default", "default"};
    mStringMap["DefaultSortOrder"] = {"name, ascending", "name, ascending"};
    mStringMap["MenuColorScheme"] = {"dark", "dark"};
    mStringMap["MenuOpeningEffect"] = {"scale-up", "scale-up"};
    mStringMap["LaunchScreenDuration"] = {"normal", "normal"};
    mStringMap["UIMode"] = {"full", "full"};
    mStringMap["RandomEntryButton"] = {"games", "games"};

    // UI settings -> system status settings.
    mBoolMap["SystemStatusBluetooth"] = {true, true};
    mBoolMap["SystemStatusWifi"] = {true, true};
    mBoolMap["SystemStatusEthernet"] = {true, true};
    mBoolMap["SystemStatusCellular"] = {true, true};
    mBoolMap["SystemStatusBattery"] = {true, true};
    mBoolMap["SystemStatusBatteryPercentage"] = {true, true};

    // UI settings -> media viewer settings.
    mStringMap["MediaViewerHelpPrompts"] = {"top", "top"};
    mBoolMap["MediaViewerShowTypes"] = {false, false};
    mBoolMap["MediaViewerKeepVideoRunning"] = {true, true};
    mBoolMap["MediaViewerStretchVideos"] = {false, false};
    mBoolMap["MediaViewerVideoScanlines"] = {true, true};
    mBoolMap["MediaViewerVideoBlur"] = {false, false};
    mBoolMap["MediaViewerScreenshotScanlines"] = {true, true};

    // UI settings -> screensaver settings.
    mIntMap["ScreensaverTimer"] = {5 * 60 * 1000, 5 * 60 * 1000}; // 5 minutes.
    mStringMap["ScreensaverType"] = {"video", "video"};
    mBoolMap["ScreensaverControls"] = {true, true};

    // UI settings -> screensaver settings -> slideshow screensaver settings.
    mIntMap["ScreensaverSwapImageTimeout"] = {10000, 10000};
    mBoolMap["ScreensaverSlideshowOnlyFavorites"] = {false, false};
    mBoolMap["ScreensaverStretchImages"] = {false, false};
    mBoolMap["ScreensaverSlideshowGameInfo"] = {true, true};
    mBoolMap["ScreensaverSlideshowScanlines"] = {false, false};
    mBoolMap["ScreensaverSlideshowCustomImages"] = {false, false};
    mBoolMap["ScreensaverSlideshowRecurse"] = {false, false};
    mStringMap["ScreensaverSlideshowCustomDir"] = {"", ""};

    // UI settings -> screensaver settings -> video screensaver settings.
    mIntMap["ScreensaverSwapVideoTimeout"] = {0, 0};
    mBoolMap["ScreensaverVideoOnlyFavorites"] = {false, false};
    mBoolMap["ScreensaverStretchVideos"] = {false, false};
    mBoolMap["ScreensaverVideoGameInfo"] = {true, true};
    mBoolMap["ScreensaverVideoScanlines"] = {true, true};
    mBoolMap["ScreensaverVideoBlur"] = {false, false};

    mBoolMap["ThemeVariantTriggers"] = {true, true};
    mBoolMap["DisplayClock"] = {false, false};
    mBoolMap["MenuBlurBackground"] = {true, true};
    mBoolMap["FoldersOnTop"] = {true, true};
    mBoolMap["FavoritesFirst"] = {true, true};
    mBoolMap["FavoritesStar"] = {true, true};
    mBoolMap["ListScrollOverlay"] = {false, false};
    mBoolMap["VirtualKeyboard"] = {true, true};
    mBoolMap["FavoritesAddButton"] = {true, true};
    mBoolMap["GamelistFilters"] = {true, true};
    mBoolMap["ShowHelpPrompts"] = {true, true};

    // Sound settings.
#if defined(__ANDROID__)
    mStringMap["AudioDriver"] = {"openslES", "openslES"};
#endif
    mIntMap["SoundVolumeNavigation"] = {70, 70};
    mIntMap["SoundVolumeVideos"] = {80, 80};
    mBoolMap["ViewsVideoAudio"] = {true, true};
    mBoolMap["MediaViewerVideoAudio"] = {true, true};
    mBoolMap["ScreensaverVideoAudio"] = {true, true};
    mBoolMap["NavigationSounds"] = {true, true};
    // Whether a connected Bluetooth audio device is offered, switched to automatically or ignored.
    mStringMap["BluetoothAudioMode"] = {"ask", "ask"};

    // Input device settings.
    mStringMap["InputControllerType"] = {"xbox", "xbox"};
#if defined(__ANDROID__) || defined(__IOS__)
    mStringMap["InputTouchOverlaySize"] = {"medium", "medium"};
    mStringMap["InputTouchOverlayOpacity"] = {"normal", "normal"};
    mIntMap["InputTouchOverlayFadeTime"] = {6, 6};
    mBoolMap["InputTouchOverlay"] = {true, true};
#endif
    mBoolMap["InputOnlyFirstController"] = {false, false};
    mBoolMap["InputSwapButtons"] = {false, false};
    mBoolMap["InputIgnoreKeyboard"] = {false, false};
    mBoolMap["InputDeviceNotifications"] = {true, true};

    // Game collection settings.
    mStringMap["CollectionSystemsAuto"] = {"", ""};
    mStringMap["CollectionSystemsCustom"] = {"", ""};
    mStringMap["CollectionCustomGrouping"] = {"unthemed", "unthemed"};
    mBoolMap["FavFirstCustom"] = {false, false};
    mBoolMap["FavStarCustom"] = {false, false};

    // Other settings.
#if !defined(__IOS__)
    mStringMap["MediaDirectory"] = {"", ""};
#endif
    mIntMap["MaxPlayTimeTracking"] = {8, 8};
    mIntMap["MaxVRAM"] = {512, 512};
#if !defined(USE_OPENGLES)
    mIntMap["AntiAliasing"] = {0, 0};
#endif
#if !defined(__ANDROID__) && !defined(__IOS__)
    mIntMap["DisplayIndex"] = {1, 1};
#endif
    mIntMap["ScreenRotate"] = {0, 0};
#if defined(__APPLE__)
    mStringMap["KeyboardQuitShortcut"] = {"CmdQ", "CmdQ"};
#else
    mStringMap["KeyboardQuitShortcut"] = {"AltF4", "AltF4"};
#endif
    mStringMap["SaveGamelistsMode"] = {"always", "always"};
    mStringMap["ApplicationUpdaterFrequency"] = {"always", "always"};
    mStringMap["ApplicationUpdaterDownloadDirectory"] = {"", ""};
#if !defined(__ANDROID__)
    mBoolMap["ApplicationUpdaterPrereleases"] = {false, false};
#endif
#if defined(_WIN64)
    mBoolMap["HideTaskbar"] = {false, false};
#endif
#if !defined(__ANDROID__)
    mBoolMap["RunInBackground"] = {false, false};
#endif
#if defined(VIDEO_HW_DECODING)
    mBoolMap["VideoHardwareDecoding"] = {false, false};
#endif
#if defined(STEAM_DECK) || defined(RETRODECK)
    mBoolMap["VideoUpscaleFrameRate"] = {true, true};
#else
    mBoolMap["VideoUpscaleFrameRate"] = {false, false};
#endif
#if defined(__ANDROID__)
    mBoolMap["RetroArchCoreQueryExperimental"] = {false, false};
    mBoolMap["RetroArchSAFMode"] = {false, false};
#endif
    mBoolMap["AlternativeEmulatorPerGame"] = {true, true};
    mBoolMap["ShowHiddenFiles"] = {true, true};
    mBoolMap["ShowHiddenGames"] = {true, true};
#if defined(__ANDROID__)
    mBoolMap["LaunchOnOtherScreen"] = {false, false};
#endif
#if !defined(__IOS__)
    mBoolMap["CustomEventScripts"] = {false, false};
    mBoolMap["CustomEventScriptsBrowsing"] = {false, false};
    mBoolMap["CustomEventScriptsBrowsingNonBlocking"] = {true, true};
#endif
    mBoolMap["ParseGamelistOnly"] = {false, false};
    mBoolMap["MAMENameStripExtraInfo"] = {true, true};
#if defined(__unix__) && !defined(__ANDROID__)
    mBoolMap["DisableComposition"] = {false, false};
#endif
#if defined(__ANDROID__)
    mBoolMap["BackEventAppExit"] = {true, true};
#endif
    mBoolMap["DebugMode"] = {false, false};
    mBoolMap["DisplayGPUStatistics"] = {false, false};
    mBoolMap["EnableMenuKidMode"] = {false, false};
    // The boot chooser offers the two confirmed power buttons. Appliance-wide and on by
    // default; the platform power actions themselves are Linux-only.
    mBoolMap["ShowChooserPowerMenu"] = {true, true};
// macOS requires root privileges to reboot and power off so it doesn't make much
// sense to enable this setting and menu entry for that operating system.
#if !defined(__APPLE__) && !defined(__ANDROID__)
    mBoolMap["ShowQuitMenu"] = {false, false};
#endif

    // Utilities -> Game Importer.
    mStringMap["ImporterTargetSystem"] = {"", ""};
    mStringMap["ImporterRemoveEntries"] = {"never", "never"};
#if (defined(__linux__) || defined(__FreeBSD__)) && !defined(__ANDROID__)
    mBoolMap["ImporterStripSpecialChars"] = {false, false};
#endif
#if defined(__ANDROID__)
    mStringMap["ImporterMediaTarget"] = {"screenshots", "screenshots"};
    mBoolMap["ImporterImportMedia"] = {true, true};
    mBoolMap["ImporterImportMediaAdditional"] = {true, true};
    mBoolMap["ImporterImportMediaOverwrite"] = {false, false};
    mBoolMap["ImporterGamesOnly"] = {false, false};
#endif

    //
    // Settings configured via command-line arguments.
    //

    // Options listed using --help
    mBoolMap["Debug"] = {false, false};
    mBoolMap["ForceFull"] = {false, false};
    mBoolMap["ForceKid"] = {false, false};
    mBoolMap["ForceKiosk"] = {false, false};
    mBoolMap["IgnoreGamelist"] = {false, false};
    mBoolMap["SplashScreen"] = {true, true};
    mBoolMap["VSync"] = {true, true};
    mBoolMap["FullscreenPadding"] = {false, false};
    mIntMap["ScreenWidth"] = {0, 0};
    mIntMap["ScreenHeight"] = {0, 0};
    mIntMap["ScreenOffsetX"] = {0, 0};
    mIntMap["ScreenOffsetY"] = {0, 0};

    //
    // Settings that can be changed in es_settings.xml
    // but that are not configurable via the GUI.
    //

    mBoolMap["DebugSkipInputLogging"] = {false, false};
    mBoolMap["DebugSkipMissingThemeFiles"] = {false, false};
    mBoolMap["DebugSkipMissingThemeFilesCustomCollections"] = {true, true};
    mBoolMap["LegacyGamelistFileLocation"] = {false, false};
    mBoolMap["CreatePlaceholderSystemDirectories"] = {false, false};
    mBoolMap["SystemStatusDisplayAll"] = {false, false};
    mStringMap["OpenGLVersion"] = {"", ""};
#if !defined(__ANDROID__) && !defined(__IOS__)
    mStringMap["ROMDirectory"] = {"", ""};
#endif
    mStringMap["SplashScreenProgressBarColor"] = {"", ""};
    mStringMap["UIMode_passkey"] = {"uuddlrlrba", "uuddlrlrba"};
#if !defined(__ANDROID__) && !defined(__IOS__)
    mStringMap["UserThemeDirectory"] = {"", ""};
#endif
    mIntMap["LottieMaxFileCache"] = {150, 150};
    mIntMap["LottieMaxTotalCache"] = {1024, 1024};
    mIntMap["ScraperConnectionTimeout"] = {30, 30};
    mIntMap["ScraperTransferTimeout"] = {120, 120};

    //
    // Hardcoded or program-internal settings.
    //

    mIntMap["ApplicationRelease"] = {0, 0};
    mStringMap["ApplicationUpdaterLastCheck"] = {"", ""};
    mStringMap["DetectedLocale"] = {"", ""};
    mBoolMap["PortableMode"] = {false, false};
    mBoolMap["DebugFlag"] = {false, false};
    mBoolMap["DebugGrid"] = {false, false};
    mBoolMap["DebugText"] = {false, false};
    mBoolMap["DebugImage"] = {false, false};
    mIntMap["ScraperFilter"] = {0, 0};
    mIntMap["GameLaunchTime"] = {0, 0};
    mIntMap["TransitionsSystemToSystem"] = {ViewTransitionAnimation::INSTANT,
                                            ViewTransitionAnimation::INSTANT};
    mIntMap["TransitionsSystemToGamelist"] = {ViewTransitionAnimation::INSTANT,
                                              ViewTransitionAnimation::INSTANT};
    mIntMap["TransitionsGamelistToGamelist"] = {ViewTransitionAnimation::INSTANT,
                                                ViewTransitionAnimation::INSTANT};
    mIntMap["TransitionsGamelistToSystem"] = {ViewTransitionAnimation::INSTANT,
                                              ViewTransitionAnimation::INSTANT};
    mIntMap["TransitionsStartupToSystem"] = {ViewTransitionAnimation::INSTANT,
                                             ViewTransitionAnimation::INSTANT};
    mIntMap["TransitionsStartupToGamelist"] = {ViewTransitionAnimation::INSTANT,
                                               ViewTransitionAnimation::INSTANT};

    // Record the compiled keys before loadFile() can add names that are not settings at all. The
    // reset and the enumeration use this registry, never the current map keys.
    mRegisteredKeys.clear();
    for (const auto& entry : mBoolMap)
        mRegisteredKeys.insert(entry.first);
    for (const auto& entry : mIntMap)
        mRegisteredKeys.insert(entry.first);
    for (const auto& entry : mFloatMap)
        mRegisteredKeys.insert(entry.first);
    for (const auto& entry : mStringMap)
        mRegisteredKeys.insert(entry.first);
}

bool Settings::saveFile()
{
    // Profile mode: the installed handler owns the durable state. The settings file is neither
    // read nor written here, and the change flag is only cleared when the handler succeeded.
    if (mProfileSaveHandler) {
        const bool saved {mProfileSaveHandler()};

        if (saved) {
            Scripting::fireEvent("config-changed");
            Scripting::fireEvent("settings-changed");
            mWasChanged = false;
        }

        return saved;
    }

    const std::string path {Utils::FileSystem::getAppDataDirectory() + "/settings/es_settings.xml"};

    pugi::xml_document doc;

    saveMap<std::string, std::pair<bool, bool>>(doc, mBoolMap, "bool");
    saveMap<std::string, std::pair<int, int>>(doc, mIntMap, "int");
    saveMap<std::string, std::pair<float, float>>(doc, mFloatMap, "float");

    for (auto it = mStringMap.cbegin(); it != mStringMap.cend(); ++it) {
        if (std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), it->first) !=
            settingsSkipSaving.cend()) {
            continue;
        }
        pugi::xml_node node = doc.append_child("string");
        node.append_attribute("name").set_value(it->first.c_str());
        node.append_attribute("value").set_value(it->second.second.c_str());
    }

#if defined(_WIN64)
    const bool saved {doc.save_file(Utils::String::stringToWideString(path).c_str())};
#else
    const bool saved {doc.save_file(path.c_str())};
#endif

    Scripting::fireEvent("config-changed");
    Scripting::fireEvent("settings-changed");
    return saved;
}

void Settings::loadFile()
{
    const std::string path {Utils::FileSystem::getAppDataDirectory() + "/settings/es_settings.xml"};

    if (!Utils::FileSystem::exists(path))
        return;

    pugi::xml_document doc;
#if defined(_WIN64)
    pugi::xml_parse_result result {doc.load_file(Utils::String::stringToWideString(path).c_str())};
#else
    pugi::xml_parse_result result {doc.load_file(path.c_str())};
#endif
    if (!result) {
        LOG(LogError) << "Couldn't parse the es_settings.xml file: " << result.description();
        return;
    }

    std::vector<XmlEntry> entries;
    collectEntries(doc, entries);
    for (const XmlEntry& entry : entries)
        applyXmlEntry(entry);
}

bool Settings::parseXmlEntries(const std::string& bytes,
                              std::vector<XmlEntry>& entries,
                              std::string& error)
{
    pugi::xml_document doc;
    const pugi::xml_parse_result result {doc.load_buffer(bytes.data(), bytes.size())};
    if (!result) {
        error = result.description();
        return false;
    }
    collectEntries(doc, entries);
    error.clear();
    return true;
}

void Settings::applyXmlEntry(const XmlEntry& entry)
{
    switch (entry.type) {
        case Type::Bool:
            setBool(entry.name, entry.boolValue);
            break;
        case Type::Int:
            setInt(entry.name, entry.intValue);
            break;
        case Type::Float:
            setFloat(entry.name, entry.floatValue);
            break;
        case Type::String:
            setString(entry.name, entry.stringValue);
            break;
    }
}

void Settings::setProfileSaveHandler(SaveHandler handler)
{
    mProfileSaveHandler = std::move(handler);
}

void Settings::clearProfileSaveHandler()
{
    mProfileSaveHandler = nullptr;
}

bool Settings::hasProfileSaveHandler() const
{
    return mProfileSaveHandler != nullptr;
}

void Settings::setPolicyKeys(std::set<std::string> keys)
{
    mPolicyKeys = std::move(keys);
}

void Settings::setEphemeralKeys(std::set<std::string> keys)
{
    mEphemeralKeys = std::move(keys);
}

void Settings::markEphemeral(const std::string& name)
{
    mEphemeralKeys.insert(name);
}

bool Settings::isPolicyKey(const std::string& name) const
{
    return mPolicyKeys.find(name) != mPolicyKeys.end();
}

void Settings::beginPolicyWriteGuard()
{
    ++mPolicyWriteGuard;
}

void Settings::endPolicyWriteGuard()
{
    if (mPolicyWriteGuard > 0)
        --mPolicyWriteGuard;
}

bool Settings::isEphemeral(const std::string& name) const
{
    return mEphemeralKeys.find(name) != mEphemeralKeys.end();
}

void Settings::resetPersistableToDefaults()
{
    // Only compiled settings are reset. Skip-listed and command-line keys keep their values, and a
    // name that loadFile() added without a compiled default is not a setting.
    for (auto& entry : mBoolMap) {
        if (mRegisteredKeys.find(entry.first) == mRegisteredKeys.end())
            continue;
        if (std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), entry.first) !=
            settingsSkipSaving.cend())
            continue;
        if (isEphemeral(entry.first))
            continue;
        entry.second.second = entry.second.first;
    }

    for (auto& entry : mIntMap) {
        if (mRegisteredKeys.find(entry.first) == mRegisteredKeys.end())
            continue;
        if (std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), entry.first) !=
            settingsSkipSaving.cend())
            continue;
        if (isEphemeral(entry.first))
            continue;
        entry.second.second = entry.second.first;
    }

    for (auto& entry : mFloatMap) {
        if (mRegisteredKeys.find(entry.first) == mRegisteredKeys.end())
            continue;
        if (std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), entry.first) !=
            settingsSkipSaving.cend())
            continue;
        if (isEphemeral(entry.first))
            continue;
        entry.second.second = entry.second.first;
    }

    for (auto& entry : mStringMap) {
        if (mRegisteredKeys.find(entry.first) == mRegisteredKeys.end())
            continue;
        if (std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), entry.first) !=
            settingsSkipSaving.cend())
            continue;
        if (isEphemeral(entry.first))
            continue;
        entry.second.second = entry.second.first;
    }

    mWasChanged = false;
}

bool Settings::hasUnsavedChanges() const
{
    return mWasChanged;
}

void Settings::clearUnsavedChanges()
{
    mWasChanged = false;
}

std::vector<Settings::Entry> Settings::settingEntries() const
{
    std::vector<Entry> entries;
    entries.reserve(mRegisteredKeys.size());

    for (const std::string& name : mRegisteredKeys) {
        Type type;
        if (settingType(name, type))
            entries.push_back({name, type});
    }

    return entries;
}

bool Settings::settingType(const std::string& name, Type& type) const
{
    if (mBoolMap.find(name) != mBoolMap.end()) {
        type = Type::Bool;
        return true;
    }
    if (mIntMap.find(name) != mIntMap.end()) {
        type = Type::Int;
        return true;
    }
    if (mFloatMap.find(name) != mFloatMap.end()) {
        type = Type::Float;
        return true;
    }
    if (mStringMap.find(name) != mStringMap.end()) {
        type = Type::String;
        return true;
    }

    return false;
}

bool Settings::currentValue(const std::string& name, Value& value) const
{
    if (mBoolMap.find(name) != mBoolMap.end()) {
        value = Value {};
        value.type = Type::Bool;
        value.boolean = mBoolMap.at(name).second;
        return true;
    }
    if (mIntMap.find(name) != mIntMap.end()) {
        value = Value {};
        value.type = Type::Int;
        value.integer = mIntMap.at(name).second;
        return true;
    }
    if (mFloatMap.find(name) != mFloatMap.end()) {
        value = Value {};
        value.type = Type::Float;
        value.floating = mFloatMap.at(name).second;
        return true;
    }
    if (mStringMap.find(name) != mStringMap.end()) {
        value = Value {};
        value.type = Type::String;
        value.text = mStringMap.at(name).second;
        return true;
    }

    return false;
}

bool Settings::defaultValue(const std::string& name, Value& value) const
{
    if (mBoolMap.find(name) != mBoolMap.end()) {
        value = Value {};
        value.type = Type::Bool;
        value.boolean = mBoolMap.at(name).first;
        return true;
    }
    if (mIntMap.find(name) != mIntMap.end()) {
        value = Value {};
        value.type = Type::Int;
        value.integer = mIntMap.at(name).first;
        return true;
    }
    if (mFloatMap.find(name) != mFloatMap.end()) {
        value = Value {};
        value.type = Type::Float;
        value.floating = mFloatMap.at(name).first;
        return true;
    }
    if (mStringMap.find(name) != mStringMap.end()) {
        value = Value {};
        value.type = Type::String;
        value.text = mStringMap.at(name).first;
        return true;
    }

    return false;
}

bool Settings::setValue(const std::string& name, const Value& value)
{
    Type type;
    if (!settingType(name, type) || type != value.type)
        return false;

    switch (type) {
        case Type::Bool:
            setBool(name, value.boolean);
            return true;
        case Type::Int:
            setInt(name, value.integer);
            return true;
        case Type::Float:
            setFloat(name, value.floating);
            return true;
        case Type::String:
            setString(name, value.text);
            return true;
    }

    return false;
}

bool Settings::isSkippedKey(const std::string& name)
{
    return std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), name) !=
           settingsSkipSaving.cend();
}

// Macro to create the get and set functions for the various data types.
#define SETTINGS_GETSET(type, mapName, getFunction, getDefaultFunction, setFunction)               \
    type Settings::getFunction(const std::string& name)                                            \
    {                                                                                              \
        if (mapName.find(name) == mapName.cend()) {                                                \
            LOG(LogError) << "Tried to use unset setting " << name;                                \
        }                                                                                          \
        return mapName[name].second;                                                               \
    }                                                                                              \
    type Settings::getDefaultFunction(const std::string& name)                                     \
    {                                                                                              \
        if (mapName.find(name) == mapName.cend()) {                                                \
            LOG(LogError) << "Tried to use unset setting " << name;                                \
        }                                                                                          \
        return mapName[name].first;                                                                \
    }                                                                                              \
    bool Settings::setFunction(const std::string& name, type value)                                \
    {                                                                                              \
        if (mPolicyWriteGuard > 0 && isPolicyKey(name))                                            \
            return false;                                                                          \
        if (mapName.count(name) == 0 || mapName[name].second != value) {                           \
            mapName[name].second = value;                                                          \
                                                                                                   \
            if (std::find(settingsSkipSaving.cbegin(), settingsSkipSaving.cend(), name) ==         \
                settingsSkipSaving.cend())                                                         \
                mWasChanged = true;                                                                \
                                                                                                   \
            return true;                                                                           \
        }                                                                                          \
        return false;                                                                              \
    }

// Parameters for the macro defined above.
SETTINGS_GETSET(bool, mBoolMap, getBool, getDefaultBool, setBool)
SETTINGS_GETSET(int, mIntMap, getInt, getDefaultInt, setInt)
SETTINGS_GETSET(float, mFloatMap, getFloat, getDefaultFloat, setFloat)
SETTINGS_GETSET(const std::string&, mStringMap, getString, getDefaultString, setString)
