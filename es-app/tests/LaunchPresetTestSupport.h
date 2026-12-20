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
#include "profiles/LaunchPresetPicker.h"
#include "profiles/LaunchPresetResolver.h"

#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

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

    // Loads the immutable device preset fixture once per test process and hands each test its
    // own copy. A failed load is not cached; the direct loadDevices path remains covered by the
    // device fixture test.
    inline bool loadDevicesFromFixture(LaunchPresets::DevicePresets& devices, std::string& error)
    {
        struct Cache {
            LaunchPresets::DevicePresets devices;
            bool loaded {false};
        };
        static Cache cache;
        if (!cache.loaded) {
            LaunchPresets::DevicePresets loaded;
            std::string loadError;
            if (!loadDevices(loaded, loadError)) {
                error = loadError;
                return false;
            }
            cache.devices = std::move(loaded);
            cache.loaded = true;
        }
        devices = cache.devices;
        error.clear();
        return true;
    }

    struct CachedValidation {
        bool validated {false};
        Configurator::ValidationResult result;
        Configurator::Error error;
    };

    // The fake configurator is deterministic for a fixed successful fixture input. Reuse one
    // real validate invocation per unique (prefix, system, preset) triple across tests that
    // exercise the production classification and resolution pipelines. Failed, timed-out or
    // non-fixture calls are never cached.
    inline CachedValidation cachedValidation(const Configurator::Client& client,
                                             const std::string& launcherPrefix,
                                             const std::string& system,
                                             const std::string& presetJson)
    {
        using Key = std::tuple<std::string, std::string, std::string>;
        static std::map<Key, CachedValidation> cache;
        const bool cacheablePrefix {launcherPrefix == scriptPrefix()};
        const Key key {launcherPrefix, system, presetJson};
        if (cacheablePrefix) {
            const auto found {cache.find(key)};
            if (found != cache.end())
                return found->second;
        }
        CachedValidation record;
        record.validated =
            client.validate(launcherPrefix, system, presetJson, record.result, record.error);
        if (cacheablePrefix && record.validated && record.error.code.empty() &&
            record.error.message.empty())
            cache.emplace(key, record);
        return record;
    }

    inline bool addCachedValidationOutcome(const Configurator::Client& client,
                                           const std::string& launcherPrefix,
                                           const std::string& system,
                                           const std::string& presetJson,
                                           LaunchPresets::ValidationOutcomes& outcomes,
                                           std::string& error)
    {
        const CachedValidation record {
            cachedValidation(client, launcherPrefix, system, presetJson)};
        LaunchPresets::ValidationOutcome outcome {LaunchPresets::interpretValidationResult(
            record.validated ? &record.result : nullptr, record.error)};
        if (!outcome.ok) {
            error = outcome.error;
            return false;
        }
        outcomes[{launcherPrefix, presetJson}] = std::move(outcome);
        return true;
    }

    // Runs the picker's structure pass, requests the unique validations and applies the cached
    // real outcomes. Assertions still observe the same preset classifications and effective flags.
    inline bool loadPickerWithCachedValidation(LaunchPresets::Picker& picker,
                                               const std::string& system,
                                               const std::string& gameKey,
                                               const std::vector<LaunchCommand>& commands,
                                               const LaunchPresets::DevicePresets& devices,
                                               ProfilePresets::Store* store,
                                               const Configurator::Client& client,
                                               std::string& error)
    {
        if (!picker.loadStructure(system, gameKey, commands, devices, store, error))
            return false;
        std::vector<LaunchPresets::PickerValidationRequest> requests;
        if (!picker.validationRequests(commands, devices, store, requests, error))
            return false;
        LaunchPresets::ValidationOutcomes outcomes;
        for (const LaunchPresets::PickerValidationRequest& request : requests) {
            if (!addCachedValidationOutcome(client, request.launcherPrefix, request.system,
                                            request.presetJson, outcomes, error))
                return false;
        }
        return picker.applyValidationResults(commands, devices, store, outcomes, error);
    }

    // Resolves through the production async seam with the same cached real validate outcomes.
    inline bool resolveWithCachedValidation(const LaunchPresets::Resolver& resolver,
                                            const Configurator::Client& client,
                                            const std::string& launcherPrefix,
                                            const std::string& system,
                                            const std::string& gameKey,
                                            LaunchPresets::ResolvedPreset& resolved,
                                            std::string& error,
                                            const std::vector<LaunchCommand>* commands = nullptr)
    {
        std::vector<LaunchPresets::ValidationKey> keys;
        if (!resolver.validationKeys(launcherPrefix, system, gameKey, commands, keys, error))
            return false;
        LaunchPresets::ValidationOutcomes outcomes;
        for (const LaunchPresets::ValidationKey& key : keys) {
            if (!addCachedValidationOutcome(client, key.first, system, key.second, outcomes, error))
                return false;
        }
        return resolver.resolveWithOutcomes(launcherPrefix, system, gameKey, outcomes, resolved,
                                            error, commands);
    }
} // namespace LaunchPresetTestSupport

#endif // ES_APP_TESTS_LAUNCH_PRESET_TEST_SUPPORT_H
