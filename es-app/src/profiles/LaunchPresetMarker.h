//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetMarker.h
//
//  Cached gamelist ad-hoc marker state. Rendering queries only the in-memory cache; the entries
//  are updated by the profile store mutations, launch persistence and explicit refreshes when
//  presets, defaults or ad-hoc state change.
//

#ifndef ES_APP_PROFILES_LAUNCH_PRESET_MARKER_H
#define ES_APP_PROFILES_LAUNCH_PRESET_MARKER_H

#include "SystemCommand.h"

#include <string>
#include <vector>

namespace ProfilePresets
{
    class Store;
}

namespace LaunchPresets
{
    struct IntegratedSystemCommands {
        std::string system;
        std::vector<LaunchCommand> commands;
    };

    // Pure memory lookup of the star marker for one game. No disk or process access.
    bool isAdHocMarkerActive(const ProfilePresets::Store* store,
                             const std::string& system,
                             const std::string& gameKey);

    // Records a known marker transition for one game.
    void setAdHocMarker(const ProfilePresets::Store* store,
                        const std::string& system,
                        const std::string& gameKey,
                        const bool active);
    void clearAdHocMarker(const ProfilePresets::Store* store,
                          const std::string& system,
                          const std::string& gameKey);

    // Drops markers for games that no longer have a stored ad-hoc game default.
    void syncAdHocMarkersWithStore(const ProfilePresets::Store& store);

    // Recomputes every marker from the store's ad-hoc defaults and the current device presets.
    // This may invoke the configurator validate subprocess and must not be called from rendering.
    void refreshAdHocMarkers(const ProfilePresets::Store* store,
                             const std::vector<IntegratedSystemCommands>& systems);
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_LAUNCH_PRESET_MARKER_H
