//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayModeTests.cpp
//
//  Start-up display environment parsing, snapshot mode tracking and display snapshot parsing.

#include "TestHarness.h"

#include "display/DisplayMode.h"
#include "display/DisplaySnapshotParser.h"

#include "rapidjson/document.h"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace
{
    std::string readFixture(const char* name)
    {
        const std::string path {std::string {ES_CORE_TEST_DATA_DIR} + "/" + name};
        std::ifstream file {path, std::ios::binary};
        if (!file.is_open())
            return "";
        return std::string {std::istreambuf_iterator<char> {file},
                            std::istreambuf_iterator<char> {}};
    }

    std::string replaceOnce(std::string text, const std::string& from, const std::string& to)
    {
        const std::size_t at {text.find(from)};
        if (at != std::string::npos)
            text.replace(at, from.size(), to);
        return text;
    }

    class ScopedDisplayEnvironment
    {
    public:
        ScopedDisplayEnvironment()
        {
            static const char* names[] {
                "NITROPIE_DISPLAY_CARD",  "NITROPIE_DISPLAY_OUTPUT", "NITROPIE_DISPLAY_INDEX",
                "NITROPIE_DISPLAY_WIDTH", "NITROPIE_DISPLAY_HEIGHT", "NITROPIE_DISPLAY_REFRESH_HZ",
                "NITROPIE_DISPLAY_MODE",
            };
            for (const char* name : names) {
                const char* value {std::getenv(name)};
                if (value != nullptr)
                    mSaved.emplace_back(name, value);
                else
                    mSaved.emplace_back(name, std::nullopt);
                unsetenv(name);
            }
        }

        ~ScopedDisplayEnvironment()
        {
            for (const auto& entry : mSaved) {
                if (entry.second.has_value())
                    setenv(entry.first.c_str(), entry.second->c_str(), 1);
                else
                    unsetenv(entry.first.c_str());
            }
        }

        ScopedDisplayEnvironment(const ScopedDisplayEnvironment&) = delete;
        ScopedDisplayEnvironment& operator=(const ScopedDisplayEnvironment&) = delete;

        void set(const std::string& name, const std::string& value)
        {
            setenv(name.c_str(), value.c_str(), 1);
        }

    private:
        std::vector<std::pair<std::string, std::optional<std::string>>> mSaved;
    };

    std::optional<DisplayStartup::Environment> parseEnvironmentMap(
        const std::map<std::string, std::string>& values)
    {
        const auto lookup = [&values](const char* name) -> const char* {
            const auto found {values.find(name)};
            return found == values.end() ? nullptr : found->second.c_str();
        };
        return DisplayStartup::parseEnvironment(lookup);
    }

    std::map<std::string, std::string> validEnvironment()
    {
        return {
            {"NITROPIE_DISPLAY_CARD", "/dev/dri/card0"},
            {"NITROPIE_DISPLAY_OUTPUT", "HDMI-A-1"},
            {"NITROPIE_DISPLAY_INDEX", "1"},
            {"NITROPIE_DISPLAY_WIDTH", "1280"},
            {"NITROPIE_DISPLAY_HEIGHT", "720"},
            {"NITROPIE_DISPLAY_REFRESH_HZ", "50"},
            {"NITROPIE_DISPLAY_MODE", "1280x720@50"},
        };
    }

    DisplaySnapshot snapshotWithDevice(const bool available,
                                       const int index,
                                       const std::string& modeId,
                                       const int width,
                                       const int height,
                                       const int refreshHz)
    {
        DisplaySnapshot snapshot;
        snapshot.available = available;
        if (!modeId.empty()) {
            DisplayMode mode;
            mode.id = modeId;
            mode.width = width;
            mode.height = height;
            mode.refreshHz = refreshHz;
            mode.refreshMilliHz = refreshHz * 1000;
            DisplayDevice device;
            device.output.name = "HDMI-A-1";
            device.output.card = "/dev/dri/card1";
            device.output.index = index;
            device.mode = mode;
            device.validModes.push_back(mode);
            snapshot.device = device;
        }
        return snapshot;
    }

    bool parseSnapshotText(const std::string& text, DisplaySnapshot& snapshot, std::string& error)
    {
        rapidjson::Document document;
        document.Parse(text.c_str(), text.size());
        if (document.HasParseError() || !document.IsObject()) {
            error = "invalid test JSON";
            return false;
        }
        return DisplaySnapshotParser::parse(document, snapshot, error);
    }

    const char* sMinimalSnapshot {
        R"({"outputs":[],"cap":null,"capIgnored":false,"defaultMode":null,)"
        R"("stored":null,"pending":null,"device":null,"problem":null})"};

    std::string snapshotWithMode(const std::string& modeJson)
    {
        return R"({"outputs":[],"cap":null,"capIgnored":false,"defaultMode":null,)"
               R"("stored":null,"pending":null,"device":{"output":{"name":"HDMI-A-1",)"
               R"("card":"/dev/dri/card1","index":0},"mode":)" +
               modeJson + R"(,"validModes":[)" + modeJson + R"(]},"problem":null})";
    }
} // namespace

