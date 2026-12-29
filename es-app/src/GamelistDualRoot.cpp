//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GamelistDualRoot.cpp
//
//  Dual-root gamelist helpers and XML entry indexing.
//

#include "GamelistDualRoot.h"

#include "FileData.h"
#include "Log.h"
#include "SystemData.h"
#include "utils/FileSystemUtil.h"

namespace GamelistDualRoot
{
    std::vector<SystemRoot> systemRoots(SystemData* system)
    {
        std::vector<SystemRoot> roots;
        if (system->getRootFolder() != nullptr && system->getSystemEnvData() != nullptr)
            roots.push_back({system->getRootFolder(), system->getSystemEnvData(), false});
        if (system->getPortsRootFolder() != nullptr && system->getPortSystemEnvData() != nullptr)
            roots.push_back({system->getPortsRootFolder(), system->getPortSystemEnvData(), true});
        return roots;
    }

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

    bool isShadowedPortTarget(SystemData* system,
                              const SystemRoot& target,
                              const std::string& relative)
    {
        return target.isPort && topRootOwnsRelative(*system, relative);
    }

    bool isEntryPresentAtTarget(SystemData* system,
                                const SystemRoot& target,
                                const std::string& rawPath,
                                const std::string& path,
                                const std::string& relative,
                                const bool trustGamelist)
    {
        const bool existsAtTarget {Utils::FileSystem::exists(path)};
        bool existsOnlyInPortRoot {false};
        if (!target.isPort && trustGamelist && !existsAtTarget &&
            !hasLoadedEntry(target.folder, relative) && system->getPortsRootFolder() != nullptr &&
            system->getPortSystemEnvData() != nullptr) {
            const std::string portPath {Utils::FileSystem::resolveRelativePath(
                rawPath, system->getPortsStartPath(), false)};
            bool portContains {false};
            const std::string portRel {Utils::FileSystem::removeCommonPath(
                portPath, system->getPortsStartPath(), portContains)};
            existsOnlyInPortRoot = portContains &&
                                   Utils::FileSystem::isNormalizedRelativePath(portRel) &&
                                   (Utils::FileSystem::exists(portPath) ||
                                    hasLoadedEntry(system->getPortsRootFolder(), portRel));
        }
        const bool present {target.isPort ?
                                (existsAtTarget || hasLoadedEntry(target.folder, relative)) :
                                (!existsOnlyInPortRoot && (trustGamelist || existsAtTarget))};
        return present;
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
    EntryMap indexEntries(pugi::xml_node root, const std::string& startPath, const bool canonical)
    {
        EntryMap entries;

        for (const char* tag : {"game", "folder"}) {
            for (pugi::xml_node node {root.child(tag)}; node; node = node.next_sibling(tag)) {
                const pugi::xml_node pathNode {node.child("path")};

                if (!pathNode) {
                    LOG(LogError) << "<" << tag << "> node contains no <path> child";
                    continue;
                }

                const std::string nodePath {
                    Utils::FileSystem::resolveRelativePath(pathNode.text().get(), startPath, true)};
                const std::string key {canonical ? Utils::FileSystem::getCanonicalPath(nodePath) :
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

    DocumentEntryIndex::DocumentEntryIndex(pugi::xml_node root, const SystemData& system)
        : mRoot {root}
        , mSystem {system}
        , mStartPath {system.getStartPath()}
        , mEntryIndex {indexEntries(root, mStartPath, false)}
    {
    }

    pugi::xml_node DocumentEntryIndex::findExisting(const std::string& path,
                                                    const std::string& recordRoot,
                                                    const char* tag)
    {
        const bool isPortRecord {mSystem.getPortsRootFolder() != nullptr &&
                                 recordRoot == mSystem.getPortsStartPath()};
        const std::string recordKey {entryKey(path, recordRoot)};
        pugi::xml_node existing {findIndexedEntry(mEntryIndex, tag, recordKey)};

        if (!existing) {
            EntryMap& activeCanonical {isPortRecord ? mPortCanonicalIndex : mCanonicalIndex};
            bool& activeBuilt {isPortRecord ? mPortCanonicalIndexBuilt : mCanonicalIndexBuilt};
            if (!activeBuilt) {
                activeCanonical = indexEntries(mRoot, recordRoot, true);
                activeBuilt = true;
            }

            existing =
                findIndexedEntry(activeCanonical, tag, Utils::FileSystem::getCanonicalPath(path));
        }

        return existing;
    }

    void DocumentEntryIndex::eraseExisting(pugi::xml_node existing, const char* tag)
    {
        const std::string nodePath {Utils::FileSystem::resolveRelativePath(
            existing.child("path").text().get(), mStartPath, true)};

        mEntryIndex.erase(EntryKey {tag, entryKey(nodePath, mStartPath)});
        if (mCanonicalIndexBuilt)
            mCanonicalIndex.erase(EntryKey {tag, Utils::FileSystem::getCanonicalPath(nodePath)});
        if (mPortCanonicalIndexBuilt) {
            const std::string portNodePath {Utils::FileSystem::resolveRelativePath(
                existing.child("path").text().get(), mSystem.getPortsStartPath(), true)};
            mPortCanonicalIndex.erase(
                EntryKey {tag, Utils::FileSystem::getCanonicalPath(portNodePath)});
        }
    }

} // namespace GamelistDualRoot
