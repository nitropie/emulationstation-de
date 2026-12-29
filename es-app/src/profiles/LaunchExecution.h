//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchExecution.h
//
//  Integrated launch orchestration: resolving the selected or default preset, writing the
//  per-launch option set, building the opaque launcher command, running it with the display
//  hand-off and classifying the launch result. The launch dialog fields are returned as a
//  structured outcome for the view layer to present after the gamelist reload.
//

#ifndef ES_APP_PROFILES_LAUNCH_EXECUTION_H
#define ES_APP_PROFILES_LAUNCH_EXECUTION_H

#include "SystemCommand.h"
#include "profiles/IntegratedLaunch.h"

#include <functional>
#include <string>
#include <vector>

namespace ProfilePresets
{
    class Store;
}

namespace LaunchPresets
{
    struct LaunchSelectionRequest {
        bool adHoc {false};
        bool editedAdHoc {false};
        std::string launcherLabel;
        std::string presetUuid;
        std::string optionSetJson;
    };

    struct EditorLaunchMode {
        bool adHoc {false};
        bool editedAdHoc {false};
    };

    // Maps an option-editor launch to its ad-hoc flags: editing always creates an ad-hoc
    // configuration; an unedited ad-hoc editor keeps its ad-hoc configuration without marking
    // it edited; an unedited regular editor launches its source preset.
    EditorLaunchMode editorLaunchMode(bool adHocSource, bool editedFromOpened);

    struct IntegratedLaunchPlan {
        PerLaunchOptionSetFile optionSetFile;
        std::string system;
        std::string gameKey;
        std::string launcherPrefix;
        std::string launcherLabel;
        std::string sourcePresetUuid;
        std::string optionSetJson;
        std::string command;
        bool adHoc {false};
        bool editedAdHoc {false};
    };

    enum class PrepareIntegratedStatus {
        NotIntegrated,
        Ready,
        Failed
    };

    struct LaunchDisplayCallbacks {
        std::function<void()> swapBuffers;
        std::function<void()> onLaunchStarted;
        std::function<void()> deinitDisplay;
        std::function<void()> initDisplay;
    };

    struct LaunchOutcome {
        bool integrated {false};
        bool launched {false};
        bool configurationError {false};
        std::string configError;
        bool adHocFailure {false};
        bool editedAdHoc {false};
        std::string adHocPersistError;
        bool adHocStateChanged {false};
        int exitCode {0};
        std::string system;
        std::string gameKey;
        std::string sourcePresetUuid;
        std::string launcherLabel;
        std::string optionSetJson;
    };

    // Resolves one directory-as-ROM shortcut for a game path.
    std::string resolveDirectoryRomPath(const std::string& path, bool isGame);

    // Resolves an explicit launch selection or the default preset for an integrated system,
    // writes the per-launch option set and builds the launcher command. Returns NotIntegrated
    // only when there is no explicit selection and the system has no integrated command.
    PrepareIntegratedStatus prepareIntegratedLaunch(const std::string& system,
                                                    const std::string& gameKey,
                                                    const std::string& gamePath,
                                                    const bool isGame,
                                                    const std::vector<LaunchCommand>& commands,
                                                    const LaunchSelectionRequest* selection,
                                                    const ProfilePresets::Store* store,
                                                    IntegratedLaunchPlan& plan,
                                                    std::string& error);

    // Executes a prepared integrated launch through the display hand-off and processes its
    // result: exit 78 is a configuration error, non-78 failures log stderr/stdout, and a
    // successful ad-hoc launch persists the ad-hoc default.
    LaunchOutcome executePreparedIntegratedLaunch(const IntegratedLaunchPlan& plan,
                                                  ProfilePresets::Store* store,
                                                  const LaunchDisplayCallbacks& display);
} // namespace LaunchPresets

#endif // ES_APP_PROFILES_LAUNCH_EXECUTION_H