TEST_CASE(displayStartupEnvironmentParsesCompleteConfiguration)
{
    const std::optional<DisplayStartup::Environment> environment {
        parseEnvironmentMap(validEnvironment())};
    EXPECT(environment.has_value());
    if (!environment.has_value())
        return;
    EXPECT(environment->card == "/dev/dri/card0");
    EXPECT(environment->output == "HDMI-A-1");
    EXPECT(environment->index == 1);
    EXPECT(environment->width == 1280);
    EXPECT(environment->height == 720);
    EXPECT(environment->refreshHz == 50);
    EXPECT(environment->mode == "1280x720@50");
}

TEST_CASE(displayStartupEnvironmentRejectsPartialOrMalformedValues)
{
    for (const char* missing :
         {"NITROPIE_DISPLAY_CARD", "NITROPIE_DISPLAY_OUTPUT", "NITROPIE_DISPLAY_INDEX",
          "NITROPIE_DISPLAY_WIDTH", "NITROPIE_DISPLAY_HEIGHT", "NITROPIE_DISPLAY_REFRESH_HZ",
          "NITROPIE_DISPLAY_MODE"}) {
        std::map<std::string, std::string> values {validEnvironment()};
        values.erase(missing);
        EXPECT(!parseEnvironmentMap(values).has_value());
    }

    const std::vector<std::pair<std::string, std::string>> invalidValues {
        {"NITROPIE_DISPLAY_CARD", ""},
        {"NITROPIE_DISPLAY_OUTPUT", ""},
        {"NITROPIE_DISPLAY_MODE", ""},
        {"NITROPIE_DISPLAY_INDEX", "-1"},
        {"NITROPIE_DISPLAY_INDEX", "abc"},
        {"NITROPIE_DISPLAY_INDEX", "1x"},
        {"NITROPIE_DISPLAY_WIDTH", "0"},
        {"NITROPIE_DISPLAY_WIDTH", "-1280"},
        {"NITROPIE_DISPLAY_WIDTH", "1280px"},
        {"NITROPIE_DISPLAY_WIDTH", ""},
        {"NITROPIE_DISPLAY_WIDTH", "999999999999999999999"},
        {"NITROPIE_DISPLAY_HEIGHT", "0"},
        {"NITROPIE_DISPLAY_REFRESH_HZ", "0"},
        {"NITROPIE_DISPLAY_REFRESH_HZ", "50.0"},
        {"NITROPIE_DISPLAY_MODE", "1280x720@60"},
        {"NITROPIE_DISPLAY_MODE", "1280x720"},
    };
    for (const auto& entry : invalidValues) {
        std::map<std::string, std::string> values {validEnvironment()};
        values[entry.first] = entry.second;
        EXPECT(!parseEnvironmentMap(values).has_value());
    }
}

