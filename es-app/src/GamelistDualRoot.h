//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GamelistDualRoot.h
//
//  Dual-root gamelist helpers and XML entry indexing.
//

#ifndef ES_APP_GAMELIST_DUAL_ROOT_H
#define ES_APP_GAMELIST_DUAL_ROOT_H

#include "FileData.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

#include <pugixml.hpp>

class SystemData;
struct SystemEnvironmentData;

namespace GamelistDualRoot
{
    struct SystemRoot {
        FileData* folder;
        SystemEnvironmentData* env;
        bool isPort;
    };

    std::vector<SystemRoot> systemRoots(SystemData* system);
    FileData* findOrCreateFile(SystemData* system,
                               FileData* targetRootFolder,
                               SystemEnvironmentData* targetEnvData,
                               const std::string& path,
                               FileType type);
    const std::string& recordStartPath(const FileData* file, const SystemData& system);
    bool hasLoadedEntry(const FileData* root, const std::string& relative);
    void removeOrphanedNoLoadFolders(const SystemData& system);
    bool topRootOwnsRelative(const SystemData& system, const std::string& relative);
    bool isShadowedPortRecord(const FileData* file, const SystemData& system);
    bool isShadowedPortTarget(SystemData* system,
                              const SystemRoot& target,
                              const std::string& relative);
    bool isEntryPresentAtTarget(SystemData* system,
                                const SystemRoot& target,
                                const std::string& rawPath,
                                const std::string& path,
                                const std::string& relative,
                                const bool trustGamelist);
    void addFileDataNode(pugi::xml_node& parent,
                         const FileData* file,
                         const std::string& tag,
                         SystemData* system);

    // (tag, entry key) and the node it identifies.
    using EntryKey = std::pair<std::string, std::string>;
    using EntryMap = std::map<EntryKey, pugi::xml_node>;

    std::string entryKey(const std::string& absolutePath, const std::string& startPath);
    EntryMap indexEntries(pugi::xml_node root, const std::string& startPath, const bool canonical);
    pugi::xml_node findIndexedEntry(const EntryMap& entries,
                                    const char* tag,
                                    const std::string& key);
} // namespace GamelistDualRoot

#endif // ES_APP_GAMELIST_DUAL_ROOT_H
