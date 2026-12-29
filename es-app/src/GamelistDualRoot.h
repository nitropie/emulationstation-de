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

    // The entries of a gamelist document, indexed once so that an ordinary update is not
    // quadratic. A record is looked up by its root-relative key first. The canonical index is only
    // needed for an entry that cannot be expressed relative to its root, such as one written
    // through a symlinked directory, so it is built at most once per root.
    class DocumentEntryIndex
    {
    public:
        DocumentEntryIndex(pugi::xml_node root, const SystemData& system);

        // The node of the record at the path, which is relative to the given record root.
        pugi::xml_node findExisting(const std::string& path,
                                    const std::string& recordRoot,
                                    const char* tag);

        // Drops the node from every index that was built, so a later record cannot match it. The
        // node itself is removed from the document by the caller.
        void eraseExisting(pugi::xml_node existing, const char* tag);

    private:
        pugi::xml_node mRoot;
        const SystemData& mSystem;
        const std::string mStartPath;
        EntryMap mEntryIndex;
        EntryMap mCanonicalIndex;
        bool mCanonicalIndexBuilt {false};
        EntryMap mPortCanonicalIndex;
        bool mPortCanonicalIndexBuilt {false};
    };
} // namespace GamelistDualRoot

#endif // ES_APP_GAMELIST_DUAL_ROOT_H
