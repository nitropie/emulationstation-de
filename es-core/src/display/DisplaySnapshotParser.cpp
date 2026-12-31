//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplaySnapshotParser.cpp
//
//  Parses the display-status JSON document of the display snapshot stream.
//

#include "display/DisplaySnapshotParser.h"

#include "profiles/DaemonRpcWire.h"

#include <climits>
#include <cstdint>
#include <string>

namespace
{
    constexpr const char* sSubject {"the display snapshot"};

    bool getString(const rapidjson::Value& object,
                   const char* name,
                   std::string& value,
                   std::string& error)
    {
        return DaemonRpcWire::getString(object, name, value, sSubject, error);
    }

    bool getBool(const rapidjson::Value& object, const char* name, bool& value, std::string& error)
    {
        return DaemonRpcWire::getBool(object, name, value, sSubject, error);
    }

    bool getNonNegativeInt(const rapidjson::Value& object,
                           const char* name,
                           int& value,
                           std::string& error)
    {
        std::int64_t parsed {0};
        if (!DaemonRpcWire::getSigned(object, name, parsed, sSubject, error))
            return false;
        if (parsed < 0 || parsed > INT_MAX) {
            error = std::string {"the display snapshot has an out-of-range "} + name;
            return false;
        }
        value = static_cast<int>(parsed);
        return true;
    }

    bool parseMode(const rapidjson::Value& value, DisplayMode& mode, std::string& error)
    {
        if (!value.IsObject()) {
            error = "the display snapshot has a non-object mode";
            return false;
        }
        if (!getString(value, "id", mode.id, error) ||
            !getBool(value, "interlaced", mode.interlaced, error))
            return false;
        if (mode.id.empty()) {
            error = "the display snapshot has an empty mode id";
            return false;
        }
        if (!getNonNegativeInt(value, "width", mode.width, error) ||
            !getNonNegativeInt(value, "height", mode.height, error) ||
            !getNonNegativeInt(value, "refreshHz", mode.refreshHz, error) ||
            !getNonNegativeInt(value, "refreshMilliHz", mode.refreshMilliHz, error))
            return false;
        if (mode.width <= 0 || mode.height <= 0 || mode.refreshHz <= 0) {
            error = "the display snapshot has an invalid mode";
            return false;
        }
        return true;
    }

