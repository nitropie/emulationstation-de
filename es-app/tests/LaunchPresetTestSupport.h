//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetTestSupport.h
//
//  Shared helpers for the launch-preset tests: fixture paths, shell quoting, the fake
//  configurator command prefix, and option-set JSON documents.
//

#ifndef ES_APP_TESTS_LAUNCH_PRESET_TEST_SUPPORT_H
#define ES_APP_TESTS_LAUNCH_PRESET_TEST_SUPPORT_H

#include "profiles/DeviceLaunchPresets.h"

#include <filesystem>
#include <string>

#if !defined(PYTHON3_EXECUTABLE)
#error "PYTHON3_EXECUTABLE must be defined by the test build"
#endif

namespace LaunchPresetTestSupport
{
    inline std::string shellQuote(const std::string& value)
    {
        std::string quoted {"'"};
        for (const char character : value) {
            if (character == '\'')
                quoted += "'\\''";
            else
                quoted.push_back(character);
        }
        quoted.push_back('\'');
        return quoted;
    }

    inline std::string fixturePath(const std::string& name)
    {
        return (std::filesystem::path {ES_APP_TEST_DATA_DIR} / "launch-presets" / name).string();
    }

    inline std::string pythonExecutable() { return PYTHON3_EXECUTABLE; }

    inline std::string fakeConfiguratorPrefix(const std::string& logPath = "",
                                              const std::string& extra = "")
    {
        std::string prefix;
        if (!logPath.empty())
            prefix += "FAKE_CONFIGURATOR_LOG=" + shellQuote(logPath) + " ";
        prefix +=
            shellQuote(pythonExecutable()) + " " + shellQuote(fixturePath("fake_configurator.py"));
        if (!extra.empty())
            prefix += " " + extra;
        return prefix;
    }

    inline std::string scriptPrefix(const std::string& logPath = "", const std::string& extra = "")
    {
        return fakeConfiguratorPrefix(logPath, extra);
    }

    inline std::string configErrorPrefix(const std::string& message)
    {
        const std::string document {
            R"({"schema":"nitropie.configurator.error","version":1,"code":"config_error","message":")" +
            message + R"("})"};
        return "printf '%s' " + shellQuote(document) + " >&2; exit 78 #";
    }

    inline std::string optionSet(const std::string& system,
                                 const std::string& fakeId,
                                 const std::string& status)
    {
        return R"({"schema":"nitropie.option-set","version":1,"system":")" + system +
               R"(","components":{"retroarch":{"version":1,"values":{"fake_id":")" + fakeId +
               R"(","fake_status":")" + status + R"("}}}})";
    }

    inline std::string optionSet(const std::string& system, const std::string& status)
    {
        return optionSet(system, "test", status);
    }

    inline bool loadDevices(LaunchPresets::DevicePresetReader& reader, std::string& error)
    {
        return reader.loadFile(fixturePath("device-presets.json"), error) &&
               reader.loadLaunchDefaultsFile(fixturePath("launch-defaults.json"), error);
    }
} // namespace LaunchPresetTestSupport

#endif // ES_APP_TESTS_LAUNCH_PRESET_TEST_SUPPORT_H
