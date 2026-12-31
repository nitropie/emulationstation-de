//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplaySettingsModel.cpp
//
//  Pure state for the graphics settings menu and its timed mode-confirmation dialog.
//

#include "profiles/DisplaySettingsModel.h"

#include <algorithm>

namespace
{
    bool modeWithinCap(const DisplayMode& mode, const DisplaySnapshot& snapshot)
    {
        if (!snapshot.cap.has_value())
            return true;
        return mode.width <= snapshot.cap->width && mode.height <= snapshot.cap->height;
    }

    std::vector<DisplaySettings::ModeOption> modesFor(const DisplaySnapshot& snapshot,
                                                      const DisplayOutput& output)
    {
        std::vector<const DisplayMode*> within;
        for (const DisplayMode& mode : output.modes) {
            if (modeWithinCap(mode, snapshot))
                within.push_back(&mode);
        }
        // The cap is ignored for an output when no mode of it fits, matching the daemon policy.
        const bool useAll {within.empty() && !output.modes.empty()};
        std::vector<DisplaySettings::ModeOption> modes;
        if (useAll) {
            modes.reserve(output.modes.size());
            for (const DisplayMode& mode : output.modes) {
                modes.push_back({mode.id, DisplaySettings::modeLabel(mode), mode.width, mode.height,
                                 mode.refreshHz});
            }
            return modes;
        }
        modes.reserve(within.size());
        for (const DisplayMode* mode : within) {
            modes.push_back({mode->id, DisplaySettings::modeLabel(*mode), mode->width, mode->height,
                             mode->refreshHz});
        }
        return modes;
    }

    bool modeOffered(const std::vector<DisplaySettings::ModeOption>& modes,
                     const std::string& modeId)
    {
        if (modeId.empty())
            return false;
        return std::any_of(
            modes.cbegin(), modes.cend(),
            [&modeId](const DisplaySettings::ModeOption& mode) { return mode.id == modeId; });
    }
} // namespace

namespace DisplaySettings
{
    bool canEdit(const ProfileRbac::State& state)
    {
        return ProfileRbac::canManageGlobalPrivileged(state);
    }

    std::string modeLabel(const DisplayMode& mode)
    {
        return std::to_string(mode.width) + " x " + std::to_string(mode.height) + " @ " +
               std::to_string(mode.refreshHz) + " Hz";
    }

    std::vector<OutputOption> outputs(const DisplaySnapshot& snapshot)
    {
        std::vector<OutputOption> result;
        if (!snapshot.available)
            return result;
        for (const DisplayOutput& output : snapshot.outputs) {
            if (!output.connected || !output.index.has_value())
                continue;
            std::vector<ModeOption> modes {modesFor(snapshot, output)};
            if (modes.empty())
                continue;
            OutputOption option;
            option.name = output.name;
            option.modes = std::move(modes);
            if (output.preferred.has_value() && modeOffered(option.modes, output.preferred->id))
                option.preferredMode = output.preferred->id;
            result.push_back(std::move(option));
        }
        return result;
    }

    const OutputOption* findOutput(const std::vector<OutputOption>& options,
                                   const std::string& name)
    {
        const auto found {
            std::find_if(options.cbegin(), options.cend(),
                         [&name](const OutputOption& option) { return option.name == name; })};
        return found == options.cend() ? nullptr : &*found;
    }

    std::string selectedMode(const OutputOption& output, const std::string& currentMode)
    {
        if (modeOffered(output.modes, currentMode))
            return currentMode;
        if (modeOffered(output.modes, output.preferredMode))
            return output.preferredMode;
        if (!output.modes.empty())
            return output.modes.front().id;
        return std::string {};
    }

    Selection initialSelection(const DisplaySnapshot& snapshot,
                               const std::vector<OutputOption>& options)
    {
        if (options.empty())
            return {};
        const OutputOption* option {nullptr};
        std::string preferred;
        if (snapshot.device.has_value()) {
            option = findOutput(options, snapshot.device->output.name);
            preferred = snapshot.device->mode.id;
        }
        if (option == nullptr)
            option = &options.front();
        return {option->name, selectedMode(*option, preferred)};
    }

    bool canApply(const ProfileRbac::State& state,
                  const DisplaySnapshot& snapshot,
                  const std::string& output,
                  const std::string& mode)
    {
        if (!canEdit(state) || !snapshot.available ||
            (snapshot.problem.has_value() && !snapshot.problem->empty()) ||
            snapshot.pending.has_value())
            return false;
        const std::vector<OutputOption> options {outputs(snapshot)};
        const OutputOption* option {findOutput(options, output)};
        if (option == nullptr)
            return false;
        return modeOffered(option->modes, mode);
    }

    MenuSummary summarize(const DisplaySnapshot& snapshot,
                          const ProfileRbac::State& state,
                          const std::string& output,
                          const std::string& mode)
    {
        MenuSummary summary;
        if (!snapshot.available) {
            summary.availability = Availability::unavailable;
            return summary;
        }
        if (snapshot.problem.has_value() && !snapshot.problem->empty()) {
            summary.availability = Availability::problem;
            summary.problem = *snapshot.problem;
            return summary;
        }
        if (outputs(snapshot).empty()) {
            summary.availability = Availability::noOutputs;
            return summary;
        }
        summary.availability = Availability::ready;
        summary.editable = canEdit(state);
        summary.canApply = canApply(state, snapshot, output, mode);
        return summary;
    }
} // namespace DisplaySettings

DisplayModeConfirmation::DisplayModeConfirmation(const int timeoutMs)
    : mTimeoutMs {timeoutMs > 0 ? timeoutMs : sDefaultTimeoutMs}
{
}

void DisplayModeConfirmation::begin(const bool pendingActive, const std::uint64_t errorSequence)
{
    mActive = true;
    mRemainingMs = mTimeoutMs;
    mPendingSeen = pendingActive;
    mPendingActive = pendingActive;
    mStartErrorSequence = errorSequence;
}

int DisplayModeConfirmation::remainingSeconds() const
{
    if (!mActive)
        return 0;
    return (mRemainingMs + 999) / 1000;
}

DisplayModeConfirmation::Event DisplayModeConfirmation::observe(const bool pendingActive,
                                                                const std::uint64_t errorSequence)
{
    if (!mActive)
        return Event::none;
    if (pendingActive) {
        mPendingSeen = true;
        mPendingActive = true;
        return Event::none;
    }
    mPendingActive = false;
    if (mPendingSeen) {
        mActive = false;
        return Event::serverClosed;
    }
    if (errorSequence != mStartErrorSequence) {
        mActive = false;
        return Event::applyFailed;
    }
    return Event::none;
}

DisplayModeConfirmation::Event DisplayModeConfirmation::tick(const int deltaTime)
{
    if (!mActive || deltaTime <= 0)
        return Event::none;
    if (deltaTime >= mRemainingMs) {
        mRemainingMs = 0;
        mActive = false;
        return Event::timeout;
    }
    mRemainingMs -= deltaTime;
    return Event::none;
}

DisplayModeConfirmation::Event DisplayModeConfirmation::keep()
{
    if (!mActive)
        return Event::none;
    mActive = false;
    return Event::keep;
}

DisplayModeConfirmation::Event DisplayModeConfirmation::revert()
{
    if (!mActive)
        return Event::none;
    mActive = false;
    return Event::revert;
}

DisplayModeConfirmation::Event DisplayModeConfirmation::back()
{
    if (!mActive)
        return Event::none;
    mActive = false;
    if (mPendingSeen && !mPendingActive)
        return Event::serverClosed;
    return Event::revert;
}