TEST_CASE(displayStartupEnvironmentReadsTheProcessVariables)
{
    const ScopedDisplayEnvironment environment;
    EXPECT(!DisplayStartup::readEnvironment().has_value());

    setenv("NITROPIE_DISPLAY_CARD", "/dev/dri/card0", 1);
    setenv("NITROPIE_DISPLAY_OUTPUT", "HDMI-A-1", 1);
    setenv("NITROPIE_DISPLAY_INDEX", "0", 1);
    setenv("NITROPIE_DISPLAY_WIDTH", "1920", 1);
    setenv("NITROPIE_DISPLAY_HEIGHT", "1080", 1);
    setenv("NITROPIE_DISPLAY_REFRESH_HZ", "60", 1);
    setenv("NITROPIE_DISPLAY_MODE", "1920x1080@60", 1);

    const std::optional<DisplayStartup::Environment> parsed {DisplayStartup::readEnvironment()};
    EXPECT(parsed.has_value());
    if (parsed.has_value()) {
        EXPECT(parsed->card == "/dev/dri/card0");
        EXPECT(parsed->output == "HDMI-A-1");
        EXPECT(parsed->index == 0);
        EXPECT(parsed->width == 1920);
        EXPECT(parsed->height == 1080);
        EXPECT(parsed->refreshHz == 60);
        EXPECT(parsed->mode == "1920x1080@60");
    }

    unsetenv("NITROPIE_DISPLAY_REFRESH_HZ");
    EXPECT(!DisplayStartup::readEnvironment().has_value());
}

TEST_CASE(displayStartupResolvesEnvironmentAndSnapshotFallback)
{
    const std::map<std::string, std::string> values {validEnvironment()};
    const std::optional<DisplayStartup::Environment> environment {parseEnvironmentMap(values)};
    const std::shared_ptr<const DisplaySnapshot> snapshot {std::make_shared<const DisplaySnapshot>(
        snapshotWithDevice(true, 2, "1920x1080@60", 1920, 1080, 60))};

    const std::optional<DisplayModeRequest> fromEnvironment {
        DisplayStartup::resolve(environment, snapshot)};
    EXPECT(fromEnvironment.has_value());
    if (fromEnvironment.has_value()) {
        EXPECT(fromEnvironment->displayIndex == 1);
        EXPECT(fromEnvironment->width == 1280);
        EXPECT(fromEnvironment->height == 720);
        EXPECT(fromEnvironment->refreshHz == 50);
    }

    const std::optional<DisplayModeRequest> fromSnapshot {
        DisplayStartup::resolve(std::nullopt, snapshot)};
    EXPECT(fromSnapshot.has_value());
    if (fromSnapshot.has_value()) {
        EXPECT(fromSnapshot->displayIndex == 2);
        EXPECT(fromSnapshot->width == 1920);
        EXPECT(fromSnapshot->height == 1080);
        EXPECT(fromSnapshot->refreshHz == 60);
    }

    EXPECT(!DisplayStartup::resolve(std::nullopt, nullptr).has_value());
    EXPECT(!DisplayStartup::resolve(
                std::nullopt, std::make_shared<const DisplaySnapshot>(
                                  snapshotWithDevice(false, 0, "1920x1080@60", 1920, 1080, 60)))
                .has_value());
    EXPECT(!DisplayStartup::resolve(std::nullopt,
                                    std::make_shared<const DisplaySnapshot>(DisplaySnapshot {}))
                .has_value());
}

TEST_CASE(displayStartupIndexFallsBackToZeroWhenOutOfRange)
{
    const DisplayIndexResolution valid {DisplayStartup::resolveIndex(1, 2)};
    EXPECT(valid.index == 1);
    EXPECT(!valid.fallback);

    const DisplayIndexResolution defaultDisplay {DisplayStartup::resolveIndex(0, 1)};
    EXPECT(defaultDisplay.index == 0);
    EXPECT(!defaultDisplay.fallback);

    const DisplayIndexResolution outOfRange {DisplayStartup::resolveIndex(2, 1)};
    EXPECT(outOfRange.index == 0);
    EXPECT(outOfRange.fallback);

    const DisplayIndexResolution negative {DisplayStartup::resolveIndex(-1, 1)};
    EXPECT(negative.index == 0);
    EXPECT(negative.fallback);

    const DisplayIndexResolution noDisplays {DisplayStartup::resolveIndex(0, 0)};
    EXPECT(noDisplays.index == 0);
    EXPECT(noDisplays.fallback);
}

