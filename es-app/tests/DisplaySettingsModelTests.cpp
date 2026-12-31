//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplaySettingsModelTests.cpp
//
//  Pure tests for the graphics settings menu model and the timed display confirmation state
//  machine: labels, cap-filtered per-output modes, selection rules, RBAC, keep/revert/back,
//  timeout and server-side expiry.
//

#include "TestHarness.h"

#include "display/DisplayManager.h"
#include "profiles/DisplaySettingsModel.h"
#include "profiles/ProfileRbac.h"

#include <cstdint>
#include <string>
#include <vector>

namespace
{
    DisplayMode makeMode(const std::string& id,
                         const int width,
                         const int height,
                         const int refreshHz)
    {
        DisplayMode mode;
        mode.id = id;
        mode.width = width;
        mode.height = height;
        mode.refreshHz = refreshHz;
        mode.refreshMilliHz = refreshHz * 1000;
        return mode;
    }

    DisplayOutput makeOutput(const std::string& name,
                             const bool connected,
                             const std::optional<int> index,
                             const std::vector<DisplayMode>& modes,
                             const std::string& preferredId = "")
    {
        DisplayOutput output;
        output.name = name;
        output.card = "/dev/dri/card1";
        output.connected = connected;
        output.index = index;
        output.modes = modes;
        if (!preferredId.empty()) {
            for (const DisplayMode& mode : modes) {
                if (mode.id == preferredId) {
                    output.preferred = mode;
                    break;
                }
            }
        }
        return output;
    }

    DisplaySnapshot readySnapshot()
    {
        DisplaySnapshot snapshot;
        snapshot.available = true;
        snapshot.cap = DisplayCap {1920, 1080};
        snapshot.outputs = {
            makeOutput(
                "HDMI-A-1", true, 0,
                {makeMode("1280x720@50", 1280, 720, 50), makeMode("1920x1080@60", 1920, 1080, 60)},
                "1920x1080@60"),
        };
        DisplayDevice device;
        device.output = DisplayOutputRef {"HDMI-A-1", "/dev/dri/card1", 0};
        device.mode = makeMode("1920x1080@60", 1920, 1080, 60);
        device.validModes = snapshot.outputs[0].modes;
        snapshot.device = device;
        return snapshot;
    }

} // namespace

TEST_CASE(displaySettingsModeLabelFormatsSizeAndRefresh)
{
    EXPECT(DisplaySettings::modeLabel(makeMode("1920x1080@60", 1920, 1080, 60)) ==
           "1920 x 1080 @ 60 Hz");
    EXPECT(DisplaySettings::modeLabel(makeMode("1280x720@50", 1280, 720, 50)) ==
           "1280 x 720 @ 50 Hz");
}

