//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetEditorTests.cpp
//
//  Test cases for the option-editor model: protocol v2 options rows, unavailable options,
//  sparse selection editing without mutating the source, Save as preset with a fresh UUID even
//  for equivalent presets, and the kid/kiosk entry permission matrix.
//

#include "TestHarness.h"

#include "guis/GuiOptionEditor.h"
#include "profiles/LaunchPresetEditor.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfilePresetStore.h"
#include "profiles/ProfileSession.h"

#include "ProfileDatabaseTestSupport.h"

#include <filesystem>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    Configurator::OptionsDocument testOptions()
    {
        Configurator::OptionsDocument options;
        options.system = "nes";
        options.templateId = "nes-retroarch";

        Configurator::OptionsRow core;
        core.path = "core";
        core.widget = Configurator::RowWidget::Choice;
        core.label = "Core";
        core.choices = {{{"fceumm"}, "fceumm"}, {{"nestopia"}, "nestopia"}};
        core.value = "fceumm";
        core.defaultValue = "fceumm";
        core.availability = {true, ""};
        options.rows.push_back(core);

        Configurator::OptionsRow threaded;
        threaded.path = "retroarch.video_threaded";
        threaded.widget = Configurator::RowWidget::Switch;
        threaded.label = "Threaded video";
        threaded.on = "true";
        threaded.off = "false";
        threaded.value = "true";
        threaded.defaultValue = "true";
        threaded.availability = {true, ""};
        options.rows.push_back(threaded);

        Configurator::OptionsRow genie;
        genie.path = "fceumm.game_genie";
        genie.widget = Configurator::RowWidget::Switch;
        genie.label = "Lock-on Game Genie";
        genie.on = "true";
        genie.off = "false";
        genie.value = "false";
        genie.defaultValue = "false";
        genie.availability = {false, "gamegenie.nes not installed"};
        options.rows.push_back(genie);
        return options;
    }

    std::string sourcePreset()
    {
        return R"({"schema":"nitropod.preset","version":1,"uuid":"source-uuid","name":"Source","origin":"device","aliases":["lr-source"],"template":"nes-retroarch","selection":{"core":"fceumm","retroarch.video_threaded":"true"}})";
    }
} // namespace

