//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GamelistFileParser.cpp
//
//  Parses and updates the gamelist.xml files.
//

#include "GamelistFileParser.h"

#include "FileData.h"
#include "Log.h"
#include "Settings.h"
#include "SystemData.h"
#include "profiles/ProfileMode.h"
#include "utils/FileSystemUtil.h"
#include "utils/StringUtil.h"

#include <pugixml.hpp>

#include <map>
#include <sstream>
#include <utility>
#include <vector>

namespace GamelistFileParser
{
    namespace
    {
        struct SystemRoot {
            FileData* folder;
            SystemEnvironmentData* env;
            bool isPort;
        };

        std::vector<SystemRoot> systemRoots(SystemData* system)
        {
            std::vector<SystemRoot> roots;
            if (system->getRootFolder() != nullptr && system->getSystemEnvData() != nullptr)
                roots.push_back({system->getRootFolder(), system->getSystemEnvData(), false});
            if (system->getPortsRootFolder() != nullptr &&
                system->getPortSystemEnvData() != nullptr)
                roots.push_back(
                    {system->getPortsRootFolder(), system->getPortSystemEnvData(), true});
            return roots;
        }

        const std::string& recordStartPath(const FileData* file, const SystemData& system)
        {
            if (file != nullptr && file->getSystemEnvData() != nullptr &&
                !file->getSystemEnvData()->mStartPath.empty())
                return file->getSystemEnvData()->mStartPath;
            return system.getStartPath();
        }

        bool hasLoadedEntry(const FileData* root, const std::string& relative)
        {
            if (root == nullptr)
                return false;
            const Utils::FileSystem::StringList parts {Utils::FileSystem::getPathList(relative)};
            const FileData* node {root};
            for (const std::string& part : parts) {
                const auto& children {node->getChildrenByFilename()};
                const auto it {children.find(part)};
                if (it == children.cend())
                    return false;
                node = it->second;
            }
            return true;
        }

        void removeOrphanedNoLoadFolders(const SystemData& system)
        {
            for (FileData* rootFolder : system.getAllRootFolders()) {
                for (FileData* child : rootFolder->getChildrenRecursive()) {
                    if (child->getNoLoad())
                        delete child;
                }
            }
        }

        bool topRootOwnsRelative(const SystemData& system, const std::string& relative)
        {
            if (system.getRootFolder() == nullptr)
                return false;
            if (hasLoadedEntry(system.getRootFolder(), relative))
                return true;
            std::string topStart {Utils::FileSystem::getGenericPath(system.getStartPath())};
            while (topStart.size() > 1 && topStart.back() == '/')
                topStart.pop_back();
            return Utils::FileSystem::exists((topStart == "/" ? "" : topStart) + "/" + relative);
        }

        // True when `file` lives in the port root and the top-level root owns an entry at the
        // same normalized relative path. Top-level always wins "./<rel>" in gamelist.xml.
        bool isShadowedPortRecord(const FileData* file, const SystemData& system)
        {
            if (file == nullptr || system.getPortsRootFolder() == nullptr)
                return false;
            bool contains {false};
            const std::string portRel {Utils::FileSystem::removeCommonPath(
                file->getPath(), system.getPortsStartPath(), contains)};
            return contains && topRootOwnsRelative(system, portRel);
        }
    } // namespace