TEST_CASE(displaySettingsOutputsFilterConnectedAndCapPerOutput)
{
    DisplaySnapshot snapshot;
    snapshot.available = true;
    snapshot.cap = DisplayCap {1920, 1080};
    snapshot.outputs = {
        makeOutput("HDMI-A-1", true, 0,
                   {makeMode("1920x1080@60", 1920, 1080, 60),
                    makeMode("1280x720@50", 1280, 720, 50),
                    makeMode("2560x1440@60", 2560, 1440, 60)},
                   "1920x1080@60"),
        makeOutput("HDMI-A-2", false, std::nullopt, {makeMode("1280x720@50", 1280, 720, 50)}),
        makeOutput("HDMI-A-3", true, 1, {makeMode("2560x1440@60", 2560, 1440, 60)}, "2560x1440@60"),
        makeOutput("HDMI-A-4", true, 2, {makeMode("2560x1440@60", 2560, 1440, 60)}, "1920x1080@60"),
        makeOutput("HDMI-A-5", true, std::nullopt, {makeMode("1280x720@50", 1280, 720, 50)}),
        makeOutput("HDMI-A-6", true, 3, {}),
    };

    const std::vector<DisplaySettings::OutputOption> options {DisplaySettings::outputs(snapshot)};
    EXPECT(options.size() == 3);
    if (options.size() != 3)
        return;

    EXPECT(options[0].name == "HDMI-A-1");
    EXPECT(options[0].modes.size() == 2);
    if (options[0].modes.size() == 2) {
        EXPECT(options[0].modes[0].id == "1920x1080@60");
        EXPECT(options[0].modes[0].label == "1920 x 1080 @ 60 Hz");
        EXPECT(options[0].modes[1].id == "1280x720@50");
        EXPECT(options[0].modes[1].label == "1280 x 720 @ 50 Hz");
    }
    EXPECT(options[0].preferredMode == "1920x1080@60");

    // No mode on this output fits the cap, so the cap is ignored for it.
    EXPECT(options[1].name == "HDMI-A-3");
    EXPECT(options[1].modes.size() == 1);
    if (options[1].modes.size() == 1)
        EXPECT(options[1].modes[0].id == "2560x1440@60");
    EXPECT(options[1].preferredMode == "2560x1440@60");

    // A preferred mode that is not offered on the output is not selected.
    EXPECT(options[2].name == "HDMI-A-4");
    EXPECT(options[2].preferredMode.empty());

    snapshot.cap.reset();
    const std::vector<DisplaySettings::OutputOption> uncapped {DisplaySettings::outputs(snapshot)};
    EXPECT(uncapped.size() == 3);
    if (!uncapped.empty())
        EXPECT(uncapped[0].modes.size() == 3);
}

TEST_CASE(displaySettingsSelectionUsesPreferredAndKeepsModeAcrossOutputs)
{
    DisplaySnapshot snapshot {readySnapshot()};
    snapshot.outputs.push_back(
        makeOutput("HDMI-A-2", true, 1,
                   {makeMode("1280x720@50", 1280, 720, 50), makeMode("1024x768@60", 1024, 768, 60)},
                   "1280x720@50"));
    snapshot.outputs.push_back(
        makeOutput("HDMI-A-3", true, 2, {makeMode("1024x768@60", 1024, 768, 60)}));

    const std::vector<DisplaySettings::OutputOption> options {DisplaySettings::outputs(snapshot)};
    EXPECT(options.size() == 3);
    if (options.size() != 3)
        return;

    EXPECT(DisplaySettings::selectedMode(options[0], "") == "1920x1080@60");
    EXPECT(DisplaySettings::selectedMode(options[0], "1280x720@50") == "1280x720@50");
    EXPECT(DisplaySettings::selectedMode(options[1], "1920x1080@60") == "1280x720@50");
    EXPECT(DisplaySettings::selectedMode(options[2], "1280x720@50") == "1024x768@60");

    const DisplaySettings::Selection initial {DisplaySettings::initialSelection(snapshot, options)};
    EXPECT(initial.output == "HDMI-A-1");
    EXPECT(initial.mode == "1920x1080@60");

    snapshot.device->output.name = "HDMI-A-2";
    snapshot.device->mode = makeMode("1024x768@60", 1024, 768, 60);
    const DisplaySettings::Selection changed {DisplaySettings::initialSelection(snapshot, options)};
    EXPECT(changed.output == "HDMI-A-2");
    EXPECT(changed.mode == "1024x768@60");

    snapshot.device->output.name = "MISSING";
    const DisplaySettings::Selection fallback {
        DisplaySettings::initialSelection(snapshot, options)};
    EXPECT(fallback.output == "HDMI-A-1");
    EXPECT(fallback.mode == "1920x1080@60");

    EXPECT(!DisplaySettings::initialSelection(snapshot, {}).output.size());
}

