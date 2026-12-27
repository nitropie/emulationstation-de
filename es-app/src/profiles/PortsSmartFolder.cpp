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
#include <vector>

namespace PortsSmartFolder
{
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

    void populatePortsRoot(SystemData* portsSystem, const std::vector<SystemData*>& gameSystems)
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

        const std::vector<PortEntry> entries {collectPortEntries(gameSystems)};
        for (const PortEntry& entry : entries) {
            CollectionFileData* projected {new CollectionFileData(entry.sourceFile, portsSystem)};
            rootFolder->addChild(projected);
            if (index != nullptr)
                index->addToIndex(projected);
        }

        portsSystem->setupSystemSortType(rootFolder);
        rootFolder->sort(rootFolder->getSortTypeFromString(rootFolder->getSortTypeString()),
                         Settings::getInstance()->getBool("FavoritesFirst"));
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
