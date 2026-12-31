//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplaySettingsModel.h
//
//  Pure state for the graphics settings menu and its timed mode-confirmation dialog: display
//  option filtering, labels, selection rules, RBAC editability and the 10-second confirmation
//  state machine.
//

#ifndef ES_APP_PROFILES_DISPLAY_SETTINGS_MODEL_H
#define ES_APP_PROFILES_DISPLAY_SETTINGS_MODEL_H

#include "display/DisplayManager.h"
#include "profiles/ProfileRbac.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace DisplaySettings
{
    struct ModeOption {
        std::string id;
        std::string label;
        int width {0};
        int height {0};
        int refreshHz {0};
    };

    struct OutputOption {
        std::string name;
        std::vector<ModeOption> modes;
        std::string preferredMode;
    };

    struct Selection {
        std::string output;
        std::string mode;
    };

    enum class Availability {
        ready,
        unavailable,
        problem,
        noOutputs,
    };

    struct MenuSummary {
        Availability availability {Availability::unavailable};
        bool editable {false};
        bool canApply {false};
        std::string problem;
    };

    bool canEdit(const ProfileRbac::State& state);
    std::string modeLabel(const DisplayMode& mode);
    std::vector<OutputOption> outputs(const DisplaySnapshot& snapshot);
    const OutputOption* findOutput(const std::vector<OutputOption>& options,
                                   const std::string& name);
    std::string selectedMode(const OutputOption& output, const std::string& currentMode);
    Selection initialSelection(const DisplaySnapshot& snapshot,
                               const std::vector<OutputOption>& options);
    bool canApply(const ProfileRbac::State& state,
                  const DisplaySnapshot& snapshot,
                  const std::string& output,
                  const std::string& mode);
    MenuSummary summarize(const DisplaySnapshot& snapshot,
                          const ProfileRbac::State& state,
                          const std::string& output,
                          const std::string& mode);
} // namespace DisplaySettings

class DisplayModeConfirmation
{
public:
    enum class Event {
        none,
        keep,
        revert,
        timeout,
        serverClosed,
        applyFailed,
    };

    static constexpr int sDefaultTimeoutMs {10000};

    explicit DisplayModeConfirmation(int timeoutMs = sDefaultTimeoutMs);

    void begin(bool pendingActive, std::uint64_t errorSequence);
    bool active() const { return mActive; }
    int remainingMs() const { return mRemainingMs; }
    int remainingSeconds() const;

    Event observe(bool pendingActive, std::uint64_t errorSequence);
    Event tick(int deltaTime);
    Event keep();
    Event revert();
    Event back();

private:
    int mTimeoutMs;
    int mRemainingMs {0};
    bool mActive {false};
    bool mPendingSeen {false};
    bool mPendingActive {false};
    std::uint64_t mStartErrorSequence {0};
};

#endif // ES_APP_PROFILES_DISPLAY_SETTINGS_MODEL_H