TEST_CASE(displaySettingsCanApplyAndSummarizeRespectRbacAndSnapshotState)
{
    const ProfileRbac::State admin {ProfileRbac::Role::Admin, false};
    const ProfileRbac::State user {ProfileRbac::Role::User, false};
    const ProfileRbac::State guest {ProfileRbac::Role::Guest, false};
    const ProfileRbac::State kioskAdmin {ProfileRbac::Role::Admin, true};
    const DisplaySnapshot snapshot {readySnapshot()};

    EXPECT(DisplaySettings::canEdit(admin));
    EXPECT(!DisplaySettings::canEdit(user));
    EXPECT(!DisplaySettings::canEdit(guest));
    EXPECT(!DisplaySettings::canEdit(kioskAdmin));

    EXPECT(DisplaySettings::canApply(admin, snapshot, "HDMI-A-1", "1280x720@50"));
    EXPECT(!DisplaySettings::canApply(user, snapshot, "HDMI-A-1", "1280x720@50"));
    EXPECT(!DisplaySettings::canApply(guest, snapshot, "HDMI-A-1", "1280x720@50"));
    EXPECT(!DisplaySettings::canApply(kioskAdmin, snapshot, "HDMI-A-1", "1280x720@50"));
    EXPECT(!DisplaySettings::canApply(admin, snapshot, "HDMI-A-1", "2560x1440@60"));
    EXPECT(!DisplaySettings::canApply(admin, snapshot, "HDMI-A-2", "1280x720@50"));

    DisplaySnapshot pending {snapshot};
    pending.pending = DisplayPendingChange {"HDMI-A-1", "1280x720@50", 7500};
    EXPECT(!DisplaySettings::canApply(admin, pending, "HDMI-A-1", "1280x720@50"));

    DisplaySnapshot refused {snapshot};
    refused.problem = "no display output is connected";
    EXPECT(!DisplaySettings::canApply(admin, refused, "HDMI-A-1", "1280x720@50"));

    const DisplaySettings::MenuSummary readySummary {
        DisplaySettings::summarize(snapshot, admin, "HDMI-A-1", "1920x1080@60")};
    EXPECT(readySummary.availability == DisplaySettings::Availability::ready);
    EXPECT(readySummary.editable);
    EXPECT(readySummary.canApply);

    const DisplaySettings::MenuSummary userSummary {
        DisplaySettings::summarize(snapshot, user, "HDMI-A-1", "1920x1080@60")};
    EXPECT(userSummary.availability == DisplaySettings::Availability::ready);
    EXPECT(!userSummary.editable);
    EXPECT(!userSummary.canApply);

    const DisplaySettings::MenuSummary problemSummary {
        DisplaySettings::summarize(refused, admin, "HDMI-A-1", "1920x1080@60")};
    EXPECT(problemSummary.availability == DisplaySettings::Availability::problem);
    EXPECT(problemSummary.problem == "no display output is connected");
    EXPECT(!problemSummary.editable);
    EXPECT(!problemSummary.canApply);

    DisplaySnapshot unavailable {snapshot};
    unavailable.available = false;
    const DisplaySettings::MenuSummary unavailableSummary {
        DisplaySettings::summarize(unavailable, admin, "HDMI-A-1", "1920x1080@60")};
    EXPECT(unavailableSummary.availability == DisplaySettings::Availability::unavailable);
    EXPECT(!unavailableSummary.editable);

    DisplaySnapshot noOutputs {snapshot};
    noOutputs.outputs.clear();
    noOutputs.device.reset();
    const DisplaySettings::MenuSummary emptySummary {
        DisplaySettings::summarize(noOutputs, admin, "HDMI-A-1", "1920x1080@60")};
    EXPECT(emptySummary.availability == DisplaySettings::Availability::noOutputs);
    EXPECT(!emptySummary.editable);
}

