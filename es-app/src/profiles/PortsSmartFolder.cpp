//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PortsSmartFolder.cpp
//
//  Pure model helpers for the virtual Ports smart folder.
//

#include "profiles/PortsSmartFolder.h"

#include "FileData.h"
#include "FileFilterIndex.h"
#include "Settings.h"
#include "SystemData.h"
#include "utils/FileSystemUtil.h"

#include <algorithm>
#include <map>
#include <vector>

namespace PortsSmartFolder
{
    std::string portsDirectoryForSystem(const std::string& startPath, const std::string& systemName)
    {
        if (systemName.empty() || systemName == "ports" || startPath.empty())
            return "";

        std::string normalized {Utils::FileSystem::getGenericPath(startPath)};
        while (normalized.size() > 1 && normalized.back() == '/')
            normalized.pop_back();
        if (normalized.empty() || normalized == "/")
            return "";

        std::string parent {
            Utils::FileSystem::getGenericPath(Utils::FileSystem::getParent(normalized))};
        while (parent.size() > 1 && parent.back() == '/')
            parent.pop_back();
        if (parent.empty() || parent == normalized)
            return "";
        if (Utils::FileSystem::getFileName(parent) == "ports")
            return "";

        return (parent == "/" ? "" : parent) + "/ports/" + systemName;
    }

    bool hasVisibleGames(const FileData* root)
    {
        if (root == nullptr || root->getChildrenByFilename().empty())
            return false;

        if (Settings::getInstance()->getBool("ShowHiddenGames"))
            return true;

        for (FileData* entry : root->getChildrenRecursive()) {
            if (entry->getType() != FOLDER && !entry->getHidden())
                return true;
        }

        return false;
    }

    std::vector<PortEntry> collectPortEntries(const std::vector<SystemData*>& gameSystems)
    {
        std::vector<PortEntry> entries;
        for (SystemData* system : gameSystems) {
            if (system == nullptr || system->isCollection() || !system->isGameSystem() ||
                system->getName() == "ports")
                continue;
            FileData* portRoot {system->getPortsRootFolder()};
            if (portRoot == nullptr)
                continue;
            const std::vector<FileData*> games {portRoot->getFilesRecursive(GAME)};
            for (FileData* game : games) {
                if (game != nullptr && game->getType() == GAME)
                    entries.push_back(PortEntry {system, game});
            }
        }
        return entries;
    }

    bool hasAnyPortEntries(const std::vector<SystemData*>& gameSystems)
    {
        for (SystemData* system : gameSystems) {
            if (system == nullptr || system->isCollection() || !system->isGameSystem() ||
                system->getName() == "ports")
                continue;
            FileData* portRoot {system->getPortsRootFolder()};
            if (portRoot == nullptr)
                continue;
            if (!portRoot->getFilesRecursive(GAME).empty())
                return true;
        }
        return false;
    }

    void populatePortsRoot(SystemData* portsSystem,
                           const std::vector<SystemData*>& gameSystems,
                           const bool groupByEngine)
    {
        if (portsSystem == nullptr)
            return;
        FileData* rootFolder {portsSystem->getRootFolder()};
        if (rootFolder == nullptr)
            return;

        // Clear previous projected entries without deleting the real source FileData nodes.
        const std::vector<FileData*> existing {rootFolder->getChildren()};
        for (FileData* child : existing) {
            rootFolder->removeChild(child);
            delete child;
        }

        FileFilterIndex* index {portsSystem->getIndex()};
        if (index != nullptr)
            index->resetIndex();

        const bool favoritesFirst {Settings::getInstance()->getBool("FavoritesFirst")};
        const std::vector<PortEntry> entries {collectPortEntries(gameSystems)};
        if (groupByEngine) {
            std::map<SystemData*, FileData*> engineFolders;
            for (const PortEntry& entry : entries) {
                auto found {engineFolders.find(entry.engineSystem)};
                FileData* folder {nullptr};
                if (found == engineFolders.cend()) {
                    const std::string folderPath {portsSystem->getStartPath() + "/" +
                                                  entry.engineSystem->getName()};
                    folder = new FileData(FOLDER, folderPath, portsSystem->getSystemEnvData(),
                                          portsSystem);
                    folder->metadata.set("name", entry.engineSystem->getFullName());
                    folder->metadata.resetChangedFlag();
                    rootFolder->addChild(folder);
                    engineFolders.emplace(entry.engineSystem, folder);
                }
                else {
                    folder = found->second;
                }
                CollectionFileData* projected {
                    new CollectionFileData(entry.sourceFile, portsSystem)};
                folder->addChild(projected);
                if (index != nullptr)
                    index->addToIndex(projected);
            }
            portsSystem->setupSystemSortType(rootFolder);
            const auto& sortType {
                rootFolder->getSortTypeFromString(rootFolder->getSortTypeString())};
            for (const auto& entry : engineFolders) {
                FileData* folder {entry.second};
                folder->setSortTypeString(rootFolder->getSortTypeString());
                folder->sort(sortType, favoritesFirst);
            }
            rootFolder->sort(sortType, favoritesFirst);
            return;
        }

        for (const PortEntry& entry : entries) {
            CollectionFileData* projected {new CollectionFileData(entry.sourceFile, portsSystem)};
            rootFolder->addChild(projected);
            if (index != nullptr)
                index->addToIndex(projected);
        }

        portsSystem->setupSystemSortType(rootFolder);
        rootFolder->sort(rootFolder->getSortTypeFromString(rootFolder->getSortTypeString()),
                         favoritesFirst);
    }

    FileData* findGameByRelativePath(SystemData* system, const std::string& relativePath)
    {
        if (system == nullptr)
            return nullptr;
        for (FileData* root : system->getAllRootFolders()) {
            const std::string& rootPath {root->getPath()};
            for (FileData* file : root->getFilesRecursive(GAME)) {
                bool contains {false};
                const std::string relative {
                    Utils::FileSystem::removeCommonPath(file->getPath(), rootPath, contains)};
                if (contains && relative == relativePath)
                    return file;
            }
        }
        return nullptr;
    }

    FileData* findNodeIncludingHidden(SystemData* system,
                                      const std::string& relativePath,
                                      FileData*& owningRoot)
    {
        owningRoot = nullptr;
        if (system == nullptr)
            return nullptr;

        for (FileData* root : system->getAllRootFolders()) {
            const std::string& rootPath {root->getPath()};
            for (FileData* file : root->getFilesRecursive(GAME)) {
                bool contains {false};
                const std::string relative {
                    Utils::FileSystem::removeCommonPath(file->getPath(), rootPath, contains)};
                if (contains && relative == relativePath) {
                    owningRoot = root;
                    return file;
                }
            }
        }

        const std::string fileName {Utils::FileSystem::getFileName(relativePath)};
        for (FileData* root : system->getAllRootFolders()) {
            const auto& byName {root->getChildrenByFilename()};
            const auto found {byName.find(fileName)};
            if (found != byName.end()) {
                owningRoot = root;
                return found->second;
            }
        }
        return nullptr;
    }
} // namespace PortsSmartFolder
