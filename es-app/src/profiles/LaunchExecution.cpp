//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchExecution.cpp
//

#include "profiles/LaunchExecution.h"

#include "Log.h"
#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"
#include "profiles/LaunchPresetResolver.h"
#include "profiles/ProfilePresetStore.h"
#include "utils/FileSystemUtil.h"
#include "utils/PlatformUtil.h"
#include "utils/StringUtil.h"

namespace
{
    const LaunchCommand* findSelectionCommand(const std::vector<LaunchCommand>& commands,
                                              const std::string& system,
                                              const std::string& launcherLabel)
    {
        if (launcherLabel.empty())
            return SystemCommands::findIntegratedCommand(commands, system, "");
        for (const LaunchCommand& command : commands) {
            if (command.integrated && (command.system.empty() || command.system == system) &&
                command.label == launcherLabel)
                return &command;
        }
        return nullptr;
    }

    void loadDevicePresets(LaunchPresets::DevicePresets& devices,
                           const Configurator::Client& client,
                           const std::string& launcherPrefix,
                           const std::string& system)
    {
        std::string error;
        if (!devices.loadSystem(client, launcherPrefix, system, error)) {
            LOG(LogWarning) << "Cannot load device presets: " << error;
        }
        error.clear();
        if (!devices.loadLaunchDefaultsFile(
                LaunchPresets::DevicePresets::defaultLaunchDefaultsPath(), error)) {
            LOG(LogWarning) << "Cannot load launch defaults: " << error;
        }
    }

#if defined(DEINIT_ON_LAUNCH)
    class DisplayHandoffScope
    {
    public:
        explicit DisplayHandoffScope(const LaunchPresets::LaunchDisplayCallbacks& display)
            : mDisplay {display}
        {
            if (mDisplay.deinitDisplay)
                mDisplay.deinitDisplay();
        }

        ~DisplayHandoffScope()
        {
            if (mDisplay.initDisplay)
                mDisplay.initDisplay();
        }

        DisplayHandoffScope(const DisplayHandoffScope&) = delete;
        DisplayHandoffScope& operator=(const DisplayHandoffScope&) = delete;

    private:
        const LaunchPresets::LaunchDisplayCallbacks& mDisplay;
    };
#endif
} // namespace

namespace LaunchPresets
{
    EditorLaunchMode editorLaunchMode(const bool adHocSource, const bool editedFromOpened)
    {
        if (adHocSource)
            return {true, editedFromOpened};
        return {editedFromOpened, editedFromOpened};
    }

    std::string resolveDirectoryRomPath(const std::string& path, const bool isGame)
    {
        if (!isGame || !Utils::FileSystem::isDirectory(path))
            return path;
        for (std::string& file : Utils::FileSystem::getDirContent(path)) {
            if (Utils::FileSystem::getFileName(file) == Utils::FileSystem::getFileName(path) &&
                (Utils::FileSystem::isRegularFile(file) || Utils::FileSystem::isSymlink(file)))
                return file;
        }
        return path;
    }

