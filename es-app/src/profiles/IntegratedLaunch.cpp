//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  IntegratedLaunch.cpp
//
//  Per-launch option-set file, launcher command assembly, and ad-hoc persistence helpers.
//

#include "profiles/IntegratedLaunch.h"

#include "Log.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"
#include "profiles/LaunchPresetMarker.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/TemporaryFile.h"
#include "utils/FileSystemUtil.h"

#include <cstdlib>
#include <filesystem>

#if !defined(_WIN64)
#include <unistd.h>
#endif

namespace
{
    bool createRuntimeDirectory(const std::string& directory, std::string& error)
    {
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        if (ec) {
            error = "cannot create the runtime directory \"" + directory + "\": " + ec.message();
            return false;
        }
        return true;
    }
} // namespace

namespace LaunchPresets
{
    PerLaunchOptionSetFile::~PerLaunchOptionSetFile() { remove(); }

    void PerLaunchOptionSetFile::remove()
    {
        if (mPath.empty())
            return;
#if !defined(_WIN64)
        ::unlink(mPath.c_str());
#endif
        mPath.clear();
    }

    bool PerLaunchOptionSetFile::write(const std::string& optionSetJson, std::string& error)
    {
        remove();
        error.clear();
#if defined(_WIN64)
        (void)optionSetJson;
        error = "the per-launch option set is not available on Windows";
        return false;
#else
        const std::string directory {runtimeDirectory()};
        if (!createRuntimeDirectory(directory, error))
            return false;
        ProfileTempFile::TemporaryFile file;
        std::string writeError;
        if (!file.write(directory, "es-de-option-set-", optionSetJson,
                        "the per-launch option set in \"" + directory + "\"", writeError)) {
            error = writeError.empty() ? "cannot write the per-launch option set" : writeError;
            return false;
        }
        mPath = file.release();
        return true;
#endif
    }

    std::string runtimeDirectory()
    {
        const char* runtime {std::getenv("XDG_RUNTIME_DIR")};
        if (runtime != nullptr && *runtime != '\0')
            return runtime;
        return Utils::FileSystem::getAppDataDirectory() + "/runtime";
    }

    std::string buildIntegratedRunCommand(const std::string& launcherPrefix,
                                          const std::string& system,
                                          const std::string& configPath,
                                          const std::string& romPath)
    {
        return launcherPrefix + " run --system " + Utils::FileSystem::getEscapedPath(system) +
               " --config " + Utils::FileSystem::getEscapedPath(configPath) + " -- " +
               Utils::FileSystem::getEscapedPath(romPath);
    }

    bool persistAdHocDefault(ProfilePresets::Store* store,
                             const std::string& system,
                             const std::string& gameKey,
                             const std::string& optionSetJson,
                             const std::string& sourcePresetUuid,
                             std::string& error)
    {
        error.clear();
        if (store == nullptr) {
            error = "the profile preset store is not available";
            return false;
        }
        Configurator::Preset parsed;
        Configurator::Error parseError;
        if (!Configurator::parsePresetText(optionSetJson, parsed, parseError)) {
            error = "the ad-hoc configuration is not a nitropod.preset document: " +
                    parseError.describe();
            return false;
        }
        if (parsed.templateId.empty()) {
            error = "the ad-hoc configuration is not a nitropod.preset document: preset has no "
                    "template";
            return false;
        }
        if (!store->setAdHocConfigurationWithGameDefault(
                {system, gameKey, optionSetJson, sourcePresetUuid}, error))
            return false;
        setAdHocMarker(store, system, gameKey, true);
        return true;
    }

    bool discardAdHocDefault(ProfilePresets::Store* store,
                             const std::string& system,
                             const std::string& gameKey,
                             std::string& error)
    {
        error.clear();
        if (store == nullptr) {
            error = "the profile preset store is not available";
            return false;
        }
        if (!store->clearAdHocConfiguration(system, gameKey, error))
            return false;
        clearAdHocMarker(store, system, gameKey);
        return true;
    }

    bool hasStoredAdHocDefault(const ProfilePresets::Store* store,
                               const std::string& system,
                               const std::string& gameKey)
    {
        if (store == nullptr || system.empty() || gameKey.empty())
            return false;
        ProfilePresets::UserGameDefault gameDefault;
        bool foundDefault {false};
        std::string error;
        if (!store->getUserGameDefault(system, gameKey, gameDefault, foundDefault, error))
            return false;
        if (!foundDefault || gameDefault.kind != ProfilePresets::UserGameDefaultKind::adHoc)
            return false;
        ProfilePresets::AdHocConfiguration adHoc;
        bool foundAdHoc {false};
        if (!store->getAdHocConfiguration(system, gameKey, adHoc, foundAdHoc, error))
            return false;
        return foundAdHoc;
    }

    bool isAdHocConfigurationEffective(const ProfilePresets::Store* store,
                                       const std::string& launcherPrefix,
                                       const std::string& system,
                                       const std::string& gameKey)
    {
        if (launcherPrefix.empty() || !hasStoredAdHocDefault(store, system, gameKey))
            return false;
        Configurator::Client client;
        DevicePresets devices;
        std::string deviceError;
        if (!devices.loadSystem(client, launcherPrefix, system, deviceError)) {
            LOG(LogWarning) << "Cannot load device presets: " << deviceError;
        }
        std::string defaultsError;
        if (!devices.loadLaunchDefaultsFile(DevicePresets::defaultLaunchDefaultsPath(),
                                            defaultsError)) {
            LOG(LogWarning) << "Cannot load launch defaults: " << defaultsError;
        }
        Resolver resolver {client, devices, store};
        ResolvedPreset resolved;
        std::string resolveError;
        if (!resolver.resolve(launcherPrefix, system, gameKey, resolved, resolveError))
            return false;
        return resolved.isAdHoc;
    }

    std::string gamelistDisplayName(const std::string& name, const bool adHocEffective)
    {
        if (!adHocEffective || name.empty())
            return name;
        return name + "*";
    }
} // namespace LaunchPresets
