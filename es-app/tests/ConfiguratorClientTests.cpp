//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorClientTests.cpp
//
//  Test cases for the configurator CLI client: descriptor parsing and caching, validate
//  classification, migrate output parsing, timeout and named errors for bad output/exit codes.
//

#include "TestHarness.h"

#include "profiles/ConfiguratorClient.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    std::string shellQuote(const std::string& value)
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

    std::string fixturePath(const std::string& name)
    {
        return (fs::path {ES_APP_TEST_DATA_DIR} / "launch-presets" / name).string();
    }

    std::string scriptPrefix(const std::string& logPath = "", const std::string& extra = "")
    {
        std::string prefix;
        if (!logPath.empty())
            prefix += "FAKE_CONFIGURATOR_LOG=" + shellQuote(logPath) + " ";
        prefix += "python3 " + shellQuote(fixturePath("fake_configurator.py"));
        if (!extra.empty())
            prefix += " " + extra;
        return prefix;
    }

    std::string readFile(const fs::path& path)
    {
        std::ifstream input {path};
        std::stringstream buffer;
        buffer << input.rdbuf();
        return buffer.str();
    }

    std::size_t logLines(const fs::path& path)
    {
        if (!fs::exists(path))
            return 0;
        std::ifstream input {path};
        std::string line;
        std::size_t count {0};
        while (std::getline(input, line))
            ++count;
        return count;
    }

    std::string optionSet(const std::string& system, const std::string& status)
    {
        return R"({"schema":"nitropie.option-set","version":1,"system":")" + system +
               R"(","components":{"retroarch":{"version":1,"values":{"fake_status":")" + status +
               R"("}}}})";
    }
} // namespace

TEST_CASE(configuratorClientParsesDescriptorsValidatesAndMigrates)
{
    Configurator::Client::clearDescriptorCache();
    Configurator::Client client {std::chrono::milliseconds {3000}};
    const std::string prefix {scriptPrefix()};
    Configurator::Error error;

    Configurator::OptionDescriptor descriptor;
    EXPECT(client.options(prefix, "nes", descriptor, error));
    EXPECT(error.message.empty());
    EXPECT(descriptor.schema == "nitropie.configurator.options");
    EXPECT(descriptor.version == 1);
    EXPECT(descriptor.system == "nes");
    EXPECT(descriptor.components.size() == 2);
    const Configurator::DescriptorOption* core {descriptor.findOption("core")};
    EXPECT(core != nullptr);
    if (core != nullptr) {
        EXPECT(core->type == Configurator::OptionType::Enum);
        EXPECT(core->component == "retroarch");
        EXPECT(core->label == "Core");
        EXPECT(core->defaultValue.kind == Configurator::ValueKind::String);
        EXPECT(core->defaultValue.text == "fceumm");
        EXPECT(core->values.size() == 2);
        EXPECT(!core->visibleWhen.has_value());
        EXPECT(core->availability.available);
    }
    const Configurator::DescriptorOption* genie {descriptor.findOption("fceumm.game_genie")};
    EXPECT(genie != nullptr);
    if (genie != nullptr) {
        EXPECT(genie->type == Configurator::OptionType::Bool);
        EXPECT(genie->defaultValue.kind == Configurator::ValueKind::Bool);
        EXPECT(!genie->defaultValue.boolean);
        EXPECT(genie->visibleWhen.has_value());
        if (genie->visibleWhen.has_value()) {
            EXPECT(genie->visibleWhen->option == "core");
            EXPECT(genie->visibleWhen->value.kind == Configurator::ValueKind::String);
            EXPECT(genie->visibleWhen->value.text == "fceumm");
        }
        EXPECT(!genie->availability.available);
        EXPECT(genie->availability.reason == "gamegenie.nes not installed");
    }

    Configurator::ValidationResult validation;
    EXPECT(client.validate(prefix, "nes", optionSet("nes", "compatible"), validation, error));
    EXPECT(validation.status == Configurator::Classification::Compatible);
    EXPECT(validation.system == "nes");
    EXPECT(validation.components.size() == 1);
    if (validation.components.size() == 1) {
        EXPECT(validation.components[0].id == "retroarch");
        EXPECT(validation.components[0].status == Configurator::Classification::Compatible);
        EXPECT(!validation.components[0].targetVersion.has_value());
    }

    EXPECT(client.validate(prefix, "nes", optionSet("nes", "upgradable"), validation, error));
    EXPECT(validation.status == Configurator::Classification::Upgradable);
    if (validation.components.size() == 1) {
        EXPECT(validation.components[0].status == Configurator::Classification::Upgradable);
        EXPECT(validation.components[0].targetVersion == 2);
    }

    EXPECT(client.validate(prefix, "nes", optionSet("nes", "incompatible"), validation, error));
    EXPECT(validation.status == Configurator::Classification::Incompatible);
    if (validation.components.size() == 1) {
        EXPECT(validation.components[0].status == Configurator::Classification::Incompatible);
        EXPECT(validation.components[0].reason.has_value());
        if (validation.components[0].reason.has_value())
            EXPECT(validation.components[0].reason->find("fake") != std::string::npos);
    }

    std::string migrated;
    EXPECT(client.migrate(prefix, "nes", optionSet("nes", "upgradable"), migrated, error));
    EXPECT(migrated.find("\"nitropie.option-set\"") != std::string::npos);
    EXPECT(migrated.find("\"system\": \"nes\"") != std::string::npos);
    EXPECT(migrated.find("\"version\": 2") != std::string::npos);
    EXPECT(migrated.find("fake_status") == std::string::npos);
}

