//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetTestSupport.h
//
//  Shared helpers for the launch-preset tests: fixture paths, shell quoting, the fake
//  configurator command prefix, and nitropod.preset document fixtures.
//

#ifndef ES_APP_TESTS_LAUNCH_PRESET_TEST_SUPPORT_H
#define ES_APP_TESTS_LAUNCH_PRESET_TEST_SUPPORT_H

#include "profiles/ConfiguratorClient.h"
#include "profiles/DevicePresets.h"

#include <chrono>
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
            R"({"schema":"nitropod.error","version":1,"code":"config_error","message":")" +
            message + R"("})"};
        return "printf '%s' " + shellQuote(document) + " >&2; exit 78 #";
    }

    // A sparse nitropod.preset document carrying the fake configurator's test controls.
    inline std::string presetJson(const std::string& system,
                                  const std::string& fakeId,
                                  const std::string& status,
                                  const std::string& uuid = "test-preset",
                                  const std::string& name = "Test Preset")
    {
        return R"({"schema":"nitropod.preset","version":1,"uuid":")" + uuid + R"(","name":")" +
               name + R"(","origin":"user","template":")" + system +
               R"(-retroarch","selection":{"fake_id":")" + fakeId + R"(","fake_status":")" +
               status + R"("}})";
    }

    inline std::string presetJson(const std::string& system, const std::string& status)
    {
        return presetJson(system, "test", status);
    }

    inline bool loadDevices(LaunchPresets::DevicePresets& devices, std::string& error)
    {
        Configurator::Client client {std::chrono::milliseconds {3000}};
        return devices.loadSystem(client, scriptPrefix(), "nes", error) &&
               devices.loadSystem(client, scriptPrefix(), "snes", error) &&
               devices.loadLaunchDefaultsFile(fixturePath("launch-defaults.json"), error);
    }
} // namespace LaunchPresetTestSupport

#endif // ES_APP_TESTS_LAUNCH_PRESET_TEST_SUPPORT_H