    PrepareIntegratedStatus prepareIntegratedLaunch(const std::string& system,
                                                    const std::string& gameKey,
                                                    const std::string& gamePath,
                                                    const bool isGame,
                                                    const std::vector<LaunchCommand>& commands,
                                                    const LaunchSelectionRequest* selection,
                                                    const ProfilePresets::Store* store,
                                                    IntegratedLaunchPlan& plan,
                                                    std::string& error)
    {
        error.clear();
        plan.optionSetFile.remove();
        plan.system.clear();
        plan.gameKey.clear();
        plan.launcherPrefix.clear();
        plan.launcherLabel.clear();
        plan.sourcePresetUuid.clear();
        plan.optionSetJson.clear();
        plan.command.clear();
        plan.adHoc = false;
        plan.editedAdHoc = false;
        const LaunchCommand* defaultIntegrated {
            SystemCommands::findIntegratedCommand(commands, system)};
        if (selection != nullptr) {
            const LaunchCommand* selected {
                findSelectionCommand(commands, system, selection->launcherLabel)};
            if (selected == nullptr) {
                error = selection->launcherLabel.empty() ?
                            "system \"" + system + "\" has no integrated launcher" :
                            "system \"" + system + "\" has no integrated launcher matching \"" +
                                selection->launcherLabel + "\"";
                return PrepareIntegratedStatus::Failed;
            }
            plan.system = system;
            plan.gameKey = gameKey;
            plan.launcherPrefix = selected->command;
            plan.launcherLabel =
                selection->launcherLabel.empty() ? selected->label : selection->launcherLabel;
            plan.sourcePresetUuid = selection->presetUuid;
            plan.optionSetJson = selection->optionSetJson;
            plan.adHoc = selection->adHoc;
            plan.editedAdHoc = selection->editedAdHoc;
            LOG(LogInfo) << "Using selected integrated preset \"" << plan.launcherLabel
                         << "\" for system \"" << system << "\"";
        }
        else if (defaultIntegrated != nullptr) {
            Configurator::Client client;
            DevicePresets devices;
            loadDevicePresets(devices, client, defaultIntegrated->command, system);
            Resolver resolver {client, devices, store};
            ResolvedPreset resolved;
            std::string resolveError;
            if (!resolver.resolve(defaultIntegrated->command, system, gameKey, resolved,
                                  resolveError, &commands)) {
                error = resolveError;
                return PrepareIntegratedStatus::Failed;
            }
            const LaunchCommand* chosen {
                SystemCommands::findIntegratedCommand(commands, system, resolved.launcherLabel)};
            if (chosen == nullptr)
                chosen = defaultIntegrated;
            plan.system = system;
            plan.gameKey = gameKey;
            plan.launcherPrefix = chosen->command;
            plan.launcherLabel =
                resolved.launcherLabel.empty() ? chosen->label : resolved.launcherLabel;
            plan.sourcePresetUuid = resolved.presetUuid;
            plan.optionSetJson = resolved.optionSetJson;
            plan.adHoc = resolved.isAdHoc;
            plan.editedAdHoc = false;
            LOG(LogInfo) << "Resolved integrated preset \"" << resolved.name << "\" ("
                         << presetSourceName(resolved.source) << ") for system \"" << system
                         << "\"";
        }
        else {
            return PrepareIntegratedStatus::NotIntegrated;
        }

        const std::string romPath {resolveDirectoryRomPath(gamePath, isGame)};
        if (!plan.optionSetFile.write(plan.optionSetJson, error)) {
            LOG(LogError) << error;
            return PrepareIntegratedStatus::Failed;
        }
        plan.command = buildIntegratedRunCommand(plan.launcherPrefix, plan.system,
                                                 plan.optionSetFile.path(), romPath);
        return PrepareIntegratedStatus::Ready;
    }

    LaunchOutcome executePreparedIntegratedLaunch(const IntegratedLaunchPlan& plan,
                                                  ProfilePresets::Store* store,
                                                  const LaunchDisplayCallbacks& display)
    {
        LaunchOutcome outcome;
        outcome.integrated = true;
        outcome.system = plan.system;
        outcome.gameKey = plan.gameKey;
        outcome.sourcePresetUuid = plan.sourcePresetUuid;
        outcome.launcherLabel = plan.launcherLabel;
        outcome.optionSetJson = plan.optionSetJson;
        outcome.editedAdHoc = plan.editedAdHoc;

        if (display.swapBuffers)
            display.swapBuffers();
        if (display.onLaunchStarted)
            display.onLaunchStarted();

        std::string stderrText;
        std::string stdoutText;
        int returnValue {0};
#if defined(_WIN64) || defined(__ANDROID__) || defined(__IOS__)
        returnValue = -1;
#else
#if defined(DEINIT_ON_LAUNCH)
        {
            DisplayHandoffScope displayGuard {display};
            returnValue =
                Utils::Platform::launchGameUnixCaptured(plan.command, "", stderrText, &stdoutText);
        }
#else
        returnValue =
            Utils::Platform::launchGameUnixCaptured(plan.command, "", stderrText, &stdoutText);
#endif
#endif
        outcome.launched = returnValue != -1;
        outcome.exitCode = returnValue;

        if (returnValue == 78) {
            outcome.configurationError = true;
            Configurator::Error parsed;
            if (Configurator::parseErrorText(stderrText, parsed)) {
                outcome.configError = parsed.message;
            }
            else {
                outcome.configError = Utils::String::trim(stderrText);
                if (outcome.configError.empty())
                    outcome.configError = "the configurator rejected the launch (exit 78)";
            }
            LOG(LogError) << "Configuration error: " << outcome.configError;
        }
        else if (returnValue != 0) {
            LOG(LogWarning) << "Integrated launch failed with exit code " << returnValue;
            if (!stderrText.empty()) {
                LOG(LogWarning) << "Configurator stderr:\n" << stderrText;
            }
            if (!stdoutText.empty()) {
                LOG(LogWarning) << "Configurator stdout:\n" << stdoutText;
            }
            if (plan.adHoc)
                outcome.adHocFailure = true;
        }
        else if (plan.adHoc) {
            std::string persistError;
            if (!persistAdHocDefault(store, plan.system, plan.gameKey, plan.optionSetJson,
                                     plan.sourcePresetUuid, persistError)) {
                LOG(LogError) << "Could not persist the ad-hoc configuration: " << persistError;
                outcome.adHocPersistError = persistError;
            }
            else {
                outcome.adHocStateChanged = true;
            }
        }
        return outcome;
    }
} // namespace LaunchPresets
