//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PortsSmartFolder.h
//
//  Pure model helpers for the virtual Ports smart folder: collecting port-root game entries across
//  real game systems, building the flat Ports projection using CollectionFileData (preserving each
//  entry's source SystemData*), and finding a game by relative path across both top-level and port
//  roots. Contains no GUI headers.
//

#ifndef ES_APP_PROFILES_PORTS_SMART_FOLDER_H
#define ES_APP_PROFILES_PORTS_SMART_FOLDER_H

#include <string>
#include <vector>

class FileData;
class SystemData;

namespace PortsSmartFolder
{
    struct PortEntry {
        SystemData* engineSystem;
        FileData* sourceFile;
    };

    // Returns the sibling ports/<systemName> root for a top-level system ROM directory.
    std::string portsDirectoryForSystem(const std::string& startPath,
                                        const std::string& systemName);

    // True when root has at least one visible entry for the current hidden-game setting.
    bool hasVisibleGames(const FileData* root);

    // Collects every GAME entry from each non-collection system's port root (skipping "ports").
    std::vector<PortEntry> collectPortEntries(const std::vector<SystemData*>& gameSystems);

    // True when at least one non-collection system has a GAME entry in its port root.
    bool hasAnyPortEntries(const std::vector<SystemData*>& gameSystems);

    // Rebuilds portsSystem's root folder as a projection of CollectionFileData entries wrapping
    // the real source FileData* nodes from each system's port root. When groupByEngine is false,
    // emits one flat sorted list; when true, emits one folder per non-empty engine system labeled
    // with that system's fullName.
    void populatePortsRoot(SystemData* portsSystem,
                           const std::vector<SystemData*>& gameSystems,
                           bool groupByEngine = false);

    // Finds a GAME entry matching `relativePath` in either `system`'s top-level root or its port
    // root. Returns nullptr if absent.
    FileData* findGameByRelativePath(SystemData* system, const std::string& relativePath);

    // Finds the first existing child node (game or folder) matching `relativePath` in `system`'s
    // top-level root or port root, including hidden entries still tracked in mChildrenByFilename.
    FileData* findNodeIncludingHidden(SystemData* system,
                                      const std::string& relativePath,
                                      FileData*& owningRoot);
} // namespace PortsSmartFolder

#endif // ES_APP_PROFILES_PORTS_SMART_FOLDER_H
