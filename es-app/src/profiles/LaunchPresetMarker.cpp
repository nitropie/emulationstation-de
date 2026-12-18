//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetMarker.cpp
//

#include "profiles/LaunchPresetMarker.h"

#include "Log.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfilePresetStore.h"

#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace
{
    using MarkerKey = std::tuple<const ProfilePresets::Store*, std::string, std::string>;

    std::map<MarkerKey, bool>& markerCache()
    {
        static std::map<MarkerKey, bool> cache;
        return cache;
    }

    bool loadDevicePresets(LaunchPresets::DevicePresets& devices,
                           const Configurator::Client& client,
                           const std::string& launcherPrefix,
                           const std::string& system)
    {
        std::string error;
        bool loaded {true};
        if (!devices.loadSystem(client, launcherPrefix, system, error)) {
            LOG(LogWarning) << "Cannot load device presets: " << error;
            loaded = false;
        }
        error.clear();
        if (!devices.loadLaunchDefaultsFile(
                LaunchPresets::DevicePresets::defaultLaunchDefaultsPath(), error)) {
            LOG(LogWarning) << "Cannot load launch defaults: " << error;
        }
        return loaded;
    }
} // namespace

namespace LaunchPresets
{
    bool isAdHocMarkerActive(const ProfilePresets::Store* store,
                             const std::string& system,
                             const std::string& gameKey)
    {
        if (store == nullptr || system.empty() || gameKey.empty())
            return false;
        const auto found {markerCache().find({store, system, gameKey})};
        return found != markerCache().end() && found->second;
    }

    void setAdHocMarker(const ProfilePresets::Store* store,
                        const std::string& system,
                        const std::string& gameKey,
                        const bool active)
    {
        if (store == nullptr || system.empty() || gameKey.empty())
            return;
        if (active)
            markerCache()[{store, system, gameKey}] = true;
        else
            markerCache().erase({store, system, gameKey});
    }

    void clearAdHocMarker(const ProfilePresets::Store* store,
                          const std::string& system,
                          const std::string& gameKey)
    {
        if (store == nullptr)
            return;
        markerCache().erase({store, system, gameKey});
    }

    void syncAdHocMarkersWithStore(const ProfilePresets::Store& store)
    {
        std::vector<ProfilePresets::AdHocGameDefault> defaults;
        std::string error;
        if (!store.listAdHocGameDefaults(defaults, error)) {
            LOG(LogWarning) << "Cannot list the ad-hoc game defaults: " << error;
            return;
        }
        std::set<std::pair<std::string, std::string>> active;
        for (const ProfilePresets::AdHocGameDefault& entry : defaults)
            active.emplace(entry.system, entry.gameKey);
        for (auto it = markerCache().begin(); it != markerCache().end();) {
            if (std::get<0>(it->first) == &store &&
                active.find({std::get<1>(it->first), std::get<2>(it->first)}) == active.end()) {
                it = markerCache().erase(it);
            }
            else {
                ++it;
            }
        }
    }

    void refreshAdHocMarkers(const ProfilePresets::Store* store,
                             const std::vector<IntegratedSystemCommands>& systems)
    {
        if (store == nullptr) {
            for (auto it = markerCache().begin(); it != markerCache().end();) {
                if (std::get<0>(it->first) == store)
                    it = markerCache().erase(it);
                else
                    ++it;
            }
            return;
        }

        std::vector<ProfilePresets::AdHocGameDefault> defaults;
        std::string error;
        if (!store->listAdHocGameDefaults(defaults, error)) {
            LOG(LogWarning) << "Cannot list the ad-hoc game defaults: " << error;
            return;
        }
        std::set<std::pair<std::string, std::string>> active;
        for (const ProfilePresets::AdHocGameDefault& entry : defaults)
            active.emplace(entry.system, entry.gameKey);
        for (auto it = markerCache().begin(); it != markerCache().end();) {
            if (std::get<0>(it->first) == store &&
                active.find({std::get<1>(it->first), std::get<2>(it->first)}) == active.end())
                it = markerCache().erase(it);
            else
                ++it;
        }
        if (defaults.empty())
            return;

        std::map<std::string, const IntegratedSystemCommands*> systemsByName;
        for (const IntegratedSystemCommands& entry : systems)
            systemsByName.emplace(entry.system, &entry);

        Configurator::Client client;
        for (const ProfilePresets::AdHocGameDefault& entry : defaults) {
            const MarkerKey key {store, entry.system, entry.gameKey};
            // Store mutations update or clear the cached marker synchronously; a cached entry
            // already reflects the current stored state, so refreshes from rendering/UI paths do
            // not need to spawn the configurator again.
            if (markerCache().find(key) != markerCache().end())
                continue;
            const auto systemFound {systemsByName.find(entry.system)};
            if (systemFound == systemsByName.end())
                continue;
            const LaunchCommand* integrated {
                SystemCommands::findIntegratedCommand(systemFound->second->commands, entry.system)};
            if (integrated == nullptr)
                continue;
            DevicePresets devices;
            if (!loadDevicePresets(devices, client, integrated->command, entry.system))
                continue;
            Resolver resolver {client, devices, store};
            ResolvedPreset resolved;
            std::string resolveError;
            const bool resolvedAdHoc {resolver.resolve(integrated->command, entry.system,
                                                       entry.gameKey, resolved, resolveError,
                                                       &systemFound->second->commands) &&
                                      resolved.isAdHoc};
            markerCache()[key] = resolvedAdHoc;
        }
    }
} // namespace LaunchPresets