    FileData* findOrCreateFile(SystemData* system,
                               FileData* targetRootFolder,
                               SystemEnvironmentData* targetEnvData,
                               const std::string& path,
                               FileType type)
    {
        // First, verify that path is within the target root folder.
        FileData* root {targetRootFolder};
        const std::string& startPath {targetEnvData->mStartPath};
        bool contains {false};
        std::string relative {Utils::FileSystem::removeCommonPath(path, root->getPath(), contains)};

        if (!contains || !Utils::FileSystem::isNormalizedRelativePath(relative)) {
            LOG(LogError) << "Path \"" << path << "\" is outside system path \"" << startPath
                          << "\"";
            return nullptr;
        }

        const bool flattenFolders {root == system->getPortsRootFolder() ?
                                       system->getPortsFlattenFolders() :
                                       system->getFlattenFolders()};
        const Utils::FileSystem::StringList& pathList {Utils::FileSystem::getPathList(relative)};
        auto path_it = pathList.begin();
        FileData* treeNode {root};
        bool found {false};

        while (path_it != pathList.end()) {
            // Workaround for an extremely rare issue that can basically only happen if a dot (.)
            // has been defined as a valid extension for the system (meaning extensionless files
            // are loaded), in combination with the "Only show ROMs from gamelist.xml files" option
            // being enabled and a stale entry being present in the gamelist.xml file that perfectly
            // matches a folder which is actually in use. The workaround is not a perfect solution
            // but it at least prevents the application from crashing.
            if (treeNode->getType() != FOLDER) {
                LOG(LogWarning)
                    << "Invalid gamelist entry caused by folder having the same name as a stale "
                    << "extensionless game file (this may cause undefined behavior):";
                return nullptr;
            }

            const std::unordered_map<std::string, FileData*>& children {
                treeNode->getChildrenByFilename()};

            const std::string key {*path_it};
            found = children.find(key) != children.cend();
            if (found)
                treeNode = children.at(key);

            if (treeNode->getNoLoad())
                return treeNode;

            // This is the end.
            if (path_it == --pathList.end()) {
                if (found)
                    return treeNode;

                if (type == FOLDER) {
                    if (!Utils::FileSystem::exists(path + "/noload.txt")) {
                        LOG(LogWarning) << "A folder defined in gamelist.xml does not exist or "
                                           "contains no valid games: \""
                                        << path << "\"";
                    }
                    return nullptr;
                }

                // Handle the special situation where a file exists and has an entry in the
                // gamelist.xml file but the file extension is not configured in es_systems.xml.
                const std::vector<std::string>& extensions {targetEnvData->mSearchExtensions};

                // A file without an extension is spelled "." in es_systems.xml.
                const std::string extension {Utils::FileSystem::getExtension(path)};
                const std::string& matchExtension {extension.empty() ? "." : extension};

                if (std::find(extensions.cbegin(), extensions.cend(), matchExtension) ==
                    extensions.cend()) {
#if defined(_WIN64)
                    LOG(LogWarning) << "File \"" << Utils::String::replace(path, "/", "\\")
#else
                    LOG(LogWarning) << "File \"" << path
#endif
                                    << "\" is present in gamelist.xml but the extension is not "
                                       "configured in es_systems.xml";
                    // In case there are no entries left in the folder.
                    if (treeNode != root && treeNode->getChildren().empty())
                        delete treeNode;
                    return nullptr;
                }

                FileData* file {new FileData(type, path, targetEnvData, system)};

                // Skipping arcade assets from gamelist.
                if (!file->isArcadeAsset())
                    treeNode->addChild(file);
                return file;
            }

            if (!found) {
                // Don't create folders unless they're including any games.
                // If the type is FOLDER it's going to be empty, so don't bother.
                if (type == FOLDER) {
                    LOG(LogWarning) << "A folder defined in gamelist.xml does not exist or "
                                       "contains no valid games: \""
                                    << path << "\"";
                    return nullptr;
                }

                if (!flattenFolders) {
                    // Create missing folder.
                    FileData* folder {new FileData(FOLDER, treeNode->getPath() + "/" + *path_it,
                                                   targetEnvData, system)};
                    treeNode->addChild(folder);
                    treeNode = folder;
                }
            }

            ++path_it;
        }

        return nullptr;
    }

    namespace
    {
        // (tag, entry key) and the node it identifies.
        using EntryKey = std::pair<std::string, std::string>;
        using EntryMap = std::map<EntryKey, pugi::xml_node>;

        // The lookup key of a gamelist entry. An entry inside the system root is keyed by its
        // normalized relative path, which is also how the loaded tree spells the same record; an
        // entry that cannot be expressed that way is keyed by its absolute path instead.
        std::string entryKey(const std::string& absolutePath, const std::string& startPath)
        {
            bool contains {false};
            const std::string relative {
                Utils::FileSystem::removeCommonPath(absolutePath, startPath, contains)};

            if (contains)
                return relative;

            return Utils::FileSystem::getGenericPath(absolutePath);
        }

        // The first document node for every (tag, entry key) below `root`: a duplicate entry never
        // displaces the earlier one, which is what the previous linear scan returned. With
        // `canonical` set the key is the canonical path of the resolved node path, so an entry
        // written through a differently spelled or symlinked directory still matches.
        EntryMap indexEntries(pugi::xml_node root,
                              const std::string& startPath,
                              const bool canonical)
        {
            EntryMap entries;

            for (const char* tag : {"game", "folder"}) {
                for (pugi::xml_node node {root.child(tag)}; node; node = node.next_sibling(tag)) {
                    const pugi::xml_node pathNode {node.child("path")};

                    if (!pathNode) {
                        LOG(LogError) << "<" << tag << "> node contains no <path> child";
                        continue;
                    }

                    const std::string nodePath {Utils::FileSystem::resolveRelativePath(
                        pathNode.text().get(), startPath, true)};
                    const std::string key {canonical ?
                                               Utils::FileSystem::getCanonicalPath(nodePath) :
                                               entryKey(nodePath, startPath)};

                    entries.emplace(EntryKey {tag, key}, node);
                }
            }

            return entries;
        }

        // The node registered for `tag` and `key`, or an empty node.
        pugi::xml_node findIndexedEntry(const EntryMap& entries,
                                        const char* tag,
                                        const std::string& key)
        {
            const EntryMap::const_iterator it {entries.find(EntryKey {tag, key})};

            return (it != entries.cend()) ? it->second : pugi::xml_node {};
        }
    } // namespace

