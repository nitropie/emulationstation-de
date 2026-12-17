//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetMarker.cpp
//

#include "profiles/LaunchPresetMarker.h"

#include "Log.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DeviceLaunchPresets.h"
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

    bool loadDevicePresets(LaunchPresets::DevicePresetReader& devices)
    {
        std::string error;
        bool loaded {true};
        if (!devices.loadFile(LaunchPresets::DevicePresetReader::defaultPresetsPath(), error)) {
            LOG(LogWarning) << "Cannot load device launch presets: " << error;
            loaded = false;
        }
        error.clear();
        if (!devices.loadLaunchDefaultsFile(
                LaunchPresets::DevicePresetReader::defaultLaunchDefaultsPath(), error)) {
            LOG(LogWarning) << "Cannot load launch defaults: " << error;
            loaded = false;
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
        for (auto it = markerCache().begin(); it != markerCache().end();) {
            if (std::get<0>(it->first) == store)
                it = markerCache().erase(it);
            else
                ++it;
        }
        if (store == nullptr)
            return;

        std::vector<ProfilePresets::AdHocGameDefault> defaults;
        std::string error;
        if (!store->listAdHocGameDefaults(defaults, error)) {
            LOG(LogWarning) << "Cannot list the ad-hoc game defaults: " << error;
            return;
        }
        if (defaults.empty())
            return;

        DevicePresetReader devices;
        loadDevicePresets(devices);
        std::map<std::string, const IntegratedSystemCommands*> systemsByName;
        for (const IntegratedSystemCommands& entry : systems)
            systemsByName.emplace(entry.system, &entry);

        Configurator::Client client;
        for (const ProfilePresets::AdHocGameDefault& entry : defaults) {
            const auto systemFound {systemsByName.find(entry.system)};
            if (systemFound == systemsByName.end())
                continue;
            const LaunchCommand* integrated {
                SystemCommands::findIntegratedCommand(systemFound->second->commands, entry.system)};
            if (integrated == nullptr)
                continue;
            Resolver resolver {client, devices, store};
            ResolvedPreset resolved;
            std::string resolveError;
            if (resolver.resolve(integrated->command, entry.system, entry.gameKey, resolved,
                                 resolveError, &systemFound->second->commands) &&
                resolved.isAdHoc) {
                markerCache()[{store, entry.system, entry.gameKey}] = true;
            }
        }
    }
} // namespace LaunchPresets
