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

#include "LaunchPresetTestSupport.h"
#include "ProfileDatabaseTestSupport.h"

#include "rapidjson/document.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    using LaunchPresetTestSupport::fixturePath;
    using LaunchPresetTestSupport::optionSet;
    using LaunchPresetTestSupport::scriptPrefix;
    using LaunchPresetTestSupport::shellQuote;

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

    std::string outputPrefix(const std::string& stdoutText,
                             const std::string& stderrText = "",
                             const int exitCode = 0)
    {
        return "printf '%s' " + shellQuote(stdoutText) +
               (stderrText.empty() ? std::string {} :
                                     "; printf '%s' " + shellQuote(stderrText) + " >&2") +
               "; exit " + std::to_string(exitCode) + " #";
    }

    bool parseJsonObjectText(const std::string& text, rapidjson::Document& document)
    {
        document.Parse(text.c_str(), text.size());
        return !document.HasParseError() && document.IsObject();
    }
} // namespace

#if !defined(_WIN64)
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
    rapidjson::Document migratedDocument;
    EXPECT(parseJsonObjectText(migrated, migratedDocument));
    if (!migratedDocument.HasParseError() && migratedDocument.IsObject()) {
        const auto schema {migratedDocument.FindMember("schema")};
        const auto version {migratedDocument.FindMember("version")};
        const auto system {migratedDocument.FindMember("system")};
        const auto components {migratedDocument.FindMember("components")};
        EXPECT(schema != migratedDocument.MemberEnd() && schema->value.IsString() &&
               std::string {schema->value.GetString()} == "nitropie.option-set");
        EXPECT(version != migratedDocument.MemberEnd() && version->value.IsInt() &&
               version->value.GetInt() == 1);
        EXPECT(system != migratedDocument.MemberEnd() && system->value.IsString() &&
               std::string {system->value.GetString()} == "nes");
        EXPECT(components != migratedDocument.MemberEnd() && components->value.IsObject());
        if (components != migratedDocument.MemberEnd() && components->value.IsObject()) {
            const auto retroarch {components->value.FindMember("retroarch")};
            EXPECT(retroarch != components->value.MemberEnd() && retroarch->value.IsObject());
            if (retroarch != components->value.MemberEnd() && retroarch->value.IsObject()) {
                const auto componentVersion {retroarch->value.FindMember("version")};
                EXPECT(componentVersion != retroarch->value.MemberEnd() &&
                       componentVersion->value.IsInt() && componentVersion->value.GetInt() == 2);
                const auto values {retroarch->value.FindMember("values")};
                EXPECT(values != retroarch->value.MemberEnd() && values->value.IsObject());
                if (values != retroarch->value.MemberEnd() && values->value.IsObject()) {
                    EXPECT(values->value.FindMember("fake_status") == values->value.MemberEnd());
                    EXPECT(values->value.FindMember("fake_id") != values->value.MemberEnd());
                }
            }
        }
    }
}

