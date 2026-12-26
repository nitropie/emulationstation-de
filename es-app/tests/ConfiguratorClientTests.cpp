//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ConfiguratorClientTests.cpp
//
//  Test cases for the nitropod protocol v2 client: options with and without config, presets,
//  validate problems and fixes, repair output parsing, schema rejections, timeout and named
//  errors for bad output/exit codes.
//

#include "TestHarness.h"

#include "profiles/ConfiguratorClient.h"

#include "LaunchPresetTestSupport.h"
#include "ProfileDatabaseTestSupport.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    using LaunchPresetTestSupport::presetJson;
    using LaunchPresetTestSupport::scriptPrefix;
    using LaunchPresetTestSupport::shellQuote;

    std::string outputPrefix(const std::string& stdoutText,
                             const std::string& stderrText = "",
                             const int exitCode = 0)
    {
        return "printf '%s' " + shellQuote(stdoutText) +
               (stderrText.empty() ? std::string {} :
                                     "; printf '%s' " + shellQuote(stderrText) + " >&2") +
               "; exit " + std::to_string(exitCode) + " #";
    }
} // namespace

#if !defined(_WIN64)
TEST_CASE(configuratorClientParsesV2OptionsPresetsAndValidate)
{
    Configurator::Client client {std::chrono::milliseconds {3000}};
    const std::string prefix {scriptPrefix()};
    Configurator::Error error;

    Configurator::OptionsDocument options;
    EXPECT(client.options(prefix, "nes", options, error));
    EXPECT(error.message.empty());
    EXPECT(options.system == "nes");
    EXPECT(options.templateId == "nes-retroarch");
    EXPECT(options.templates.empty());
    EXPECT(options.rows.size() == 3);
    const Configurator::OptionsRow* core {options.findRow("core")};
    EXPECT(core != nullptr);
    if (core != nullptr) {
        EXPECT(core->widget == Configurator::RowWidget::Choice);
        EXPECT(core->label == "Core");
        EXPECT(core->choices.size() == 2);
        EXPECT(core->value == "fceumm");
        EXPECT(core->defaultValue == "fceumm");
        EXPECT(!core->explicitValue);
        EXPECT(core->group.empty());
        EXPECT(core->availability.available);
    }
    const Configurator::OptionsRow* video {options.findRow("retroarch.video_threaded")};
    EXPECT(video != nullptr);
    if (video != nullptr)
        EXPECT(video->group == (std::vector<std::string> {"Video"}));
    const Configurator::OptionsRow* genie {options.findRow("fceumm.game_genie")};
    EXPECT(genie != nullptr);
    if (genie != nullptr) {
        EXPECT(genie->widget == Configurator::RowWidget::Switch);
        EXPECT(genie->on == "true");
        EXPECT(genie->off == "false");
        EXPECT(genie->group == (std::vector<std::string> {"Core Options", "Cheats"}));
        EXPECT(!genie->availability.available);
        EXPECT(genie->availability.reason == "gamegenie.nes not installed");
    }

    const std::string configuredPresetText {
        R"({"schema":"nitropod.preset","version":1,"uuid":"p1","name":"P1","origin":"user",)"
        R"("template":"nes-retroarch","selection":{"core":"nestopia",)"
        R"("retroarch.video_threaded":"false"}})"};
    EXPECT(client.optionsWithConfig(prefix, "nes", configuredPresetText, options, error));
    core = options.findRow("core");
    EXPECT(core != nullptr && core->value == "nestopia" && core->explicitValue);
    const Configurator::OptionsRow* threaded {options.findRow("retroarch.video_threaded")};
    EXPECT(threaded != nullptr && threaded->value == "false" && threaded->explicitValue);
    const Configurator::OptionsRow* genieConfigured {options.findRow("fceumm.game_genie")};
    EXPECT(genieConfigured != nullptr && genieConfigured->value == "false" &&
           !genieConfigured->explicitValue);

    Configurator::PresetsDocument presets;
    EXPECT(client.presets(prefix, "nes", presets, error));
    EXPECT(presets.system == "nes");
    EXPECT(presets.systemDefault == "dev-default");
    EXPECT(presets.presets.size() == 4);
    const Configurator::Preset* gamePreset {presets.findPreset("dev-game")};
    EXPECT(gamePreset != nullptr);
    if (gamePreset != nullptr) {
        EXPECT(gamePreset->name == "fceumm-gamegenie");
        EXPECT(gamePreset->origin == Configurator::PresetOrigin::Device);
        EXPECT(gamePreset->templateId == "nes-retroarch");
        EXPECT(gamePreset->aliases.size() == 2);
        EXPECT(gamePreset->aliases[0] == "lr-fceumm-gamegenie");
        const auto fakeId {gamePreset->selection.find("fake_id")};
        EXPECT(fakeId != gamePreset->selection.end() && fakeId->second == "device-game");
    }
    if (!presets.presets.empty()) {
        const std::string serialized {Configurator::serializePreset(presets.presets.front())};
        Configurator::Preset roundTripped;
        EXPECT(Configurator::parsePresetText(serialized, roundTripped, error));
        EXPECT(roundTripped.uuid == presets.presets.front().uuid);
        EXPECT(roundTripped.aliases == presets.presets.front().aliases);
        EXPECT(roundTripped.selection == presets.presets.front().selection);
    }

    Configurator::PresetsDocument snesPresets;
    EXPECT(client.presets(prefix, "snes", snesPresets, error));
    EXPECT(snesPresets.system == "snes");
    EXPECT(snesPresets.systemDefault == "snes-bad-default");
    EXPECT(snesPresets.presets.size() == 2);

    Configurator::ValidationResult validation;
    EXPECT(
        client.validate(prefix, "nes", presetJson("nes", "ok", "compatible"), validation, error));
    EXPECT(validation.status == Configurator::Classification::Compatible);
    EXPECT(validation.system == "nes");
    EXPECT(validation.templateId.has_value());
    if (validation.templateId.has_value())
        EXPECT(*validation.templateId == "nes-retroarch");
    EXPECT(validation.problems.empty());

    EXPECT(client.validate(prefix, "nes", presetJson("nes", "bad", "incompatible"), validation,
                           error));
    EXPECT(validation.status == Configurator::Classification::Incompatible);
    EXPECT(validation.problems.size() == 1);
    if (validation.problems.size() == 1) {
        EXPECT(validation.problems[0].path == "fake");
        EXPECT(validation.problems[0].kind == Configurator::ProblemKind::RuleViolated);
        EXPECT(validation.problems[0].rule.has_value() &&
               *validation.problems[0].rule == "fake incompatible");
    }

    // A stored 6ho v1 option-set is a valid JSON document with an unknown schema: the v2
    // configurator reports it incompatible rather than migrating it.
    EXPECT(client.validate(
        prefix, "nes",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{}}}})",
        validation, error));
    EXPECT(validation.status == Configurator::Classification::Incompatible);
    EXPECT(validation.problems.size() == 1);
    if (validation.problems.size() == 1) {
        EXPECT(validation.problems[0].kind == Configurator::ProblemKind::UnknownSchema);
        EXPECT(validation.problems[0].path == "$");
    }
}

