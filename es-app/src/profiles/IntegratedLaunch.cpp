//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  IntegratedLaunch.cpp
//

#include "profiles/IntegratedLaunch.h"

#include "profiles/ConfiguratorClient.h"
#include "profiles/DeviceLaunchPresets.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfilePresetStore.h"
#include "utils/FileSystemUtil.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <vector>

#if !defined(_WIN64)
#include <sys/stat.h>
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

    bool writeAll(const int fd, const std::string& contents, std::string& error)
    {
        std::size_t written {0};
        while (written < contents.size()) {
#if defined(_WIN64)
            const int result {::write(fd, contents.data() + written,
                                      static_cast<unsigned int>(contents.size() - written))};
#else
            const ssize_t result {::write(fd, contents.data() + written,
                                          contents.size() - written)};
#endif
            if (result < 0) {
                if (errno == EINTR)
                    continue;
                error = "cannot write the per-launch option set: " +
                        std::string {std::strerror(errno)};
                return false;
            }
            if (result == 0) {
                error = "cannot write the per-launch option set: short write";
                return false;
            }
            written += static_cast<std::size_t>(result);
        }
        return true;
    }
} // namespace

namespace LaunchPresets
{
    PerLaunchOptionSetFile::~PerLaunchOptionSetFile()
    {
        remove();
    }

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
        const std::string pattern {(std::filesystem::path {directory} / "es-de-option-set-XXXXXX")
                                       .string()};
        std::vector<char> buffer {pattern.begin(), pattern.end()};
        buffer.push_back('\0');
        const int fd {::mkstemp(buffer.data())};
        if (fd < 0) {
            error = "cannot create the per-launch option set in \"" + directory + "\": " +
                    std::string {std::strerror(errno)};
            return false;
        }
        const std::string path {buffer.data()};
        ::fchmod(fd, 0600);
        std::string writeError;
        const bool written {writeAll(fd, optionSetJson, writeError)};
        const int savedErrno {errno};
        if (::close(fd) != 0 && written) {
            writeError = "cannot close the per-launch option set: " +
                         std::string {std::strerror(errno)};
            ::unlink(path.c_str());
            error = writeError;
            return false;
        }
        if (!written) {
            ::unlink(path.c_str());
            error = writeError.empty() ? "cannot write the per-launch option set" : writeError;
            (void)savedErrno;
            return false;
        }
        mPath = path;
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
        if (!store->setAdHocConfiguration(
                {system, gameKey, optionSetJson, sourcePresetUuid}, error))
            return false;
        if (!store->setUserGameDefault(
                system, gameKey,
                {ProfilePresets::UserGameDefaultKind::AdHoc, ""}, error))
            return false;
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
        return store->clearAdHocConfiguration(system, gameKey, error);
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
        if (!foundDefault || gameDefault.kind != ProfilePresets::UserGameDefaultKind::AdHoc)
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
        DevicePresetReader devices;
        std::string deviceError;
        (void)devices.loadFile(DevicePresetReader::defaultPresetsPath(), deviceError);
        (void)devices.loadLaunchDefaultsFile(DevicePresetReader::defaultLaunchDefaultsPath(),
                                             deviceError);
        Configurator::Client client;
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