TEST_CASE(configuratorClientTurnsTimeoutAndGarbageIntoNamedErrors)
{
    const std::string prefix {scriptPrefix()};
    Configurator::Error error;

    Configurator::Client shortClient {std::chrono::milliseconds {150}};
    Configurator::OptionDescriptor descriptor;
    EXPECT(!shortClient.options(prefix, "slow", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::Timeout);
    EXPECT(std::string {error.name()} == "timeout");
    EXPECT(error.code == "timeout");

    Configurator::ValidationResult validation;
    EXPECT(
        !shortClient.validate(prefix, "slow", optionSet("nes", "compatible"), validation, error));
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

TEST_CASE(configuratorClientRejectsInvalidDescriptorAndValidationDocuments)
{
    Configurator::Client::clearDescriptorCache();
    Configurator::Client client {std::chrono::milliseconds {3000}};
    Configurator::Error error;
    Configurator::OptionDescriptor descriptor;
    Configurator::ValidationResult validation;

    // parseDescriptor schema rejections.
    EXPECT(!client.options(outputPrefix(R"({"schema":"wrong"})"), "nes", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("schema") != std::string::npos);

    EXPECT(
        !client.options(outputPrefix(R"({"schema":"nitropie.configurator.options","version":2})"),
                        "nes", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("version") != std::string::npos);

    EXPECT(!client.options(
        outputPrefix(
            R"({"schema":"nitropie.configurator.options","version":1,"system":"nes","components":[],"options":[],"unknown":true})"),
        "nes", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("unexpected member") != std::string::npos);

    // parseValidationResult schema rejections.
    EXPECT(!client.validate(outputPrefix(R"({"schema":"wrong"})"), "nes",
                            optionSet("nes", "compatible"), validation, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("schema") != std::string::npos);

    EXPECT(!client.validate(
        outputPrefix(R"({"schema":"nitropie.configurator.validate-result","version":2})"), "nes",
        optionSet("nes", "compatible"), validation, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("version") != std::string::npos);

    EXPECT(!client.validate(
        outputPrefix(
            R"({"schema":"nitropie.configurator.validate-result","version":1,"system":"nes","status":"compatible","components":[],"extra":1})"),
        "nes", optionSet("nes", "compatible"), validation, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("unexpected member") != std::string::npos);
}

TEST_CASE(configuratorClientReportsMigrateErrorsAndExit78Fallback)
{
    Configurator::Client::clearDescriptorCache();
    Configurator::Client client {std::chrono::milliseconds {3000}};
    const std::string prefix {scriptPrefix()};
    Configurator::Error error;
    std::string migrated;

    // Exit 78 with the documented JSON error.
    EXPECT(!client.migrate(prefix, "nes", optionSet("nes", "incompatible"), migrated, error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");
    EXPECT(error.exitCode == 78);
    EXPECT(error.message.find("incompatible") != std::string::npos);

    // Malformed JSON and malformed component dictionaries are protocol config errors.
    EXPECT(!client.migrate(prefix, "nes", "not json", migrated, error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");

    EXPECT(!client.migrate(
        prefix, "nes",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":[]}})",
        migrated, error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");
    EXPECT(error.message.find("not an object") != std::string::npos);

    // Nonzero exit and invalid output.
    EXPECT(!client.migrate(prefix, "nonzero", optionSet("nes", "compatible"), migrated, error));
    EXPECT(error.kind == Configurator::ErrorKind::ProcessFailed);
    EXPECT(error.exitCode == 2);
    EXPECT(!client.migrate(prefix, "garbage", optionSet("nes", "compatible"), migrated, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    // Exit 78 without a JSON error document falls back to ProcessFailed with diagnostics.
    EXPECT(!client.migrate(outputPrefix("", "not json diagnostics\n", 78), "nes",
                           optionSet("nes", "compatible"), migrated, error));
    EXPECT(error.kind == Configurator::ErrorKind::ProcessFailed);
    EXPECT(error.code == "process-failed");
    EXPECT(error.exitCode == 78);
    EXPECT(error.message.find("not json diagnostics") != std::string::npos);
}

TEST_CASE(configuratorDescriptorCacheIsPerLauncherAndSystem)
{
    Configurator::Client::clearDescriptorCache();
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-configurator-cache"};
    const fs::path log {directory.path() / "cache.log"};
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
}

TEST_CASE(failedOptionsCallDoesNotPoisonDescriptorCache)
{
    Configurator::Client::clearDescriptorCache();
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-configurator-flaky"};
    const fs::path marker {directory.path() / "first-call-marker"};
    const fs::path script {directory.path() / "flaky-configurator.sh"};
    {
        std::ofstream file {script};
        file << "if [ -f " << shellQuote(marker.string()) << " ]; then\n"
             << "  cat " << shellQuote(fixturePath("configurator-options.json")) << "\n"
             << "else\n"
             << "  : > " << shellQuote(marker.string()) << "\n"
             << "  printf '%s' 'not json'\n"
             << "fi\n";
    }
    const std::string prefix {"sh " + shellQuote(script.string())};
    Configurator::Client client {std::chrono::milliseconds {3000}};
    Configurator::Error error;
    Configurator::OptionDescriptor descriptor;

    EXPECT(!client.options(prefix, "nes", descriptor, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(fs::exists(marker));
    EXPECT(client.options(prefix, "nes", descriptor, error));
    EXPECT(error.message.empty());
    EXPECT(descriptor.system == "nes");
    EXPECT(descriptor.components.size() == 2);
}
#endif