    bool parseModes(const rapidjson::Value& object,
                    const char* name,
                    std::vector<DisplayMode>& modes,
                    std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsArray()) {
            error = std::string {sSubject} + " is missing the " + name + " array";
            return false;
        }
        modes.clear();
        for (const rapidjson::Value& entry : member->value.GetArray()) {
            DisplayMode mode;
            if (!parseMode(entry, mode, error))
                return false;
            modes.push_back(std::move(mode));
        }
        return true;
    }

    bool parseOptionalMode(const rapidjson::Value& object,
                           const char* name,
                           std::optional<DisplayMode>& mode,
                           std::string& error)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd()) {
            error = std::string {sSubject} + " is missing the " + name + " object";
            return false;
        }
        if (member->value.IsNull()) {
            mode.reset();
            return true;
        }
        DisplayMode parsed;
        if (!parseMode(member->value, parsed, error))
            return false;
        mode = std::move(parsed);
        return true;
    }

    bool parseOutputRef(const rapidjson::Value& value, DisplayOutputRef& output, std::string& error)
    {
        if (!value.IsObject()) {
            error = "the display snapshot has a non-object output reference";
            return false;
        }
        if (!getString(value, "name", output.name, error) ||
            !getString(value, "card", output.card, error) ||
            !getNonNegativeInt(value, "index", output.index, error))
            return false;
        return true;
    }

    bool parseOutput(const rapidjson::Value& value, DisplayOutput& output, std::string& error)
    {
        if (!value.IsObject()) {
            error = "the display snapshot has a non-object output";
            return false;
        }
        if (!getString(value, "name", output.name, error) ||
            !getString(value, "card", output.card, error) ||
            !getBool(value, "connected", output.connected, error))
            return false;

        const auto index {value.FindMember("index")};
        if (index == value.MemberEnd()) {
            error = "the display snapshot is missing the index field";
            return false;
        }
        if (index->value.IsNull()) {
            output.index.reset();
        }
        else {
            std::int64_t parsed {0};
            if (!DaemonRpcWire::getSigned(value, "index", parsed, sSubject, error))
                return false;
            if (parsed < 0 || parsed > INT_MAX) {
                error = "the display snapshot has an invalid output index";
                return false;
            }
            output.index = static_cast<int>(parsed);
        }
        if (!parseOptionalMode(value, "preferred", output.preferred, error) ||
            !parseModes(value, "modes", output.modes, error))
            return false;
        return true;
    }

    bool parseOutputs(const rapidjson::Value& object,
                      std::vector<DisplayOutput>& outputs,
                      std::string& error)
    {
        const auto member {object.FindMember("outputs")};
        if (member == object.MemberEnd() || !member->value.IsArray()) {
            error = std::string {sSubject} + " is missing the outputs array";
            return false;
        }
        outputs.clear();
        for (const rapidjson::Value& entry : member->value.GetArray()) {
            DisplayOutput output;
            if (!parseOutput(entry, output, error))
                return false;
            outputs.push_back(std::move(output));
        }
        return true;
    }

    bool parseCap(const rapidjson::Value& object,
                  std::optional<DisplayCap>& cap,
                  std::string& error)
    {
        const auto member {object.FindMember("cap")};
        if (member == object.MemberEnd()) {
            error = std::string {sSubject} + " is missing the cap field";
            return false;
        }
        if (member->value.IsNull()) {
            cap.reset();
            return true;
        }
        if (!member->value.IsObject()) {
            error = "the display snapshot has a non-object cap";
            return false;
        }
        DisplayCap parsed;
        if (!getNonNegativeInt(member->value, "width", parsed.width, error) ||
            !getNonNegativeInt(member->value, "height", parsed.height, error))
            return false;
        if (parsed.width <= 0 || parsed.height <= 0) {
            error = "the display snapshot has an invalid cap";
            return false;
        }
        cap = parsed;
        return true;
    }

    bool parseDefaultMode(const rapidjson::Value& object,
                          std::optional<std::string>& defaultMode,
                          std::string& error)
    {
        const auto member {object.FindMember("defaultMode")};
        if (member == object.MemberEnd()) {
            error = std::string {sSubject} + " is missing the defaultMode field";
            return false;
        }
        if (member->value.IsNull()) {
            defaultMode.reset();
            return true;
        }
        if (!member->value.IsString()) {
            error = "the display snapshot has a non-string defaultMode";
            return false;
        }
        defaultMode = member->value.GetString();
        return true;
    }

    bool parseStored(const rapidjson::Value& object,
                     std::optional<DisplayStoredSelection>& stored,
                     std::string& error)
    {
        const auto member {object.FindMember("stored")};
        if (member == object.MemberEnd()) {
            error = std::string {sSubject} + " is missing the stored field";
            return false;
        }
        if (member->value.IsNull()) {
            stored.reset();
            return true;
        }
        if (!member->value.IsObject()) {
            error = "the display snapshot has a non-object stored selection";
            return false;
        }
        DisplayStoredSelection parsed;
        if (!getString(member->value, "output", parsed.output, error) ||
            !getString(member->value, "mode", parsed.mode, error) ||
            !getString(member->value, "updatedBy", parsed.updatedBy, error) ||
            !getString(member->value, "updatedAt", parsed.updatedAt, error))
            return false;
        stored = std::move(parsed);
        return true;
    }

    bool parsePending(const rapidjson::Value& object,
                      std::optional<DisplayPendingChange>& pending,
                      std::string& error)
    {
        const auto member {object.FindMember("pending")};
        if (member == object.MemberEnd()) {
            error = std::string {sSubject} + " is missing the pending field";
            return false;
        }
        if (member->value.IsNull()) {
            pending.reset();
            return true;
        }
        if (!member->value.IsObject()) {
            error = "the display snapshot has a non-object pending change";
            return false;
        }
        DisplayPendingChange parsed;
        if (!getString(member->value, "output", parsed.output, error) ||
            !getString(member->value, "mode", parsed.mode, error))
            return false;
        std::uint64_t remaining {0};
        if (!DaemonRpcWire::getUnsigned(member->value, "remainingMs", remaining, sSubject, error))
            return false;
        parsed.remainingMs = remaining;
        pending = std::move(parsed);
        return true;
    }

    bool parseDevice(const rapidjson::Value& object,
                     std::optional<DisplayDevice>& device,
                     std::string& error)
    {
        const auto member {object.FindMember("device")};
        if (member == object.MemberEnd()) {
            error = std::string {sSubject} + " is missing the device field";
            return false;
        }
        if (member->value.IsNull()) {
            device.reset();
            return true;
        }
        if (!member->value.IsObject()) {
            error = "the display snapshot has a non-object device";
            return false;
        }
        DisplayDevice parsed;
        const auto output {member->value.FindMember("output")};
        if (output == member->value.MemberEnd()) {
            error = std::string {sSubject} + " is missing the device output";
            return false;
        }
        if (!parseOutputRef(output->value, parsed.output, error))
            return false;
        const auto mode {member->value.FindMember("mode")};
        if (mode == member->value.MemberEnd()) {
            error = std::string {sSubject} + " is missing the device mode";
            return false;
        }
        if (!parseMode(mode->value, parsed.mode, error) ||
            !parseModes(member->value, "validModes", parsed.validModes, error))
            return false;
        device = std::move(parsed);
        return true;
    }

    bool parseProblem(const rapidjson::Value& object,
                      std::optional<std::string>& problem,
                      std::string& error)
    {
        const auto member {object.FindMember("problem")};
        if (member == object.MemberEnd()) {
            error = std::string {sSubject} + " is missing the problem field";
            return false;
        }
        if (member->value.IsNull()) {
            problem.reset();
            return true;
        }
        if (!member->value.IsString()) {
            error = "the display snapshot has a non-string problem";
            return false;
        }
        problem = member->value.GetString();
        return true;
    }
} // namespace

namespace DisplaySnapshotParser
{
    bool parse(const rapidjson::Value& value, DisplaySnapshot& snapshot, std::string& error)
    {
        if (!value.IsObject()) {
            error = "the display snapshot is not an object";
            return false;
        }
        DisplaySnapshot parsed;
        if (!parseOutputs(value, parsed.outputs, error) || !parseCap(value, parsed.cap, error) ||
            !getBool(value, "capIgnored", parsed.capIgnored, error) ||
            !parseDefaultMode(value, parsed.defaultMode, error) ||
            !parseStored(value, parsed.stored, error) ||
            !parsePending(value, parsed.pending, error) ||
            !parseDevice(value, parsed.device, error) ||
            !parseProblem(value, parsed.problem, error))
            return false;
        parsed.available = true;
        snapshot = std::move(parsed);
        return true;
    }
} // namespace DisplaySnapshotParser