    void parseGamelist(SystemData* system)
    {
        const bool trustGamelist {Settings::getInstance()->getBool("ParseGamelistOnly")};
        const std::string& xmlpath {system->getGamelistPath(false)};

        if (!Utils::FileSystem::exists(xmlpath)) {
            LOG(LogDebug) << "GamelistFileParser::parseGamelist(): System \"" << system->getName()
                          << "\" does not have a gamelist.xml file";
            removeOrphanedNoLoadFolders(*system);
            return;
        }

        if (Utils::FileSystem::getFileSize(xmlpath) == 0) {
            LOG(LogWarning) << "GamelistFileParser::parseGamelist(): System \"" << system->getName()
                            << "\" has an empty gamelist.xml file";
            removeOrphanedNoLoadFolders(*system);
            return;
        }

#if defined(_WIN64)
        LOG(LogInfo) << "Parsing gamelist file \"" << Utils::String::replace(xmlpath, "/", "\\")
                     << "\"...";
#else
        LOG(LogInfo) << "Parsing gamelist file \"" << xmlpath << "\"...";
#endif

        pugi::xml_document doc;
#if defined(_WIN64)
        const pugi::xml_parse_result& result {
            doc.load_file(Utils::String::stringToWideString(xmlpath).c_str())};
#else
        const pugi::xml_parse_result& result {doc.load_file(xmlpath.c_str())};
#endif

        if (!result) {
            LOG(LogError) << "Error parsing gamelist file \"" << xmlpath
                          << "\": " << result.description();
            return;
        }

        const pugi::xml_node& root {doc.child("gameList")};
        if (!root) {
            LOG(LogError) << "Couldn't find <gameList> node in gamelist \"" << xmlpath << "\"";
            return;
        }

        // The long term plan is to move the alternativeEmulator element so it becomes a child to
        // the gameList root element in order to become fully XML standards compliant. This code
        // will allow ES-DE to read the alternativeEmulator element in either location during a
        // transition period, so when a future ES-DE release saves it to the new location there
        // is forward compatibility in place also for older releases.
        const pugi::xml_node& alternativeEmulator {doc.child("alternativeEmulator") != nullptr ?
                                                       doc.child("alternativeEmulator") :
                                                       root.child("alternativeEmulator")};

        if (alternativeEmulator) {
            const std::string& label {alternativeEmulator.child("label").text().get()};
            if (label != "") {
                bool validLabel {false};
                for (const LaunchCommand& command : system->getSystemEnvData()->mLaunchCommands) {
                    if (command.label == label)
                        validLabel = true;
                }
                if (validLabel) {
                    system->setAlternativeEmulator(label);
                    LOG(LogDebug) << "GamelistFileParser::parseGamelist(): System \""
                                  << system->getName()
                                  << "\" has a valid alternativeEmulator entry: \"" << label
                                  << "\"";
                }
                else {
                    system->setAlternativeEmulator("<INVALID>" + label);
                    LOG(LogWarning) << "System \"" << system->getName()
                                    << "\" has an invalid alternativeEmulator entry that does "
                                       "not match any command tag in es_systems.xml: \""
                                    << label << "\"";
                }
            }
        }

        const pugi::xml_node& launchOnOtherScreen {root.child("launchOnOtherScreen")};

        if (launchOnOtherScreen) {
#if defined(__ANDROID__)
            const std::string value {Utils::String::toLower(launchOnOtherScreen.text().get())};
            if (value == "false")
                system->setLaunchOnOtherScreen(false);
            else
                system->setLaunchOnOtherScreen(true);
#endif
        }

        const std::vector<SystemRoot> roots {systemRoots(system)};
        const bool showHiddenFiles {Settings::getInstance()->getBool("ShowHiddenFiles")};

        const std::vector<std::string> tagList {"game", "folder"};
        const FileType typeList[2] = {GAME, FOLDER};

        for (int i {0}; i < 2; ++i) {
            std::string tag {tagList[i]};
            FileType type {typeList[i]};
            for (pugi::xml_node fileNode {root.child(tag.c_str())}; fileNode;
                 fileNode = fileNode.next_sibling(tag.c_str())) {
                const std::string rawPath {fileNode.child("path").text().get()};
                bool validOnAnyRoot {false};
                bool matchedAnyRoot {false};

                for (const SystemRoot& target : roots) {
                    const std::string& relativeTo {target.env->mStartPath};
                    const std::string path {
                        Utils::FileSystem::resolveRelativePath(rawPath, relativeTo, false)};

                    bool contains {false};
                    const std::string relative {
                        Utils::FileSystem::removeCommonPath(path, relativeTo, contains)};
                    if (!contains || !Utils::FileSystem::isNormalizedRelativePath(relative))
                        continue;

                    validOnAnyRoot = true;

                    const bool existsAtTarget {Utils::FileSystem::exists(path)};
                    bool existsOnlyInPortRoot {false};
                    if (!target.isPort && trustGamelist && !existsAtTarget &&
                        !hasLoadedEntry(target.folder, relative) &&
                        system->getPortsRootFolder() != nullptr &&
                        system->getPortSystemEnvData() != nullptr) {
                        const std::string portPath {Utils::FileSystem::resolveRelativePath(
                            rawPath, system->getPortsStartPath(), false)};
                        bool portContains {false};
                        const std::string portRel {Utils::FileSystem::removeCommonPath(
                            portPath, system->getPortsStartPath(), portContains)};
                        existsOnlyInPortRoot =
                            portContains && Utils::FileSystem::isNormalizedRelativePath(portRel) &&
                            (Utils::FileSystem::exists(portPath) ||
                             hasLoadedEntry(system->getPortsRootFolder(), portRel));
                    }
                    const bool present {
                        target.isPort ?
                            (existsAtTarget || hasLoadedEntry(target.folder, relative)) :
                            (!existsOnlyInPortRoot && (trustGamelist || existsAtTarget))};
                    if (!present)
                        continue;

                    matchedAnyRoot = true;

                    // If the same relative path exists in both roots, top-level wins "./<rel>".
                    // Warn once per shadowed port-root entry and do not bind shared metadata to it.
                    if (target.isPort && topRootOwnsRelative(*system, relative)) {
                        system->recordShadowedPortPath(relative);
                        LOG(LogWarning)
                            << "GamelistFileParser::parseGamelist(): ignoring duplicate port-root "
                               "entry \""
                            << rawPath << "\" for system \"" << system->getName()
                            << "\" because top-level root owns the same relative path";
                        continue;
                    }

                    // Skip hidden files, check both the file itself and the directory in which
                    // it is located.
                    if (!showHiddenFiles &&
                        (Utils::FileSystem::isHidden(path) ||
                         Utils::FileSystem::isHidden(Utils::FileSystem::getParent(path)))) {
                        LOG(LogDebug)
                            << "GamelistFileParser::parseGamelist(): Skipping hidden file \""
                            << path << "\"";
                        continue;
                    }

                    FileData* file {
                        findOrCreateFile(system, target.folder, target.env, path, type)};

                    if (file != nullptr && file->getNoLoad())
                        continue;

                    // Don't load entries with the wrong type. This should very rarely (if ever)
                    // happen.
                    if (file != nullptr && ((tag == "game" && file->getType() == FOLDER) ||
                                            (tag == "folder" && file->getType() == GAME))) {
                        LOG(LogWarning)
                            << "Game/folder mismatch for \"" << path << "\", skipping entry";
                        continue;
                    }

                    if (!file) {
                        if (!Utils::FileSystem::exists(path + "/noload.txt")) {
#if defined(_WIN64)
                            LOG(LogWarning)
                                << "Couldn't process \"" << Utils::String::replace(path, "/", "\\")
                                << "\", skipping entry";
#else
                            LOG(LogWarning)
                                << "Couldn't process \"" << path << "\", skipping entry";
#endif
                        }
                        continue;
                    }
                    else if (!file->isArcadeAsset()) {
                        const std::string defaultName {file->metadata.get("name")};
                        if (file->getType() == FOLDER) {
                            file->metadata =
                                MetaDataList::createFromXML(FOLDER_METADATA, fileNode, relativeTo);
                        }
                        else {
                            file->metadata =
                                MetaDataList::createFromXML(GAME_METADATA, fileNode, relativeTo);
                        }

                        // Make sure a name gets set if one doesn't exist.
                        if (file->metadata.get("name").empty())
                            file->metadata.set("name", defaultName);

                        file->metadata.resetChangedFlag();
                    }
                    else {
                        // Skip arcade asset entries as these will not be used in any way inside
                        // the application.
                        LOG(LogDebug)
                            << "GamelistFileParser::parseGamelist(): Skipping arcade asset \""
                            << file->getName() << "\"";
                        delete file;
                        continue;
                    }
                    // If the game is flagged as hidden and the option has not been set to show
                    // hidden games, then delete the entry. This leaves no trace of the entry at
                    // all in ES but that is fine as the option to show hidden files is defined as
                    // requiring an application restart.
                    // Profile mode keeps this order-dependent pruning off: hidden tags in the
                    // shared XML are stale personal data, and SystemData::pruneHiddenEntries()
                    // removes the entries in one pass after the overlay. The legacy path is
                    // unchanged.
                    if (!ProfileMode::isMode() &&
                        !Settings::getInstance()->getBool("ShowHiddenGames")) {
                        if (file->getHidden()) {
                            LOG(LogDebug)
                                << "GamelistFileParser::parseGamelist(): Skipping hidden "
                                << (type == GAME ? "file" : "folder") << " entry \""
                                << file->getName() << "\"" << " (\"" << file->getPath() << "\")";
                            FileData* parent {file->getParent()};
                            delete file;
                            // In case there are no entries left in the folder.
                            if (parent != target.folder && parent->getChildren().empty())
                                delete parent;
                        }
                        // Also delete any folders which are empty, i.e. all their entries are
                        // hidden.
                        else if (file->getType() == FOLDER && file->getChildren().size() == 0) {
                            delete file;
                        }
                    }
                }

                if (!validOnAnyRoot) {
                    LOG(LogError) << "Path \"" << rawPath << "\" is outside system path \""
                                  << system->getStartPath() << "\"";
                }
                else if (!matchedAnyRoot) {
#if defined(_WIN64)
                    LOG(LogWarning)
                        << (type == GAME ? "File \"" : "Folder \"")
                        << Utils::String::replace(Utils::FileSystem::resolveRelativePath(
                                                      rawPath, system->getStartPath(), false),
                                                  "/", "\\")
#else
                    LOG(LogWarning) << (type == GAME ? "File \"" : "Folder \"")
                                    << Utils::FileSystem::resolveRelativePath(
                                           rawPath, system->getStartPath(), false)
#endif
                        << "\" does not exist, skipping entry";
                }
            }
            removeOrphanedNoLoadFolders(*system);
        }
    }