TEST_CASE(configuratorClientParsesProblemsFixesAndRepairOutput)
{
    Configurator::Client client {std::chrono::milliseconds {3000}};
    const std::string validateOutput {
        R"({"schema":"nitropod.validate-result","version":1,"system":"nes","template":"nes-retroarch","status":"incompatible","problems":[)"
        R"({"path":"config.removed","kind":"removed-option","value":"true","fix":{"kind":"drop"}},)"
        R"({"path":"config.video_threaded","kind":"value-not-allowed","value":"maybe","fix":{"kind":"reset","to":"false"}},)"
        R"({"path":"core","kind":"missing-ref","value":"fceumm@removed","fix":{"kind":"repoint","to":"fceumm@latest"}},)"
        R"({"path":"systemFiles.gamegenie","kind":"rule-violated","rule":"game_genie_rom_required","paths":["coreOptions.fceumm.fceumm_game_genie","systemFiles.gamegenie"]}]})"};
    Configurator::ValidationResult validation;
    Configurator::Error error;
    EXPECT(client.validate(outputPrefix(validateOutput), "nes", presetJson("nes", "x", "ok"),
                           validation, error));
    EXPECT(validation.status == Configurator::Classification::Incompatible);
    EXPECT(Configurator::validationCanRepair(validation));
    EXPECT(validation.problems.size() == 4);
    if (validation.problems.size() == 4) {
        EXPECT(validation.problems[0].kind == Configurator::ProblemKind::RemovedOption);
        EXPECT(validation.problems[0].valueSet && validation.problems[0].value == "true");
        EXPECT(validation.problems[0].hasFix &&
               validation.problems[0].fix.kind == Configurator::ProblemFix::Kind::Drop);
        EXPECT(validation.problems[1].hasFix &&
               validation.problems[1].fix.kind == Configurator::ProblemFix::Kind::Reset);
        EXPECT(validation.problems[1].fix.toSet && validation.problems[1].fix.to == "false");
        EXPECT(validation.problems[2].kind == Configurator::ProblemKind::MissingRef);
        EXPECT(validation.problems[2].hasFix &&
               validation.problems[2].fix.kind == Configurator::ProblemFix::Kind::Repoint);
        EXPECT(validation.problems[2].fix.to == "fceumm@latest");
        EXPECT(validation.problems[3].kind == Configurator::ProblemKind::RuleViolated);
        EXPECT(validation.problems[3].rule == "game_genie_rom_required");
        EXPECT(validation.problems[3].paths.size() == 2);
        EXPECT(!validation.problems[3].hasFix);
    }

    const std::string source {
        R"({"schema":"nitropod.preset","version":1,"uuid":"p1","name":"Broken","origin":"user","aliases":["lr-broken"],"template":"nes-retroarch","selection":{"removed.flag":"removed","core":"old","retroarch.video_threaded":"false"}})"};
    Configurator::Preset repaired;
    EXPECT(client.repair(scriptPrefix(), "nes", source, repaired, error));
    EXPECT(repaired.uuid == "p1");
    EXPECT(repaired.name == "Broken");
    EXPECT(repaired.aliases.size() == 1 && repaired.aliases[0] == "lr-broken");
    EXPECT(repaired.selection.find("removed.flag") == repaired.selection.end());
    const auto core {repaired.selection.find("core")};
    EXPECT(core != repaired.selection.end() && core->second == "fceumm");
    const auto threaded {repaired.selection.find("retroarch.video_threaded")};
    EXPECT(threaded != repaired.selection.end() && threaded->second == "false");
}