TEST_CASE(displayStartupPrefersEnvironmentAndFallsBackWhenNoBackendIsBuilt)
{
    const ScopedDisplayEnvironment environment;
    setenv("NITROPIE_DISPLAY_CARD", "/dev/dri/card0", 1);
    setenv("NITROPIE_DISPLAY_OUTPUT", "HDMI-A-1", 1);
    setenv("NITROPIE_DISPLAY_INDEX", "0", 1);
    setenv("NITROPIE_DISPLAY_WIDTH", "1920", 1);
    setenv("NITROPIE_DISPLAY_HEIGHT", "1080", 1);
    setenv("NITROPIE_DISPLAY_REFRESH_HZ", "60", 1);
    setenv("NITROPIE_DISPLAY_MODE", "1920x1080@60", 1);

    if (DisplayManager::hasBackend()) {
        const std::optional<DisplayModeRequest> request {DisplayStartup::resolveStartup()};
        EXPECT(request.has_value());
        if (request.has_value()) {
            EXPECT(request->displayIndex == 0);
            EXPECT(request->width == 1920);
            EXPECT(request->height == 1080);
            EXPECT(request->refreshHz == 60);
        }
    }
    else {
        EXPECT(!DisplayStartup::resolveStartup().has_value());
    }
}

TEST_CASE(displayModeTrackerSwitchesAndReverts)
{
    const DisplayModeRequest startup {0, 1920, 1080, 60};
    const DisplayModeRequest pending {0, 1280, 720, 60};
    DisplayModeTracker tracker;

    EXPECT(tracker.update(startup));
    EXPECT(tracker.current().has_value() && *tracker.current() == startup);
    EXPECT(!tracker.update(startup));

    EXPECT(tracker.update(pending));
    EXPECT(tracker.current().has_value() && *tracker.current() == pending);
    EXPECT(!tracker.update(pending));

    EXPECT(tracker.update(startup));
    EXPECT(tracker.current().has_value() && *tracker.current() == startup);

    EXPECT(!tracker.update(std::nullopt));
    EXPECT(!tracker.current().has_value());
    EXPECT(tracker.update(startup));

    tracker.reset(pending);
    EXPECT(!tracker.update(pending));
    EXPECT(tracker.update(DisplayModeRequest {1, 1280, 720, 50}));
}