    void addFileDataNode(pugi::xml_node& parent,
                         const FileData* file,
                         const std::string& tag,
                         SystemData* system)
    {
        if (isShadowedPortRecord(file, *system))
            return;

        // Create game and add to parent node.
        pugi::xml_node newNode {parent.append_child(tag.c_str())};

        // Write metadata relative to the root that owns this record.
        const std::string& recordRoot {recordStartPath(file, *system)};
        file->metadata.appendToXML(newNode, true, recordRoot);

        // First element is "name", there's only one element and the name is the default.
        if (newNode.children().begin() == newNode.child("name") &&
            ++newNode.children().begin() == newNode.children().end() &&
            newNode.child("name").text().get() == file->getDisplayName()) {

            // If the only info is the default name, don't bother
            // with this node, delete it and ultimately do nothing.
            parent.remove_child(newNode);
        }
        else {
            // There's something useful in there so we'll keep the node, add the path.

            // Try and make the path relative if we can so things still
            // work if we change the ROM folder location in the future.
            newNode.prepend_child("path").text().set(
                Utils::FileSystem::createRelativePath(file->getPath(), recordRoot, false).c_str());
        }
    }

    void updateGamelist(SystemData* system,
                        bool updateAlternativeEmulator,
                        const bool updateScreenLaunch)
    {
        // A normal profile session never writes the shared library: personal changes go to the
        // state store and shared data changes only through the explicit shared-only writer.
        if (ProfileMode::isMode()) {
            LOG(LogWarning)
                << "GamelistFileParser::updateGamelist(): refusing to write the shared gamelist "
                   "of \""
                << system->getName() << "\" in profile mode";
            return;
        }

        // We do this by reading the XML again, adding changes and then writing them back,
        // because there might be information missing in our systemdata which we would otherwise
        // miss in the new XML file. We have the complete information for every game though, so
        // we can simply remove a game we already have in the system from the XML, and then add
        // it back from its GameData information.
        if (Settings::getInstance()->getBool("IgnoreGamelist"))
            return;

        pugi::xml_document doc;
        pugi::xml_node root;
        const std::string& xmlReadPath {system->getGamelistPath(false)};
        bool hasAlternativeEmulatorTag {false};
        bool hasLaunchOnOtherScreenTag {false};

        if (Utils::FileSystem::exists(xmlReadPath) &&
            Utils::FileSystem::getFileSize(xmlReadPath) != 0) {
            // Parse an existing file first.

#if defined(_WIN64)
            const pugi::xml_parse_result& result {
                doc.load_file(Utils::String::stringToWideString(xmlReadPath).c_str())};
#else
            const pugi::xml_parse_result& result {doc.load_file(xmlReadPath.c_str())};
#endif

            if (!result) {
                LOG(LogError) << "Error parsing gamelist file \"" << xmlReadPath
                              << "\": " << result.description();
                return;
            }

            root = doc.child("gameList");
            if (!root) {
                LOG(LogError) << "Couldn't find <gameList> node in gamelist \"" << xmlReadPath
                              << "\"";
                return;
            }
            if (updateAlternativeEmulator) {
                // The long term plan is to move the alternativeEmulator element so it becomes a
                // child to the gameList root element in order to become fully XML standards
                // compliant. This code will allow ES-DE to read the alternativeEmulator element
                // in either location during a transition period, so when a future ES-DE release
                // saves it to the new location there is forward compatibility in place also for
                // older releases.
                pugi::xml_node alternativeEmulator {doc.child("alternativeEmulator") != nullptr ?
                                                        doc.child("alternativeEmulator") :
                                                        root.child("alternativeEmulator")};

                if (alternativeEmulator)
                    hasAlternativeEmulatorTag = true;

                if (system->getAlternativeEmulator() != "") {
                    if (!alternativeEmulator) {
                        doc.prepend_child("alternativeEmulator");
                        alternativeEmulator = doc.child("alternativeEmulator");
                    }

                    const pugi::xml_node& label {alternativeEmulator.child("label")};

                    if (label && system->getAlternativeEmulator() !=
                                     alternativeEmulator.child("label").text().get()) {
                        alternativeEmulator.remove_child(label);
                        alternativeEmulator.prepend_child("label").text().set(
                            system->getAlternativeEmulator().c_str());
                    }
                    else if (!label) {
                        alternativeEmulator.prepend_child("label").text().set(
                            system->getAlternativeEmulator().c_str());
                    }
                }
                else if (alternativeEmulator) {
                    alternativeEmulator.parent().remove_child(alternativeEmulator);
                }
            }
            if (updateScreenLaunch) {
                pugi::xml_node launchOnOtherScreen {root.child("launchOnOtherScreen")};

                if (!system->getLaunchOnOtherScreen()) {
                    if (launchOnOtherScreen) {
                        launchOnOtherScreen.parent().remove_child(launchOnOtherScreen);
                        LOG(LogWarning) << "GamelistFileParser::updateGamelist(): Removed an extra "
                                           "launchOnOtherScreen tag for system \""
                                        << system->getName() << "\"";
                    }

                    root.prepend_child("launchOnOtherScreen").text().set("false");
                    launchOnOtherScreen = root.child("launchOnOtherScreen");
                }
                else if (launchOnOtherScreen) {
                    hasLaunchOnOtherScreenTag = true;
                    launchOnOtherScreen.parent().remove_child(launchOnOtherScreen);
                }
            }
        }
        else {
            if (updateAlternativeEmulator && system->getAlternativeEmulator() != "") {
                pugi::xml_node alternativeEmulator {doc.prepend_child("alternativeEmulator")};
                alternativeEmulator.prepend_child("label").text().set(
                    system->getAlternativeEmulator().c_str());
            }
            // Set up an empty gamelist to append to.
            root = doc.append_child("gameList");

            if (updateScreenLaunch && !system->getLaunchOnOtherScreen())
                root.prepend_child("launchOnOtherScreen").text().set("false");
        }

        // Now we have all the information from the XML file, so iterate
        // through all our games and add the information from there.
        FileData* rootFolder {system->getRootFolder()};
        if (rootFolder != nullptr) {
            int numUpdated {0};

            // Index the existing entries once. The linear scan this replaces compared every
            // changed record against every node, which made an ordinary update quadratic.
            const std::string& startPath {system->getStartPath()};
            EntryMap entryIndex {indexEntries(root, startPath, false)};
            EntryMap canonicalIndex;
            bool canonicalIndexBuilt {false};
            EntryMap portCanonicalIndex;
            bool portCanonicalIndexBuilt {false};

            // Collect files across both top-level and port roots.
            std::vector<FileData*> files;
            for (FileData* currentRoot : system->getAllRootFolders()) {
                std::vector<FileData*> rootFiles {currentRoot->getFilesRecursive(GAME | FOLDER)};
                files.insert(files.end(), rootFiles.begin(), rootFiles.end());
            }
            // Iterate through all files, checking if they're already in the XML file.
            for (std::vector<FileData*>::const_iterator fit {files.cbegin()}; // Line break.
                 fit != files.cend(); ++fit) {
                const std::string& tag {((*fit)->getType() == GAME) ? "game" : "folder"};

                // Do not touch if it wasn't changed and is not flagged for deletion.
                if (!(*fit)->metadata.wasChanged() && !(*fit)->getDeletionFlag())
                    continue;

                // Top-level owns "./<rel>" when the same relative path exists in both roots.
                if (isShadowedPortRecord(*fit, *system))
                    continue;

                // Look the record up by its root-relative key first. The canonical index is only
                // needed for an entry that cannot be expressed relative to its root, such as one
                // written through a symlinked directory, so it is built at most once per root.
                const std::string& recordRoot {recordStartPath(*fit, *system)};
                const bool isPortRecord {system->getPortsRootFolder() != nullptr &&
                                         recordRoot == system->getPortsStartPath()};
                const std::string recordKey {entryKey((*fit)->getPath(), recordRoot)};
                pugi::xml_node existing {findIndexedEntry(entryIndex, tag.c_str(), recordKey)};

                if (!existing) {
                    EntryMap& activeCanonical {isPortRecord ? portCanonicalIndex : canonicalIndex};
                    bool& activeBuilt {isPortRecord ? portCanonicalIndexBuilt :
                                                      canonicalIndexBuilt};
                    if (!activeBuilt) {
                        activeCanonical = indexEntries(root, recordRoot, true);
                        activeBuilt = true;
                    }

                    existing =
                        findIndexedEntry(activeCanonical, tag.c_str(),
                                         Utils::FileSystem::getCanonicalPath((*fit)->getPath()));
                }

                // If the record is already in the XML file, remove the entry before adding it
                // back. Both indexes drop it, so a later record cannot match a removed node.
                if (existing) {
                    const std::string nodePath {Utils::FileSystem::resolveRelativePath(
                        existing.child("path").text().get(), startPath, true)};

                    entryIndex.erase(EntryKey {tag, entryKey(nodePath, startPath)});
                    if (canonicalIndexBuilt) {
                        canonicalIndex.erase(
                            EntryKey {tag, Utils::FileSystem::getCanonicalPath(nodePath)});
                    }
                    if (portCanonicalIndexBuilt) {
                        const std::string portNodePath {Utils::FileSystem::resolveRelativePath(
                            existing.child("path").text().get(), system->getPortsStartPath(),
                            true)};
                        portCanonicalIndex.erase(
                            EntryKey {tag, Utils::FileSystem::getCanonicalPath(portNodePath)});
                    }

                    root.remove_child(existing);
                    if ((*fit)->getDeletionFlag())
                        ++numUpdated;
                }

                // Add the game to the file, unless it's flagged for deletion.
                if (!(*fit)->getDeletionFlag()) {
                    addFileDataNode(root, *fit, tag, system);
                    (*fit)->metadata.resetChangedFlag();
                    ++numUpdated;
                }
            }

            // Now write the file.
            if (numUpdated > 0 || updateAlternativeEmulator || updateScreenLaunch) {
                // Make sure the folders leading up to this path exist (or the write will fail).
                const std::string& xmlWritePath {system->getGamelistPath(true)};
                Utils::FileSystem::createDirectory(Utils::FileSystem::getParent(xmlWritePath));

                if (updateAlternativeEmulator) {
                    if (hasAlternativeEmulatorTag && system->getAlternativeEmulator() == "") {
                        LOG(LogDebug) << "GamelistFileParser::updateGamelist(): Removed the "
                                         "alternativeEmulator tag for system \""
                                      << system->getName() << "\" as the default emulator \""
                                      << system->getSystemEnvData()->mLaunchCommands.front().label
                                      << "\" was selected";
                    }
                    else if (system->getAlternativeEmulator() != "") {
                        LOG(LogDebug) << "GamelistFileParser::updateGamelist(): "
                                         "Added/updated the alternativeEmulator tag for system \""
                                      << system->getName() << "\" to \""
                                      << system->getAlternativeEmulator() << "\"";
                    }
                }
                if (updateScreenLaunch) {
                    if (hasLaunchOnOtherScreenTag && system->getLaunchOnOtherScreen()) {
                        LOG(LogDebug) << "GamelistFileParser::updateGamelist(): Removed the "
                                         "launchOnOtherScreen tag for system \""
                                      << system->getName() << "\"";
                    }
                    else if (!system->getLaunchOnOtherScreen()) {
                        LOG(LogDebug) << "GamelistFileParser::updateGamelist(): "
                                         "Added the launchOnOtherScreen tag for system \""
                                      << system->getName() << "\"";
                    }
                }
                if (numUpdated > 0) {
                    LOG(LogDebug) << "GamelistFileParser::updateGamelist(): Added/updated "
                                  << numUpdated
                                  << (numUpdated == 1 ? " entity in \"" : " entities in \"")
#if defined(_WIN64)
                                  << Utils::String::replace(xmlWritePath, "/", "\\") << "\"";
#else
                                  << xmlWritePath << "\"";
#endif
                }
#if defined(_WIN64)
                if (!doc.save_file(Utils::String::stringToWideString(xmlWritePath).c_str())) {
#else
                if (!doc.save_file(xmlWritePath.c_str())) {
#endif
                    LOG(LogError) << "Error saving gamelist.xml to \"" << xmlWritePath
                                  << "\" (for system " << system->getName() << ")";
                }
            }
        }
        else {
            LOG(LogError) << "Found no root folder for system \"" << system->getName() << "\"";
        }
    }

    namespace
    {
        // True when the element name is a declared metadata key of the record type.
        bool isDeclaredKey(const std::string& key, const MetaDataListType type)
        {
            for (const MetaDataDecl& decl : getMDDByType(type)) {
                if (decl.key == key)
                    return true;
            }

            return false;
        }
    } // namespace

    std::string writeSharedDocument(const std::string& existingBytes,
                                    const SystemData& system,
                                    const std::vector<const FileData*>& records)
    {
        pugi::xml_document document;
        pugi::xml_node root;

        if (!existingBytes.empty()) {
            const pugi::xml_parse_result result {
                document.load_buffer(existingBytes.data(), existingBytes.size())};
            if (!result) {
                LOG(LogError) << "GamelistFileParser::writeSharedDocument(): Could not parse the "
                                 "existing gamelist: "
                              << result.description();
                return "";
            }

            root = document.child("gameList");
            if (!root) {
                LOG(LogError) << "GamelistFileParser::writeSharedDocument(): Couldn't find a "
                                 "<gameList> node";
                return "";
            }
        }
        else {
            root = document.append_child("gameList");
        }

        // System preferences are personal state, so the shared document carries none of them.
        for (pugi::xml_node preference :
             {document.child("alternativeEmulator"), root.child("alternativeEmulator"),
              root.child("launchOnOtherScreen")}) {
            if (preference)
                preference.parent().remove_child(preference);
        }

        // The index is built once for the document, exactly as updateGamelist builds it: the
        // root-relative key first, and a canonical-path index per root for an entry written
        // through a symlinked directory, built at most once and only when it is needed.
        const std::string& startPath {system.getStartPath()};
        EntryMap entryIndex {indexEntries(root, startPath, false)};
        EntryMap canonicalIndex;
        bool canonicalIndexBuilt {false};
        EntryMap portCanonicalIndex;
        bool portCanonicalIndexBuilt {false};

        for (const FileData* record : records) {
            if (record == nullptr || record->getType() == PLACEHOLDER)
                continue;

            // Top-level owns "./<rel>" when the same relative path exists in both roots.
            if (isShadowedPortRecord(record, system))
                continue;

            const bool isGame {record->getType() == GAME};
            const char* tag {isGame ? "game" : "folder"};
            const MetaDataListType type {isGame ? GAME_METADATA : FOLDER_METADATA};

            const std::string& recordRoot {recordStartPath(record, system)};
            const bool isPortRecord {system.getPortsRootFolder() != nullptr &&
                                     recordRoot == system.getPortsStartPath()};
            const std::string recordKey {entryKey(record->getPath(), recordRoot)};
            pugi::xml_node existing {findIndexedEntry(entryIndex, tag, recordKey)};

            if (!existing) {
                EntryMap& activeCanonical {isPortRecord ? portCanonicalIndex : canonicalIndex};
                bool& activeBuilt {isPortRecord ? portCanonicalIndexBuilt : canonicalIndexBuilt};
                if (!activeBuilt) {
                    activeCanonical = indexEntries(root, recordRoot, true);
                    activeBuilt = true;
                }

                existing = findIndexedEntry(activeCanonical, tag,
                                            Utils::FileSystem::getCanonicalPath(record->getPath()));
            }

            // Unrecognized children survive the rewrite; the legacy writer drops them.
            std::vector<pugi::xml_node> unrecognized;
            if (existing) {
                for (pugi::xml_node child {existing.first_child()}; child;
                     child = child.next_sibling()) {
                    const std::string name {child.name()};
                    if (name != "path" && !isDeclaredKey(name, type))
                        unrecognized.push_back(child);
                }
            }

            pugi::xml_node node {root.append_child(tag)};
            record->metadata.appendToXML(node, true, recordRoot, MD_FILTER_SHARED);
            node.prepend_child("path").text().set(
                Utils::FileSystem::createRelativePath(record->getPath(), recordRoot, false)
                    .c_str());

            // The unrecognized children are handles into the old entry. Keep that entry alive
            // until their copies belong to the new node; removing it first invalidates them.
            for (pugi::xml_node child : unrecognized)
                node.append_copy(child);

            // Drop the replaced entry from both indexes, as updateGamelist does, so a later
            // record cannot match a removed node.
            if (existing) {
                const std::string nodePath {Utils::FileSystem::resolveRelativePath(
                    existing.child("path").text().get(), startPath, true)};

                entryIndex.erase(EntryKey {tag, entryKey(nodePath, startPath)});
                if (canonicalIndexBuilt) {
                    canonicalIndex.erase(
                        EntryKey {tag, Utils::FileSystem::getCanonicalPath(nodePath)});
                }
                if (portCanonicalIndexBuilt) {
                    const std::string portNodePath {Utils::FileSystem::resolveRelativePath(
                        existing.child("path").text().get(), system.getPortsStartPath(), true)};
                    portCanonicalIndex.erase(
                        EntryKey {tag, Utils::FileSystem::getCanonicalPath(portNodePath)});
                }

                root.remove_child(existing);
            }
        }

        std::ostringstream stream;
        document.save(stream, "\t", pugi::format_default, pugi::encoding_auto);

        return stream.str();
    }

} // namespace GamelistFileParser