TEST_CASE(configuratorClientTurnsTimeoutAndGarbageIntoNamedErrors)
{
    const std::string prefix {scriptPrefix()};
    Configurator::Error error;

    Configurator::Client shortClient {std::chrono::milliseconds {150}};
    const auto start {std::chrono::steady_clock::now()};
    Configurator::OptionDescriptor descriptor;
    EXPECT(!shortClient.options(prefix, "slow", descriptor, error));
    const auto elapsed {std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start)};
    EXPECT(error.kind == Configurator::ErrorKind::Timeout);
    EXPECT(std::string {error.name()} == "timeout");
    EXPECT(error.code == "timeout");
    EXPECT(elapsed.count() < 1500);

    Configurator::ValidationResult validation;
    EXPECT(!shortClient.validate(prefix, "slow", optionSet("nes", "compatible"), validation,
                                 error));
    EXPECT(error.kind == Configurator::ErrorKind::Timeout);
    EXPECT(std::string {error.name()} == "timeout");

    Configurator::Client client {std::chrono::milliseconds {3000}};
    EXPECT(!client.options(prefix, "garbage", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(std::string {error.name()} == "invalid-output");
    EXPECT(error.code == "invalid-output");

    EXPECT(!client.validate(prefix, "garbage", optionSet("nes", "compatible"), validation, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.options(prefix, "error78", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(std::string {error.name()} == "config-error");
    EXPECT(error.code == "config_error");
    EXPECT(error.exitCode == 78);
    EXPECT(error.message == "fake configuration error");

    EXPECT(!client.options(prefix, "nonzero", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::ProcessFailed);
    EXPECT(std::string {error.name()} == "process-failed");
    EXPECT(error.exitCode == 2);
    EXPECT(error.message.find("fake diagnostics") != std::string::npos);

    Configurator::Client emptyPrefix {std::chrono::milliseconds {3000}};
    EXPECT(!emptyPrefix.options("", "nes", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidRequest);
    EXPECT(std::string {error.name()} == "invalid-request");
}

TEST_CASE(configuratorDescriptorCacheIsPerLauncherAndSystem)
{
    Configurator::Client::clearDescriptorCache();
    const fs::path log {fs::temp_directory_path() / "es-de-configurator-cache.log"};
    std::error_code ignored;
    fs::remove(log, ignored);
    const std::string logPath {log.string()};
    const std::string prefixA {scriptPrefix(logPath)};
    const std::string prefixB {scriptPrefix(logPath, "--launcher b")};
    Configurator::Client client {std::chrono::milliseconds {3000}};
    Configurator::Error error;
    Configurator::OptionDescriptor descriptor;

    EXPECT(client.options(prefixA, "nes", descriptor, error));
    EXPECT(descriptor.system == "nes");
    EXPECT(logLines(log) == 1);

    EXPECT(client.options(prefixA, "nes", descriptor, error));
    EXPECT(descriptor.system == "nes");
    EXPECT(logLines(log) == 1);

    EXPECT(client.options(prefixB, "nes", descriptor, error));
    EXPECT(logLines(log) == 2);

    EXPECT(client.options(prefixA, "snes", descriptor, error));
    EXPECT(descriptor.system == "snes");
    EXPECT(logLines(log) == 3);

    const std::string logText {readFile(log)};
    EXPECT(logText.find("options nes") != std::string::npos);
    EXPECT(logText.find("options snes") != std::string::npos);
    fs::remove(log, ignored);
}