TEST_CASE(displayConfirmationKeepAndRevertTransitions)
{
    using Event = DisplayModeConfirmation::Event;
    DisplayModeConfirmation model;
    EXPECT(!model.active());
    EXPECT(model.remainingSeconds() == 0);

    model.begin(false, 0);
    EXPECT(model.active());
    EXPECT(model.remainingMs() == 10000);
    EXPECT(model.remainingSeconds() == 10);
    EXPECT(model.observe(false, 0) == Event::none);
    EXPECT(model.observe(true, 0) == Event::none);
    EXPECT(model.keep() == Event::keep);
    EXPECT(!model.active());
    EXPECT(model.keep() == Event::none);
    EXPECT(model.revert() == Event::none);
    EXPECT(model.back() == Event::none);
    EXPECT(model.tick(1000) == Event::none);
    EXPECT(model.observe(false, 0) == Event::none);

    model.begin(true, 4);
    EXPECT(model.active());
    EXPECT(model.revert() == Event::revert);
    EXPECT(!model.active());
    EXPECT(model.revert() == Event::none);
    EXPECT(model.keep() == Event::none);
    EXPECT(model.back() == Event::none);
}

TEST_CASE(displayConfirmationBackDismissalRevertsUnlessServerAlreadyClosed)
{
    using Event = DisplayModeConfirmation::Event;
    DisplayModeConfirmation model;
    model.begin(false, 0);
    EXPECT(model.observe(true, 0) == Event::none);
    EXPECT(model.back() == Event::revert);
    EXPECT(!model.active());
    EXPECT(model.back() == Event::none);

    model.begin(false, 0);
    EXPECT(model.back() == Event::revert);
    EXPECT(!model.active());

    model.begin(false, 0);
    EXPECT(model.observe(true, 0) == Event::none);
    EXPECT(model.observe(false, 0) == Event::serverClosed);
    EXPECT(!model.active());
    EXPECT(model.back() == Event::none);
    EXPECT(model.revert() == Event::none);
    EXPECT(model.tick(1000) == Event::none);
}

TEST_CASE(displayConfirmationTimeoutRevertsAfterTenSeconds)
{
    using Event = DisplayModeConfirmation::Event;
    DisplayModeConfirmation model;
    model.begin(false, 7);
    EXPECT(model.active());
    EXPECT(model.remainingSeconds() == 10);

    EXPECT(model.tick(-250) == Event::none);
    EXPECT(model.remainingMs() == 10000);

    EXPECT(model.tick(4000) == Event::none);
    EXPECT(model.remainingMs() == 6000);
    EXPECT(model.remainingSeconds() == 6);

    EXPECT(model.tick(4000) == Event::none);
    EXPECT(model.remainingMs() == 2000);
    EXPECT(model.remainingSeconds() == 2);

    EXPECT(model.tick(1999) == Event::none);
    EXPECT(model.remainingMs() == 1);
    EXPECT(model.remainingSeconds() == 1);
    EXPECT(model.active());

    EXPECT(model.tick(1) == Event::timeout);
    EXPECT(!model.active());
    EXPECT(model.remainingMs() == 0);
    EXPECT(model.remainingSeconds() == 0);
    EXPECT(model.tick(100) == Event::none);
    EXPECT(model.revert() == Event::none);
    EXPECT(model.back() == Event::none);
    EXPECT(model.keep() == Event::none);
}

TEST_CASE(displayConfirmationApplyFailureClosesWithoutRevert)
{
    using Event = DisplayModeConfirmation::Event;
    DisplayModeConfirmation model;
    model.begin(false, 10);
    EXPECT(model.observe(false, 10) == Event::none);
    EXPECT(model.active());
    EXPECT(model.observe(false, 11) == Event::applyFailed);
    EXPECT(!model.active());
    EXPECT(model.tick(1000) == Event::none);
    EXPECT(model.back() == Event::none);
    EXPECT(model.revert() == Event::none);
    EXPECT(model.keep() == Event::none);
}

TEST_CASE(displayConfirmationServerExpiryClosesWithoutDuplicateRevert)
{
    using Event = DisplayModeConfirmation::Event;
    DisplayModeConfirmation model;
    model.begin(true, 0);
    EXPECT(model.active());
    EXPECT(model.observe(true, 0) == Event::none);
    EXPECT(model.observe(false, 0) == Event::serverClosed);
    EXPECT(!model.active());
    EXPECT(model.revert() == Event::none);
    EXPECT(model.back() == Event::none);
    EXPECT(model.tick(10000) == Event::none);
}