TEST_CASE(configuratorClientParsesOptionsTemplatesAndRowProblems)
{
    const std::string optionsOutput {
        R"({"schema":"nitropod.options","version":2,"system":"nes","template":"nes-retroarch","templates":[{"id":"nes-retroarch","label":"RetroArch"},{"id":"nes-standalone","label":"Standalone"}],"rows":[)"
        R"({"path":"core","widget":"choice","label":"Core","group":["Emulator"],"choices":[{"value":"fceumm@latest","label":"FCEUmm"},{"value":null,"label":"None"}],"value":"fceumm@latest","explicit":true,"default":"fceumm@latest","availability":{"available":true},"problems":[{"kind":"value-not-allowed","message":"value is not allowed","fix":{"kind":"reset","to":"false"}}]},)"
        R"({"path":"gamemode","widget":"switch","label":"GameMode","group":["Core Options","Pak/Controller Options"],"on":"on","off":"off","value":"off","explicit":false,"default":"off","availability":{"available":false,"reason":"gamemoderun missing"},"problems":[]}]})"};
    Configurator::Client client {std::chrono::milliseconds {3000}};
    Configurator::OptionsDocument options;
    Configurator::Error error;
    EXPECT(client.options(outputPrefix(optionsOutput), "nes", options, error));
    EXPECT(options.templateId == "nes-retroarch");
    EXPECT(options.templates.size() == 2);
    if (options.templates.size() == 2)
        EXPECT(options.templates[1].label == "Standalone");
    const Configurator::OptionsRow* core {options.findRow("core")};
    EXPECT(core != nullptr);
    if (core != nullptr) {
        EXPECT(core->group == (std::vector<std::string> {"Emulator"}));
        EXPECT(core->choices.size() == 2);
        EXPECT(!core->choices[1].value.has_value());
        EXPECT(core->choices[1].label == "None");
        EXPECT(core->explicitValue);
        EXPECT(core->problems.size() == 1);
        if (core->problems.size() == 1) {
            EXPECT(core->problems[0].kind == Configurator::ProblemKind::ValueNotAllowed);
            EXPECT(core->problems[0].message == "value is not allowed");
            EXPECT(core->problems[0].hasFix &&
                   core->problems[0].fix.kind == Configurator::ProblemFix::Kind::Reset);
        }
    }
    const Configurator::OptionsRow* gamemode {options.findRow("gamemode")};
    EXPECT(gamemode != nullptr);
    if (gamemode != nullptr) {
        EXPECT(gamemode->widget == Configurator::RowWidget::Switch);
        EXPECT(gamemode->group ==
               (std::vector<std::string> {"Core Options", "Pak/Controller Options"}));
        EXPECT(!gamemode->availability.available);
        EXPECT(gamemode->availability.reason == "gamemoderun missing");
    }
}