TEST_CASE(displaySnapshotParserParsesTheGoldenSnapshot)
{
    const std::string text {readFixture("display-snapshot.golden.json")};
    EXPECT(!text.empty());
    DisplaySnapshot snapshot;
    std::string error;
    EXPECT(parseSnapshotText(text, snapshot, error));
    if (!error.empty())
        return;

    EXPECT(snapshot.available);
    EXPECT(snapshot.outputs.size() == 2);
    if (snapshot.outputs.size() == 2) {
        const DisplayOutput& connected {snapshot.outputs[0]};
        EXPECT(connected.name == "HDMI-A-1");
        EXPECT(connected.card == "/dev/dri/card1");
        EXPECT(connected.connected);
        EXPECT(connected.index.has_value() && *connected.index == 0);
        EXPECT(connected.preferred.has_value());
        if (connected.preferred.has_value()) {
            EXPECT(connected.preferred->id == "1920x1080@60");
            EXPECT(connected.preferred->width == 1920);
            EXPECT(connected.preferred->height == 1080);
            EXPECT(connected.preferred->refreshHz == 60);
            EXPECT(connected.preferred->refreshMilliHz == 60000);
            EXPECT(!connected.preferred->interlaced);
        }
        EXPECT(connected.modes.size() == 3);
        if (connected.modes.size() == 3) {
            EXPECT(connected.modes[1].id == "1280x720@60");
            EXPECT(connected.modes[1].refreshHz == 60);
            EXPECT(connected.modes[2].refreshHz == 50);
        }

        const DisplayOutput& disconnected {snapshot.outputs[1]};
        EXPECT(disconnected.name == "HDMI-A-2");
        EXPECT(!disconnected.connected);
        EXPECT(!disconnected.index.has_value());
        EXPECT(!disconnected.preferred.has_value());
        EXPECT(disconnected.modes.empty());
    }
    EXPECT(snapshot.cap.has_value());
    if (snapshot.cap.has_value()) {
        EXPECT(snapshot.cap->width == 1920);
        EXPECT(snapshot.cap->height == 1080);
    }
    EXPECT(!snapshot.capIgnored);
    EXPECT(snapshot.defaultMode.has_value() && *snapshot.defaultMode == "1920x1080@60");
    EXPECT(snapshot.stored.has_value());
    if (snapshot.stored.has_value()) {
        EXPECT(snapshot.stored->output == "HDMI-A-1");
        EXPECT(snapshot.stored->mode == "1920x1080@60");
        EXPECT(snapshot.stored->updatedBy == "profile-admin");
        EXPECT(snapshot.stored->updatedAt == "2026-12-31T18:00:00Z");
    }
    EXPECT(!snapshot.pending.has_value());
    EXPECT(snapshot.device.has_value());
    if (snapshot.device.has_value()) {
        EXPECT(snapshot.device->output.name == "HDMI-A-1");
        EXPECT(snapshot.device->output.card == "/dev/dri/card1");
        EXPECT(snapshot.device->output.index == 0);
        EXPECT(snapshot.device->mode.id == "1920x1080@60");
        EXPECT(snapshot.device->mode.refreshHz == 60);
        EXPECT(snapshot.device->validModes.size() == 3);
    }
    EXPECT(!snapshot.problem.has_value());
}

TEST_CASE(displaySnapshotParserParsesPendingSelection)
{
    std::string text {readFixture("display-snapshot.golden.json")};
    text =
        replaceOnce(text, R"("pending": null)",
                    R"("pending": {"output":"HDMI-A-1","mode":"1280x720@60","remainingMs":7500})");
    DisplaySnapshot snapshot;
    std::string error;
    EXPECT(parseSnapshotText(text, snapshot, error));
    EXPECT(snapshot.pending.has_value());
    if (snapshot.pending.has_value()) {
        EXPECT(snapshot.pending->output == "HDMI-A-1");
        EXPECT(snapshot.pending->mode == "1280x720@60");
        EXPECT(snapshot.pending->remainingMs == 7500);
    }
}

TEST_CASE(displaySnapshotParserParsesUnavailableSnapshot)
{
    const std::string text {R"({"outputs":[],"cap":null,"capIgnored":false,"defaultMode":null,)"
                            R"("stored":null,"pending":null,"device":null,)"
                            R"("problem":"no display output is connected"})"};
    DisplaySnapshot snapshot;
    snapshot.lastError = "old error";
    std::string error;
    EXPECT(parseSnapshotText(text, snapshot, error));
    EXPECT(snapshot.available);
    EXPECT(snapshot.outputs.empty());
    EXPECT(!snapshot.cap.has_value());
    EXPECT(!snapshot.defaultMode.has_value());
    EXPECT(!snapshot.stored.has_value());
    EXPECT(!snapshot.pending.has_value());
    EXPECT(!snapshot.device.has_value());
    EXPECT(snapshot.problem.has_value() && *snapshot.problem == "no display output is connected");
    EXPECT(snapshot.lastError.empty());
}