TEST_CASE(optionEditorBindsRowsAndEditsSparseSelection)
{
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourcePreset()};
    EXPECT(editor.load(testOptions(), "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(error.empty());
    EXPECT(editor.sourceOptionSetJson() == source);
    EXPECT(editor.options().size() == 3);

    const LaunchPresets::EditorOption* genie {editor.findOption("fceumm.game_genie")};
    EXPECT(genie != nullptr);
    if (genie != nullptr) {
        EXPECT(!genie->available);
        EXPECT(genie->unavailableReason == "gamegenie.nes not installed");
        EXPECT(genie->value == "false");
        EXPECT(genie->widget == Configurator::RowWidget::Switch);
    }

    EXPECT(!editor.setSwitch("fceumm.game_genie", true, error));
    EXPECT(error.find("unavailable") != std::string::npos);
    genie = editor.findOption("fceumm.game_genie");
    EXPECT(genie != nullptr && genie->value == "false");

    EXPECT(editor.setChoice("core", "nestopia", error));
    EXPECT(editor.setSwitch("retroarch.video_threaded", false, error));
    EXPECT(editor.findOption("retroarch.video_threaded")->value == "false");
    EXPECT(editor.optionSetJson().find("\"core\":\"nestopia\"") != std::string::npos);
    EXPECT(editor.optionSetJson().find("\"retroarch.video_threaded\":\"false\"") !=
           std::string::npos);
    EXPECT(editor.optionSetJson().find("\"schema\":\"nitropod.preset\"") != std::string::npos);
    EXPECT(editor.sourceOptionSetJson() == source);
}

TEST_CASE(optionEditorAppliesServerRowsProblemsAndResetsValues)
{
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourcePreset()};
    EXPECT(editor.load(testOptions(), "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(editor.findOption("core") != nullptr && !editor.findOption("core")->explicitValue);

    EXPECT(editor.resetValue("core", error));
    EXPECT(error.empty());
    EXPECT(editor.optionSetJson().find("\"core\"") == std::string::npos);
    EXPECT(editor.findOption("core") != nullptr && !editor.findOption("core")->explicitValue);
    EXPECT(!editor.resetValue("missing-option", error));
    EXPECT(error.find("unknown option") != std::string::npos);

    EXPECT(editor.setChoice("core", "nestopia", error));
    EXPECT(editor.findOption("core") != nullptr);
    if (editor.findOption("core") != nullptr) {
        EXPECT(editor.findOption("core")->value == "nestopia");
        EXPECT(editor.findOption("core")->explicitValue);
    }
    EXPECT(editor.optionSetJson().find("\"core\":\"nestopia\"") != std::string::npos);

    Configurator::OptionsDocument refreshed {testOptions()};
    refreshed.rows[0].value = "nestopia";
    refreshed.rows[0].explicitValue = true;
    Configurator::RowProblem problem;
    problem.kind = Configurator::ProblemKind::ValueNotAllowed;
    problem.message = "value is not allowed";
    refreshed.rows[0].problems.push_back(problem);
    refreshed.templates = {{"nes-retroarch", "RetroArch"}, {"nes-standalone", "Standalone"}};
    EXPECT(editor.applyOptions(refreshed, error));
    EXPECT(error.empty());
    EXPECT(editor.templates().size() == 2);
    const LaunchPresets::EditorOption* core {editor.findOption("core")};
    EXPECT(core != nullptr);
    if (core != nullptr) {
        EXPECT(core->value == "nestopia");
        EXPECT(core->explicitValue);
        EXPECT(core->defaultValue == "fceumm");
        EXPECT(core->problems.size() == 1 && core->problems[0].message == "value is not allowed");
    }

    Configurator::OptionsDocument wrongSystem {testOptions()};
    wrongSystem.system = "snes";
    EXPECT(!editor.applyOptions(wrongSystem, error));
    EXPECT(error.find("names system") != std::string::npos);
    Configurator::OptionsDocument wrongTemplate {testOptions()};
    wrongTemplate.templateId = "other";
    EXPECT(!editor.applyOptions(wrongTemplate, error));
    EXPECT(error.find("names template") != std::string::npos);
    EXPECT(editor.findOption("core") != nullptr && editor.findOption("core")->value == "nestopia");
}

TEST_CASE(optionEditorSwitchesTemplateAndDropsEveryValue)
{
    Configurator::OptionsDocument options {testOptions()};
    options.templates = {{"nes-retroarch", "RetroArch"}, {"nes-standalone", "Standalone"}};
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourcePreset()};
    EXPECT(editor.load(options, "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(editor.templates().size() == 2);
    EXPECT(editor.templateId() == "nes-retroarch");

    EXPECT(editor.setTemplate("nes-standalone", error));
    EXPECT(error.empty());
    EXPECT(editor.templateId() == "nes-standalone");
    EXPECT(editor.preset().selection.empty());
    EXPECT(editor.optionSetJson().find("\"template\":\"nes-standalone\"") != std::string::npos);
    EXPECT(editor.optionSetJson().find("\"selection\":{}") != std::string::npos);

    EXPECT(!editor.setTemplate("missing-template", error));
    EXPECT(error.find("unknown template") != std::string::npos);
    EXPECT(editor.templateId() == "nes-standalone");
    EXPECT(editor.preset().selection.empty());

    Configurator::OptionsDocument standalone;
    standalone.system = "nes";
    standalone.templateId = "nes-standalone";
    standalone.templates = options.templates;
    Configurator::OptionsRow executable;
    executable.path = "executable";
    executable.widget = Configurator::RowWidget::Choice;
    executable.label = "Emulator";
    executable.choices = {{{"mupen64plus@latest"}, "Mupen64Plus (standalone)"}};
    executable.value = "mupen64plus@latest";
    executable.defaultValue = "mupen64plus@latest";
    executable.availability = {true, ""};
    standalone.rows.push_back(executable);
    EXPECT(editor.applyOptions(standalone, error));
    EXPECT(error.empty());
    EXPECT(editor.options().size() == 1);
    EXPECT(editor.findOption("executable") != nullptr);
    EXPECT(editor.findOption("core") == nullptr);
}

TEST_CASE(optionEditorSaveAsPresetKeepsSourceAndAssignsFreshUuids)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-option-editor"};
    const fs::path directory {tempDirectory.path()};
    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    const std::string sourceUuid {"11111111-1111-4111-8111-111111111111"};
    const std::string source {sourcePreset()};
    std::string error;
    EXPECT(store.createUserPreset(
        ProfilePresets::UserPreset {sourceUuid, "Source", "nes", "RetroArch", source}, error));

    LaunchPresets::PresetEditor editor;
    EXPECT(editor.load(testOptions(), "nes", sourceUuid, "Source", "RetroArch", source, error));
    EXPECT(editor.setSwitch("retroarch.video_threaded", false, error));

    std::string firstUuid;
    EXPECT(editor.saveAsPreset(store, "Saved One", firstUuid, error));
    EXPECT(error.empty());
    EXPECT(ProfileSession::isUuidV4(firstUuid));
    EXPECT(firstUuid != sourceUuid);

    ProfilePresets::UserPreset saved;
    bool found {false};
    EXPECT(store.getUserPreset(firstUuid, saved, found, error));
    EXPECT(found);
    EXPECT(saved.name == "Saved One");
    EXPECT(saved.system == "nes");
    EXPECT(saved.launcherLabel == "RetroArch");
    EXPECT(saved.optionSetJson.find("\"template\":\"nes-retroarch\"") != std::string::npos);
    EXPECT(saved.optionSetJson.find("\"core\":\"fceumm\"") != std::string::npos);
    EXPECT(saved.optionSetJson.find("\"retroarch.video_threaded\":\"false\"") != std::string::npos);
    EXPECT(saved.optionSetJson.find("\"uuid\":\"" + firstUuid + "\"") != std::string::npos);
    EXPECT(saved.optionSetJson.find("\"origin\":\"user\"") != std::string::npos);

    // The source user preset was not mutated by editing or saving.
    ProfilePresets::UserPreset sourceRead;
    EXPECT(store.getUserPreset(sourceUuid, sourceRead, found, error));
    EXPECT(found);
    EXPECT(sourceRead.optionSetJson == source);
    EXPECT(editor.sourceOptionSetJson() == source);

    // Saving an equivalent copy again still creates a distinct UUID.
    std::string secondUuid;
    EXPECT(editor.saveAsPreset(store, "Saved Two", secondUuid, error));
    EXPECT(ProfileSession::isUuidV4(secondUuid));
    EXPECT(secondUuid != firstUuid);
    EXPECT(secondUuid != sourceUuid);
    ProfilePresets::UserPreset second;
    EXPECT(store.getUserPreset(secondUuid, second, found, error));
    EXPECT(found);
    EXPECT(second.optionSetJson.find("\"uuid\":\"" + secondUuid + "\"") != std::string::npos);

    std::vector<ProfilePresets::UserPreset> presets;
    EXPECT(store.listUserPresets("nes", presets, error));
    EXPECT(presets.size() == 3);
}

TEST_CASE(optionEditorPermissionMatrixBlocksKidAndKiosk)
{
    using OptionEditor::editingAllowed;
    EXPECT(editingAllowed(false, {ProfileRbac::Role::User, false}));
    EXPECT(editingAllowed(false, {ProfileRbac::Role::Admin, false}));
    EXPECT(!editingAllowed(true, {ProfileRbac::Role::User, false}));
    EXPECT(!editingAllowed(true, {ProfileRbac::Role::Admin, false}));
    EXPECT(!editingAllowed(false, {ProfileRbac::Role::User, true}));
    EXPECT(!editingAllowed(false, {ProfileRbac::Role::Admin, true}));
    EXPECT(!editingAllowed(false, {ProfileRbac::Role::Guest, false}));
}

TEST_CASE(optionEditorLoadRejectsMalformedDocumentsAndPresets)
{
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourcePreset()};
    EXPECT(editor.load(testOptions(), "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(error.empty());

    Configurator::OptionsDocument wrongSystem {testOptions()};
    wrongSystem.system = "snes";
    EXPECT(!editor.load(wrongSystem, "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(error.find("names system") != std::string::npos);
    EXPECT(editor.findOption("core") != nullptr);
    EXPECT(editor.sourceOptionSetJson() == source);

    Configurator::OptionsDocument wrongTemplate {testOptions()};
    wrongTemplate.templateId = "other";
    EXPECT(!editor.load(wrongTemplate, "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(error.find("names template") != std::string::npos);

    EXPECT(!editor.load(testOptions(), "nes", "source-uuid", "Source", "RetroArch", "not json",
                        error));
    EXPECT(!error.empty());
    EXPECT(!editor.load(
        testOptions(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"wrong","version":1,"uuid":"u","name":"n","origin":"user","template":"nes-retroarch","selection":{}})",
        error));
    EXPECT(error.find("schema") != std::string::npos);
    EXPECT(!editor.load(
        testOptions(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{}})", error));
    EXPECT(!error.empty());
    EXPECT(!editor.load(
        testOptions(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropod.preset","version":2,"uuid":"u","name":"n","origin":"user","template":"nes-retroarch","selection":{}})",
        error));
    EXPECT(error.find("version") != std::string::npos);
    EXPECT(editor.findOption("core") != nullptr);
    EXPECT(editor.optionSetJson().find("\"schema\":\"nitropod.preset\"") != std::string::npos);
}

TEST_CASE(optionEditorSetValueAndSaveAsPresetRejectInvalidInput)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-option-editor"};
    const fs::path directory {tempDirectory.path()};
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourcePreset()};
    EXPECT(editor.load(testOptions(), "nes", "source-uuid", "Source", "RetroArch", source, error));

    EXPECT(!editor.setChoice("core", "does-not-exist", error));
    EXPECT(error.find("does not allow") != std::string::npos);
    EXPECT(editor.setChoice("core", "fceumm", error));
    EXPECT(!editor.setSwitch("missing-option", true, error));
    EXPECT(error.find("unknown option") != std::string::npos);
    EXPECT(!editor.setChoice("missing-option", "x", error));
    EXPECT(error.find("unknown option") != std::string::npos);
    EXPECT(!editor.setValue("retroarch.video_threaded", std::nullopt, error));
    EXPECT(error.find("does not allow") != std::string::npos);
    EXPECT(!editor.setValue("retroarch.video_threaded", "yes", error));
    EXPECT(error.find("does not allow") != std::string::npos);

    ProfileDatabase database {(directory / "profile.db").string()};
    EXPECT(database.isResolved());
    if (!database.isResolved())
        return;
    ProfilePresets::Store store {database};
    std::string uuid;
    EXPECT(!editor.saveAsPreset(store, "", uuid, error));
    EXPECT(error.find("name is required") != std::string::npos);
    EXPECT(!editor.saveAsPreset(store, "   ", uuid, error));
    EXPECT(error.find("name is required") != std::string::npos);
    EXPECT(uuid.empty());

    // A broken/unavailable database rejects the save with a message and no UUID.
    ProfileDatabase brokenDatabase {(directory / "missing.db").string(),
                                    ProfileDatabase::OpenMode::readOnly};
    EXPECT(!brokenDatabase.isResolved());
    ProfilePresets::Store brokenStore {brokenDatabase};
    EXPECT(!editor.saveAsPreset(brokenStore, "Name", uuid, error));
    EXPECT(!error.empty());
    EXPECT(uuid.empty());
}
