//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayMode.h
//
//  Start-up display mode parsing from the runner environment, conversion from a display snapshot
//  to a renderer request, and the pure change tracker used to switch and revert the renderer mode.
//

#ifndef ES_CORE_DISPLAY_MODE_H
#define ES_CORE_DISPLAY_MODE_H

#include "display/DisplayManager.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

struct DisplayModeRequest {
    int displayIndex {0};
    int width {0};
    int height {0};
    int refreshHz {0};

    bool operator==(const DisplayModeRequest& other) const;
    bool operator!=(const DisplayModeRequest& other) const;
};

struct DisplayIndexResolution {
    int index {0};
    bool fallback {false};
};

namespace DisplayStartup
{
    struct Environment {
        std::string card;
        std::string output;
        int index {0};
        int width {0};
        int height {0};
        int refreshHz {0};
        std::string mode;
    };

    using EnvironmentLookup = std::function<const char*(const char* name)>;

    // Parses the seven NITROPIE_DISPLAY_* variables. All seven must be present, well-formed and
    // consistent; a partial or malformed environment is rejected as a whole.
    std::optional<Environment> parseEnvironment(const EnvironmentLookup& lookup);
    std::optional<Environment> readEnvironment();

    std::optional<DisplayModeRequest> snapshotRequest(const DisplaySnapshot& snapshot);
    std::optional<DisplayModeRequest> resolve(
        const std::optional<Environment>& environment,
        const std::shared_ptr<const DisplaySnapshot>& snapshot);
    std::optional<DisplayModeRequest> resolveStartup();

    // Maps a requested 0-based display index to an existing SDL display, falling back to 0.
    DisplayIndexResolution resolveIndex(int requested, int availableDisplays);
} // namespace DisplayStartup

class DisplayModeTracker
{
public:
    // True when target has a value and differs from the last accepted target.
    bool update(const std::optional<DisplayModeRequest>& target);
    void reset(const std::optional<DisplayModeRequest>& current);
    const std::optional<DisplayModeRequest>& current() const { return mCurrent; }

private:
    std::optional<DisplayModeRequest> mCurrent;
};

#endif // ES_CORE_DISPLAY_MODE_H