TEST_CASE(configuratorClientTurnsTimeoutAndGarbageIntoNamedErrors)
{
    const std::string prefix {scriptPrefix()};
    Configurator::Error error;

    Configurator::Client shortClient {std::chrono::milliseconds {100}};
    Configurator::OptionsDocument options;
    EXPECT(!shortClient.options(prefix, "slow", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::Timeout);
    EXPECT(std::string {error.name()} == "timeout");
    EXPECT(error.code == "timeout");

    Configurator::ValidationResult validation;
    EXPECT(!shortClient.validate(prefix, "slow", presetJson("nes", "ok", "compatible"), validation,
                                 error));
    EXPECT(error.kind == Configurator::ErrorKind::Timeout);
    EXPECT(std::string {error.name()} == "timeout");

    Configurator::PresetsDocument presets;
    EXPECT(!shortClient.presets(prefix, "slow", presets, error));
    EXPECT(error.kind == Configurator::ErrorKind::Timeout);

    Configurator::Client client {std::chrono::milliseconds {3000}};
    EXPECT(!client.options(prefix, "garbage", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(std::string {error.name()} == "invalid-output");
    EXPECT(error.code == "invalid-output");

    EXPECT(!client.validate(prefix, "garbage", presetJson("nes", "ok", "compatible"), validation,
                            error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.presets(prefix, "garbage", presets, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.options(prefix, "error78", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(std::string {error.name()} == "config-error");
    EXPECT(error.code == "config_error");
    EXPECT(error.exitCode == 78);
    EXPECT(error.message == "fake configuration error");

    EXPECT(!client.presets(prefix, "nonzero", presets, error));
    EXPECT(error.kind == Configurator::ErrorKind::ProcessFailed);
    EXPECT(std::string {error.name()} == "process-failed");
    EXPECT(error.exitCode == 2);
    EXPECT(error.message.find("fake diagnostics") != std::string::npos);

    Configurator::Client emptyPrefix {std::chrono::milliseconds {3000}};
    EXPECT(!emptyPrefix.options("", "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidRequest);
    EXPECT(std::string {error.name()} == "invalid-request");

    EXPECT(!emptyPrefix.presets(prefix, "", presets, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidRequest);
}

TEST_CASE(configuratorClientHandlesChildExitWithOpenOutputPipes)
{
    const std::string optionsJson {
        R"({"schema":"nitropod.options","version":2,"system":"nes","template":"nes-retroarch","rows":[]})"};
    const std::string delayedPrefix {"(sleep 0.15; printf '%s' " + shellQuote(optionsJson) +
                                     ") & exit 0 #"};
    Configurator::Client client {std::chrono::milliseconds {3000}};
    Configurator::OptionsDocument options;
    Configurator::Error error;
    const auto delayedStart {std::chrono::steady_clock::now()};
    EXPECT(client.options(delayedPrefix, "nes", options, error));
    const auto delayedElapsed {std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - delayedStart)};
    EXPECT(error.message.empty());
    EXPECT(options.system == "nes");
    EXPECT(options.rows.empty());
    EXPECT(delayedElapsed >= std::chrono::milliseconds {100});
    EXPECT(delayedElapsed < std::chrono::milliseconds {1500});

    Configurator::Client shortClient {std::chrono::milliseconds {120}};
    const auto timeoutStart {std::chrono::steady_clock::now()};
    EXPECT(!shortClient.options(delayedPrefix, "nes", options, error));
    const auto timeoutElapsed {std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - timeoutStart)};
    EXPECT(error.kind == Configurator::ErrorKind::Timeout);
    EXPECT(error.message.find("within 120ms") != std::string::npos);
    EXPECT(timeoutElapsed >= std::chrono::milliseconds {80});
    EXPECT(timeoutElapsed < std::chrono::milliseconds {1200});
}

TEST_CASE(configuratorClientRejectsInvalidV2Documents)
{
    Configurator::Client client {std::chrono::milliseconds {3000}};
    Configurator::Error error;
    Configurator::OptionsDocument options;
    Configurator::PresetsDocument presets;
    Configurator::ValidationResult validation;
    Configurator::Preset repaired;

    EXPECT(!client.options(outputPrefix(R"({"schema":"wrong"})"), "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("schema") != std::string::npos);

    EXPECT(
        !client.options(outputPrefix(R"({"schema":"nitropie.configurator.options","version":1})"),
                        "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("schema") != std::string::npos);

    EXPECT(!client.options(
        outputPrefix(
            R"({"schema":"nitropod.options","version":1,"system":"nes","template":"t","rows":[]})"),
        "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("version") != std::string::npos);

    EXPECT(!client.options(
        outputPrefix(
            R"({"schema":"nitropod.options","version":3,"system":"nes","template":"t","rows":[]})"),
        "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("version") != std::string::npos);

    EXPECT(!client.options(
        outputPrefix(
            R"({"schema":"nitropod.options","version":2,"system":"nes","template":"t","rows":[],"extra":true})"),
        "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("unexpected member") != std::string::npos);

    EXPECT(!client.options(
        outputPrefix(
            R"({"schema":"nitropod.options","version":2,"system":"snes","template":"t","rows":[]})"),
        "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("system") != std::string::npos);

    EXPECT(!client.options(
        outputPrefix(
            R"({"schema":"nitropod.options","version":2,"system":"nes","template":"t","rows":[{"path":"x","widget":"bogus"}]})"),
        "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.options(
        outputPrefix(
            R"({"schema":"nitropod.options","version":2,"system":"nes","template":"t","rows":[{"path":"x","widget":"switch","label":"X","on":"1","off":"0","value":true,"explicit":false,"default":"0","availability":{"available":true},"problems":[]}]})"),
        "nes", options, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    for (const char* invalidGroup : {"\"Video\"", "[]", "[\"\"]", "[123]"}) {
        const std::string doc {
            std::string {
                R"({"schema":"nitropod.options","version":2,"system":"nes","template":"t","rows":[{"path":"x","widget":"switch","label":"X","group":)"} +
            invalidGroup +
            R"(,"on":"1","off":"0","value":"0","explicit":false,"default":"0","availability":{"available":true},"problems":[]}]})"};
        EXPECT(!client.options(outputPrefix(doc), "nes", options, error));
        EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
        EXPECT(error.message.find("group") != std::string::npos);
    }

    EXPECT(!client.presets(outputPrefix(R"({"schema":"nitropie.launch-presets","version":1})"),
                           "nes", presets, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("schema") != std::string::npos);

    EXPECT(!client.presets(
        outputPrefix(
            R"({"schema":"nitropod.presets","version":1,"system":"nes","presets":[],"systemDefault":"x"})"),
        "nes", presets, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("no presets") != std::string::npos);

    EXPECT(!client.presets(
        outputPrefix(
            R"({"schema":"nitropod.presets","version":1,"system":"nes","presets":[{"schema":"wrong","version":1,"uuid":"a","name":"n","origin":"device","template":"t","selection":{}}],"systemDefault":"a"})"),
        "nes", presets, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.validate(
        outputPrefix(
            R"({"schema":"nitropod.validate-result","version":1,"system":"nes","template":null,"status":"upgradable","problems":[]})"),
        "nes", presetJson("nes", "ok", "compatible"), validation, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("status") != std::string::npos);

    EXPECT(!client.validate(
        outputPrefix(
            R"({"schema":"nitropie.configurator.validate-result","version":1,"system":"nes","status":"compatible","components":[]})"),
        "nes", presetJson("nes", "ok", "compatible"), validation, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.validate(
        outputPrefix(
            R"({"schema":"nitropod.validate-result","version":1,"system":"nes","template":"t","status":"incompatible","problems":[{"path":"x","kind":"bogus"}]})"),
        "nes", presetJson("nes", "ok", "compatible"), validation, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.repair(outputPrefix(R"({"schema":"nitropie.option-set","version":1})"), "nes",
                          presetJson("nes", "ok", "compatible"), repaired, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);
    EXPECT(error.message.find("schema") != std::string::npos);
}

TEST_CASE(configuratorErrorTextParsesNitropodError)
{
    Configurator::Error error;
    EXPECT(Configurator::parseErrorText(
        R"({"schema":"nitropod.error","version":1,"code":"config_error","message":"gamegenie.nes not installed"})",
        error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");
    EXPECT(error.message == "gamegenie.nes not installed");
    EXPECT(Configurator::parseErrorText(
        R"({"schema":"nitropod.error","version":1,"code":"usage","message":"missing","path":"/tmp/x"})",
        error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(!Configurator::parseErrorText("not json", error));
    EXPECT(!Configurator::parseErrorText(
        R"({"schema":"nitropie.configurator.error","version":1,"code":"config_error","message":"x"})",
        error));
    EXPECT(!Configurator::parseErrorText(
        R"({"schema":"nitropod.error","version":2,"code":"config_error","message":"x"})", error));
    EXPECT(!Configurator::parseErrorText(
        R"({"schema":"nitropod.error","version":1,"code":"config_error","message":"x","extra":1})",
        error));
}

TEST_CASE(configuratorClientReportsRepairErrorsAndExit78Fallback)
{
    Configurator::Client client {std::chrono::milliseconds {3000}};
    const std::string prefix {scriptPrefix()};
    Configurator::Error error;
    Configurator::Preset repaired;

    EXPECT(
        !client.repair(prefix, "error78", presetJson("nes", "ok", "compatible"), repaired, error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");
    EXPECT(error.exitCode == 78);
    EXPECT(error.message.find("fake configuration error") != std::string::npos);

    EXPECT(!client.repair(prefix, "nes", "not json", repaired, error));
    EXPECT(error.kind == Configurator::ErrorKind::ConfigError);
    EXPECT(error.code == "config_error");

    EXPECT(
        !client.repair(prefix, "nonzero", presetJson("nes", "ok", "compatible"), repaired, error));
    EXPECT(error.kind == Configurator::ErrorKind::ProcessFailed);
    EXPECT(error.exitCode == 2);

    EXPECT(
        !client.repair(prefix, "garbage", presetJson("nes", "ok", "compatible"), repaired, error));
    EXPECT(error.kind == Configurator::ErrorKind::InvalidOutput);

    EXPECT(!client.repair(outputPrefix("", "not json diagnostics\n", 78), "nes",
                          presetJson("nes", "ok", "compatible"), repaired, error));
    EXPECT(error.kind == Configurator::ErrorKind::ProcessFailed);
    EXPECT(error.code == "process-failed");
    EXPECT(error.exitCode == 78);
    EXPECT(error.message.find("not json diagnostics") != std::string::npos);
}

TEST_CASE(configuratorOptionsInvocationLogsEveryCallAndRecoversAfterFailure)
{
    ProfileDatabaseTestSupport::TempDirectory directory {"es-de-configurator-options"};
    const fs::path log {directory.path() / "log.txt"};
    const std::string logPath {log.string()};
    Configurator::Client client {std::chrono::milliseconds {3000}};
    Configurator::Error error;
    Configurator::OptionsDocument options;

    EXPECT(client.options(scriptPrefix(logPath), "nes", options, error));
    EXPECT(client.options(scriptPrefix(logPath), "nes", options, error));
    EXPECT(client.options(scriptPrefix(logPath), "snes", options, error));
    std::ifstream input {log};
    std::string line;
    int count {0};
    while (std::getline(input, line))
        ++count;
    EXPECT(count == 3);
    input.close();
    std::ifstream text {log};
    std::string all;
    std::getline(text, line);
    all += line + "\n";
    std::getline(text, line);
    all += line + "\n";
    std::getline(text, line);
    all += line + "\n";
    EXPECT(all.find("options nes") != std::string::npos);
    EXPECT(all.find("options snes") != std::string::npos);

    EXPECT(client.options(scriptPrefix(logPath), "nes", options, error));
    EXPECT(error.message.empty());
    EXPECT(options.system == "nes");
    EXPECT(options.rows.size() == 3);
}
#endif

TEST_CASE(configuratorPresetRenamePreservesDocumentRepresentation)
{
    const std::string original {
        R"({"schema":"nitropod.preset","version":1,"uuid":"p1","name":"Old","origin":"user","aliases":[],"template":"nes-retroarch","selection":{"z":"last","core":"fceumm","nullValue":null}})"};
    std::string renamed;
    Configurator::Error error;
    EXPECT(Configurator::renamePresetText(original, "New Name", renamed, error));
    EXPECT(error.message.empty());
    EXPECT(
        renamed ==
        R"({"schema":"nitropod.preset","version":1,"uuid":"p1","name":"New Name","origin":"user","aliases":[],"template":"nes-retroarch","selection":{"z":"last","core":"fceumm","nullValue":null}})");
    Configurator::Preset parsed;
    EXPECT(Configurator::parsePresetText(renamed, parsed, error));
    EXPECT(parsed.uuid == "p1");
    EXPECT(parsed.name == "New Name");
    EXPECT(parsed.origin == Configurator::PresetOrigin::User);
    EXPECT(parsed.aliases.empty());
    EXPECT(parsed.templateId == "nes-retroarch");
    EXPECT(parsed.selection.size() == 3);
    const auto nullValue {parsed.selection.find("nullValue")};
    EXPECT(nullValue != parsed.selection.end() && !nullValue->second.has_value());

    const std::string future {
        R"({"schema":"nitropod.preset","version":2,"uuid":"p2","name":"Future","futureField":{"x":123456789012345678901234567890,"precise":1.0000000000000000000000001},"nested":[{"name":"Keep","n":42}],"selection":{"future":"value"}})"};
    EXPECT(Configurator::renamePresetText(future, "Renamed Future", renamed, error));
    EXPECT(
        renamed ==
        R"({"schema":"nitropod.preset","version":2,"uuid":"p2","name":"Renamed Future","futureField":{"x":123456789012345678901234567890,"precise":1.0000000000000000000000001},"nested":[{"name":"Keep","n":42}],"selection":{"future":"value"}})");

    renamed = "unchanged";
    EXPECT(!Configurator::renamePresetText(original, "", renamed, error));
    EXPECT(error.message.find("empty") != std::string::npos);
    EXPECT(renamed == "unchanged");
    EXPECT(!Configurator::renamePresetText("", "Name", renamed, error));
    EXPECT(!Configurator::renamePresetText("not json", "Name", renamed, error));
    EXPECT(!Configurator::renamePresetText(
        R"({"schema":"nitropod.preset","version":1,"uuid":"p1","name":"A","name":"B","origin":"user","template":"t","selection":{}})",
        "Name", renamed, error));
    EXPECT(!Configurator::renamePresetText(
        R"({"schema":"nitropie.preset","version":1,"uuid":"p1","name":"A","origin":"user","template":"t","selection":{}})",
        "Name", renamed, error));
    EXPECT(!Configurator::renamePresetText(
        R"({"schema":"nitropod.preset","version":0,"uuid":"p1","name":"A","origin":"user","template":"t","selection":{}})",
        "Name", renamed, error));
    EXPECT(!Configurator::renamePresetText(
        R"({"schema":"nitropod.preset","version":1,"uuid":"p1","name":"A","origin":"user","selection":{}})",
        "Name", renamed, error));
    EXPECT(!Configurator::renamePresetText(
        R"({"schema":"nitropod.preset","version":2,"uuid":"p1","origin":"user"})", "Name", renamed,
        error));
    const std::string invalidName {"Bad\xff"};
    EXPECT(!Configurator::renamePresetText(original, invalidName, renamed, error));
    EXPECT(!error.message.empty());
    EXPECT(renamed == "unchanged");
}

TEST_CASE(configuratorClientClassifiesNonFixableValidationAsRepairUnavailable)
{
    Configurator::ValidationResult schemaTooNew;
    schemaTooNew.system = "nes";
    schemaTooNew.status = Configurator::Classification::Incompatible;
    Configurator::Problem problem;
    problem.path = "$";
    problem.kind = Configurator::ProblemKind::SchemaTooNew;
    schemaTooNew.problems.push_back(problem);
    EXPECT(!Configurator::validationCanRepair(schemaTooNew));

    Configurator::ValidationResult unknownTemplate;
    unknownTemplate.system = "nes";
    unknownTemplate.status = Configurator::Classification::Incompatible;
    problem.path = "template";
    problem.kind = Configurator::ProblemKind::UnknownTemplate;
    unknownTemplate.problems.push_back(problem);
    EXPECT(!Configurator::validationCanRepair(unknownTemplate));

    Configurator::ValidationResult compatible;
    compatible.system = "nes";
    EXPECT(Configurator::validationCanRepair(compatible));
}
