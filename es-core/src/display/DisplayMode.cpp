//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayMode.cpp
//
//  Start-up display mode parsing and pure display mode tracking.
//

#include "display/DisplayMode.h"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
    constexpr const char* sCardVar {"NITROPIE_DISPLAY_CARD"};
    constexpr const char* sOutputVar {"NITROPIE_DISPLAY_OUTPUT"};
    constexpr const char* sIndexVar {"NITROPIE_DISPLAY_INDEX"};
    constexpr const char* sWidthVar {"NITROPIE_DISPLAY_WIDTH"};
    constexpr const char* sHeightVar {"NITROPIE_DISPLAY_HEIGHT"};
    constexpr const char* sRefreshVar {"NITROPIE_DISPLAY_REFRESH_HZ"};
    constexpr const char* sModeVar {"NITROPIE_DISPLAY_MODE"};

    bool parseInteger(const char* text, const int minimum, int& value)
    {
        if (text == nullptr || text[0] == '\0')
            return false;
        for (const char* digit {text}; *digit != '\0'; ++digit) {
            if (*digit < '0' || *digit > '9')
                return false;
        }
        errno = 0;
        char* end {nullptr};
        const long parsed {std::strtol(text, &end, 10)};
        if (errno != 0 || end == text || *end != '\0' || parsed < minimum || parsed > INT_MAX)
            return false;
        value = static_cast<int>(parsed);
        return true;
    }

    const char* envLookup(const char* name) { return std::getenv(name); }
} // namespace

bool DisplayModeRequest::operator==(const DisplayModeRequest& other) const
{
    return displayIndex == other.displayIndex && width == other.width && height == other.height &&
           refreshHz == other.refreshHz;
}

bool DisplayModeRequest::operator!=(const DisplayModeRequest& other) const
{
    return !(*this == other);
}

namespace DisplayStartup
{
    std::optional<Environment> parseEnvironment(const EnvironmentLookup& lookup)
    {
        const char* card {lookup(sCardVar)};
        const char* output {lookup(sOutputVar)};
        const char* indexText {lookup(sIndexVar)};
        const char* widthText {lookup(sWidthVar)};
        const char* heightText {lookup(sHeightVar)};
        const char* refreshText {lookup(sRefreshVar)};
        const char* mode {lookup(sModeVar)};
        if (card == nullptr || output == nullptr || indexText == nullptr || widthText == nullptr ||
            heightText == nullptr || refreshText == nullptr || mode == nullptr)
            return std::nullopt;
        if (card[0] == '\0' || output[0] == '\0' || mode[0] == '\0')
            return std::nullopt;

        Environment environment;
        environment.card = card;
        environment.output = output;
        environment.mode = mode;
        if (!parseInteger(indexText, 0, environment.index) ||
            !parseInteger(widthText, 1, environment.width) ||
            !parseInteger(heightText, 1, environment.height) ||
            !parseInteger(refreshText, 1, environment.refreshHz))
            return std::nullopt;

        const std::string expectedMode {std::to_string(environment.width) + "x" +
                                        std::to_string(environment.height) + "@" +
                                        std::to_string(environment.refreshHz)};
        if (environment.mode != expectedMode)
            return std::nullopt;
        return environment;
    }

    std::optional<Environment> readEnvironment() { return parseEnvironment(envLookup); }

    std::optional<DisplayModeRequest> snapshotRequest(const DisplaySnapshot& snapshot)
    {
        if (!snapshot.available || !snapshot.device.has_value())
            return std::nullopt;
        const DisplayDevice& device {*snapshot.device};
        DisplayModeRequest request;
        request.displayIndex = device.output.index;
        request.width = device.mode.width;
        request.height = device.mode.height;
        request.refreshHz = device.mode.refreshHz;
        if (request.displayIndex < 0 || request.width <= 0 || request.height <= 0 ||
            request.refreshHz <= 0)
            return std::nullopt;
        return request;
    }

    std::optional<DisplayModeRequest> resolve(
        const std::optional<Environment>& environment,
        const std::shared_ptr<const DisplaySnapshot>& snapshot)
    {
        if (environment.has_value()) {
            DisplayModeRequest request;
            request.displayIndex = environment->index;
            request.width = environment->width;
            request.height = environment->height;
            request.refreshHz = environment->refreshHz;
            return request;
        }
        if (snapshot != nullptr)
            return snapshotRequest(*snapshot);
        return std::nullopt;
    }

    std::optional<DisplayModeRequest> resolveStartup()
    {
        if (!DisplayManager::hasBackend())
            return std::nullopt;
        const std::optional<Environment> environment {readEnvironment()};
        if (environment.has_value())
            return resolve(environment, nullptr);
        return resolve(std::nullopt, DisplayManager::getInstance().getSnapshot());
    }

    DisplayIndexResolution resolveIndex(const int requested, const int availableDisplays)
    {
        if (availableDisplays <= 0 || requested < 0 || requested >= availableDisplays)
            return {0, true};
        return {requested, false};
    }
} // namespace DisplayStartup

bool DisplayModeTracker::update(const std::optional<DisplayModeRequest>& target)
{
    if (!target.has_value()) {
        mCurrent.reset();
        return false;
    }
    if (mCurrent.has_value() && *mCurrent == *target)
        return false;
    mCurrent = target;
    return true;
}

void DisplayModeTracker::reset(const std::optional<DisplayModeRequest>& current)
{
    mCurrent = current;
}