TEST_CASE(displaySnapshotParserRejectsMalformedSnapshots)
{
    const std::string validMode {R"({"id":"1280x720@60","width":1280,"height":720,"refreshHz":60,)"
                                 R"("refreshMilliHz":60000,"interlaced":false})"};

    const std::vector<std::string> invalidDocuments {
        "[]",
        R"({"cap":null,"capIgnored":false,"defaultMode":null,"stored":null,)"
        R"("pending":null,"device":null,"problem":null})",
        replaceOnce(sMinimalSnapshot, R"("outputs":[])", R"("outputs":{})"),
        replaceOnce(sMinimalSnapshot, R"("outputs":[])", R"("outputs":[1])"),
        replaceOnce(sMinimalSnapshot, R"("outputs":[])", R"("outputs":[{"name":"HDMI-A-1"}])"),
        replaceOnce(sMinimalSnapshot, R"("cap":null)", R"("cap":{"width":0,"height":1080})"),
        replaceOnce(sMinimalSnapshot, R"("cap":null)", R"("cap":{"width":1920})"),
        replaceOnce(sMinimalSnapshot, R"("capIgnored":false)", R"("capIgnored":"false")"),
        replaceOnce(sMinimalSnapshot, R"("defaultMode":null)", R"("defaultMode":60)"),
        replaceOnce(sMinimalSnapshot, R"("stored":null)",
                    R"("stored":{"output":"HDMI-A-1","mode":"1920x1080@60",)"
                    R"("updatedBy":"admin"})"),
        replaceOnce(sMinimalSnapshot, R"("pending":null)",
                    R"("pending":{"output":"HDMI-A-1","mode":"1920x1080@60","remainingMs":"1"})"),
        replaceOnce(sMinimalSnapshot, R"("pending":null)",
                    R"("pending":{"output":"HDMI-A-1","mode":"1920x1080@60","remainingMs":-1})"),
        replaceOnce(sMinimalSnapshot, R"("problem":null)", R"("problem":false)"),
        replaceOnce(sMinimalSnapshot, R"("device":null)",
                    R"("device":{"output":{"name":"HDMI-A-1","card":"/dev/dri/card1",)"
                    R"("index":"0"},"mode":)" +
                        validMode + R"(,"validModes":[]})"),
        replaceOnce(sMinimalSnapshot, R"("device":null)",
                    R"("device":{"output":{"name":"HDMI-A-1","card":"/dev/dri/card1",)"
                    R"("index":-1},"mode":)" +
                        validMode + R"(,"validModes":[]})"),
        snapshotWithMode(R"({"id":"1280x720@60","width":1280,"height":720,"refreshHz":"60",)"
                         R"("refreshMilliHz":60000,"interlaced":false})"),
        snapshotWithMode(R"({"id":"1280x720@60","width":1280,"height":720,"refreshHz":60.5,)"
                         R"("refreshMilliHz":60000,"interlaced":false})"),
        snapshotWithMode(R"({"id":"1280x720@60","width":0,"height":720,"refreshHz":60,)"
                         R"("refreshMilliHz":60000,"interlaced":false})"),
        snapshotWithMode(R"({"id":"","width":1280,"height":720,"refreshHz":60,)"
                         R"("refreshMilliHz":60000,"interlaced":false})"),
        snapshotWithMode(R"({"id":"1280x720@60","width":1280,"height":720,"refreshHz":60,)"
                         R"("refreshMilliHz":60000,"interlaced":"false"})"),
        replaceOnce(sMinimalSnapshot, R"("device":null)",
                    R"("device":{"output":{"name":"HDMI-A-1","card":"/dev/dri/card1","index":0},)"
                    R"("mode":)" +
                        validMode + R"(,"validModes":{}})"),
    };

    for (const std::string& text : invalidDocuments) {
        DisplaySnapshot snapshot;
        std::string error;
        EXPECT(!parseSnapshotText(text, snapshot, error));
        EXPECT(!error.empty());
    }

    DisplaySnapshot snapshot;
    std::string error;
    EXPECT(parseSnapshotText(snapshotWithMode(validMode), snapshot, error));
    EXPECT(error.empty());
    EXPECT(snapshot.device.has_value());
}
