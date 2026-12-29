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
#include "profiles/LaunchExecution.h"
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
        threaded.group = {"Video"};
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
        genie.group = {"Core Options", "Cheats"};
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
        EXPECT(genie->group == (std::vector<std::string> {"Core Options", "Cheats"}));
    }
    const LaunchPresets::EditorOption* threaded {editor.findOption("retroarch.video_threaded")};
    EXPECT(threaded != nullptr && threaded->group == (std::vector<std::string> {"Video"}));
    const LaunchPresets::EditorOption* core {editor.findOption("core")};
    EXPECT(core != nullptr && core->group.empty());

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

TEST_CASE(optionEditorComparesCanonicalSelectionWithOpenedPreset)
{
    Configurator::OptionsDocument options {testOptions()};
    options.templates = {{"nes-retroarch", "RetroArch"}, {"nes-standalone", "Standalone"}};
    std::string error;

    // JSON key order does not matter: the sparse selection is compared as a canonical map.
    LaunchPresets::PresetEditor editor;
    const std::string reorderedSource {
        R"({"schema":"nitropod.preset","version":1,"uuid":"source-uuid","name":"Source","origin":"device","template":"nes-retroarch","selection":{"retroarch.video_threaded":"true","core":"fceumm"}})"};
    EXPECT(
        editor.load(options, "nes", "source-uuid", "Source", "RetroArch", reorderedSource, error));
    EXPECT(error.empty());
    EXPECT(!editor.isEditedFromOpened());
    EXPECT(editor.setChoice("core", "nestopia", error));
    EXPECT(editor.isEditedFromOpened());
    EXPECT(editor.setChoice("core", "fceumm", error));
    EXPECT(!editor.isEditedFromOpened());

    // Per-row reset returns to the opened selection when the source omitted the value.
    LaunchPresets::PresetEditor resetEditor;
    const std::string withoutCore {
        R"({"schema":"nitropod.preset","version":1,"uuid":"source-uuid","name":"Source","origin":"device","template":"nes-retroarch","selection":{"retroarch.video_threaded":"true"}})"};
    EXPECT(
        resetEditor.load(options, "nes", "source-uuid", "Source", "RetroArch", withoutCore, error));
    EXPECT(!resetEditor.isEditedFromOpened());
    EXPECT(resetEditor.setChoice("core", "nestopia", error));
    EXPECT(resetEditor.isEditedFromOpened());
    EXPECT(resetEditor.resetValue("core", error));
    EXPECT(!resetEditor.isEditedFromOpened());

    // Switching template away and back is unedited only when the restored selection matches.
    LaunchPresets::PresetEditor templateEditor;
    const std::string emptySelection {
        R"({"schema":"nitropod.preset","version":1,"uuid":"source-uuid","name":"Source","origin":"device","template":"nes-retroarch","selection":{}})"};
    EXPECT(templateEditor.load(options, "nes", "source-uuid", "Source", "RetroArch", emptySelection,
                               error));
    EXPECT(!templateEditor.isEditedFromOpened());
    EXPECT(templateEditor.setTemplate("nes-standalone", error));
    EXPECT(templateEditor.isEditedFromOpened());
    EXPECT(templateEditor.setTemplate("nes-retroarch", error));
    EXPECT(!templateEditor.isEditedFromOpened());

    // An ad-hoc editor is compared with the ad-hoc configuration it opened with.
    LaunchPresets::PresetEditor adHocEditor;
    const std::string adHocJson {
        R"({"schema":"nitropod.preset","version":1,"uuid":"source-uuid","name":"Source","origin":"user","template":"nes-retroarch","selection":{"core":"nestopia","retroarch.video_threaded":"false"}})"};
    EXPECT(
        adHocEditor.load(options, "nes", "source-uuid", "Source", "RetroArch", adHocJson, error));
    EXPECT(!adHocEditor.isEditedFromOpened());
    EXPECT(adHocEditor.setSwitch("retroarch.video_threaded", true, error));
    EXPECT(adHocEditor.isEditedFromOpened());
    EXPECT(adHocEditor.setSwitch("retroarch.video_threaded", false, error));
    EXPECT(!adHocEditor.isEditedFromOpened());

    // A repair that changes the selection counts as edited; an unchanged repair does not.
    LaunchPresets::PresetEditor repairEditor;
    EXPECT(repairEditor.load(options, "nes", "source-uuid", "Source", "RetroArch", sourcePreset(),
                             error));
    Configurator::Preset repaired;
    repaired.templateId = "nes-retroarch";
    repaired.selection = {{"core", "nestopia"}, {"retroarch.video_threaded", "true"}};
    EXPECT(repairEditor.applyRepairedPreset(repaired, error));
    EXPECT(error.empty());
    EXPECT(repairEditor.isEditedFromOpened());
    repaired.selection = {{"core", "fceumm"}, {"retroarch.video_threaded", "true"}};
    EXPECT(repairEditor.applyRepairedPreset(repaired, error));
    EXPECT(error.empty());
    EXPECT(!repairEditor.isEditedFromOpened());
}

TEST_CASE(optionEditorLaunchModePreservesAdHocWithoutEditedFlag)
{
    const LaunchPresets::EditorLaunchMode sourceUnedited {
        LaunchPresets::editorLaunchMode(false, false)};
    EXPECT(!sourceUnedited.adHoc);
    EXPECT(!sourceUnedited.editedAdHoc);
    const LaunchPresets::EditorLaunchMode sourceEdited {
        LaunchPresets::editorLaunchMode(false, true)};
    EXPECT(sourceEdited.adHoc);
    EXPECT(sourceEdited.editedAdHoc);
    const LaunchPresets::EditorLaunchMode adHocUnedited {
        LaunchPresets::editorLaunchMode(true, false)};
    EXPECT(adHocUnedited.adHoc);
    EXPECT(!adHocUnedited.editedAdHoc);
    const LaunchPresets::EditorLaunchMode adHocEdited {LaunchPresets::editorLaunchMode(true, true)};
    EXPECT(adHocEdited.adHoc);
    EXPECT(adHocEdited.editedAdHoc);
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

TEST_CASE(optionEditorRepairMergesValidationProblemsAndAppliesRepairedPreset)
{
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourcePreset()};
    EXPECT(editor.load(testOptions(), "nes", "source-uuid", "Source", "RetroArch", source, error));

    Configurator::Problem removed;
    removed.path = "config.removed_flag";
    removed.kind = Configurator::ProblemKind::RemovedOption;
    removed.valueSet = true;
    removed.value = "true";
    removed.hasFix = true;
    removed.fix.kind = Configurator::ProblemFix::Kind::Drop;
    Configurator::Problem reset;
    reset.path = "retroarch.video_threaded";
    reset.kind = Configurator::ProblemKind::ValueNotAllowed;
    reset.valueSet = true;
    reset.value = "maybe";
    reset.hasFix = true;
    reset.fix.kind = Configurator::ProblemFix::Kind::Reset;
    reset.fix.toSet = true;
    reset.fix.to = "true";
    Configurator::Problem rule;
    rule.path = "fceumm.game_genie";
    rule.kind = Configurator::ProblemKind::RuleViolated;
    rule.rule = "game_genie_rom_required";
    rule.paths = {"fceumm.game_genie", "systemfiles.gamegenie"};

    const std::vector<Configurator::Problem> problems {removed, reset, rule};
    editor.applyValidationProblems(problems);
    editor.applyValidationProblems(problems);
    EXPECT(editor.unmatchedProblems().size() == 1);
    if (editor.unmatchedProblems().size() == 1) {
        EXPECT(editor.unmatchedProblems()[0].path == "config.removed_flag");
        EXPECT(editor.unmatchedProblems()[0].kind == Configurator::ProblemKind::RemovedOption);
    }
    const LaunchPresets::EditorOption* threaded {editor.findOption("retroarch.video_threaded")};
    EXPECT(threaded != nullptr && threaded->problems.size() == 1);
    if (threaded != nullptr && threaded->problems.size() == 1) {
        EXPECT(threaded->problems[0].kind == Configurator::ProblemKind::ValueNotAllowed);
        EXPECT(threaded->problems[0].message == "value-not-allowed");
        EXPECT(threaded->problems[0].hasFix &&
               threaded->problems[0].fix.kind == Configurator::ProblemFix::Kind::Reset);
    }
    const LaunchPresets::EditorOption* genie {editor.findOption("fceumm.game_genie")};
    EXPECT(genie != nullptr && genie->problems.size() == 1);
    if (genie != nullptr && genie->problems.size() == 1) {
        EXPECT(genie->problems[0].kind == Configurator::ProblemKind::RuleViolated);
        EXPECT(genie->problems[0].rule.has_value() &&
               *genie->problems[0].rule == "game_genie_rom_required");
    }

    Configurator::Preset repaired;
    repaired.uuid = "source-uuid";
    repaired.name = "Source";
    repaired.origin = Configurator::PresetOrigin::User;
    repaired.templateId = "nes-retroarch";
    repaired.selection = {{"core", "fceumm"}};
    EXPECT(editor.applyRepairedPreset(repaired, error));
    EXPECT(error.empty());
    EXPECT(editor.optionSetJson().find("\"config.removed_flag\"") == std::string::npos);
    EXPECT(editor.optionSetJson().find("\"retroarch.video_threaded\"") == std::string::npos);
    EXPECT(editor.optionSetJson().find("\"core\":\"fceumm\"") != std::string::npos);

    Configurator::Preset wrongTemplate {repaired};
    wrongTemplate.templateId = "other-template";
    EXPECT(!editor.applyRepairedPreset(wrongTemplate, error));
    EXPECT(error.find("names template") != std::string::npos);

    EXPECT(editor.applyOptions(testOptions(), error));
    EXPECT(editor.unmatchedProblems().empty());
}

TEST_CASE(optionEditorRepairUpdatesExistingUserPresetAndRejectsMissingSource)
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
        ProfilePresets::UserPreset {sourceUuid, "Legacy", "nes", "RetroArch", source}, error));

    LaunchPresets::PresetEditor editor;
    EXPECT(editor.load(testOptions(), "nes", sourceUuid, "Legacy", "RetroArch", source, error));
    Configurator::Preset repaired;
    repaired.uuid = sourceUuid;
    repaired.name = "Legacy";
    repaired.templateId = "nes-retroarch";
    repaired.selection = {{"core", "nestopia"}};
    EXPECT(editor.applyRepairedPreset(repaired, error));
    EXPECT(editor.updateUserPreset(store, error));
    EXPECT(error.empty());

    ProfilePresets::UserPreset updated;
    bool found {false};
    EXPECT(store.getUserPreset(sourceUuid, updated, found, error));
    EXPECT(found);
    EXPECT(updated.name == "Legacy");
    EXPECT(updated.system == "nes");
    EXPECT(updated.launcherLabel == "RetroArch");
    EXPECT(updated.optionSetJson.find("\"uuid\":\"" + sourceUuid + "\"") != std::string::npos);
    EXPECT(updated.optionSetJson.find("\"name\":\"Legacy\"") != std::string::npos);
    EXPECT(updated.optionSetJson.find("\"origin\":\"user\"") != std::string::npos);
    EXPECT(updated.optionSetJson.find("\"aliases\"") == std::string::npos);
    EXPECT(updated.optionSetJson.find("\"core\":\"nestopia\"") != std::string::npos);
    Configurator::Preset updatedPreset;
    Configurator::Error parseError;
    EXPECT(Configurator::parsePresetText(updated.optionSetJson, updatedPreset, parseError));
    EXPECT(updatedPreset.templateId == "nes-retroarch");
    EXPECT(updatedPreset.selection.size() == 1);
    const auto updatedCore {updatedPreset.selection.find("core")};
    EXPECT(updatedCore != updatedPreset.selection.end() && updatedCore->second == "nestopia");

    const std::string missingUuid {"22222222-2222-4222-8222-222222222222"};
    LaunchPresets::PresetEditor missingEditor;
    EXPECT(missingEditor.load(testOptions(), "nes", missingUuid, "Missing", "RetroArch", source,
                              error));
    EXPECT(!missingEditor.updateUserPreset(store, error));
    EXPECT(error.find("does not exist") != std::string::npos);
}

TEST_CASE(presetNamesTrimValidateAndBuildCloneDefaults)
{
    std::string name;
    std::string error {"stale"};
    EXPECT(LaunchPresets::normalizePresetName("  fceumm  ", name, error));
    EXPECT(error.empty());
    EXPECT(name == "fceumm");
    EXPECT(!LaunchPresets::normalizePresetName("", name, error));
    EXPECT(error.find("name is required") != std::string::npos);
    error = "stale";
    EXPECT(!LaunchPresets::normalizePresetName(" \t ", name, error));
    EXPECT(error.find("name is required") != std::string::npos);
    EXPECT(LaunchPresets::defaultClonePresetName(" fceumm ") == "fceumm [copy]");
    EXPECT(LaunchPresets::defaultClonePresetName("fceumm [copy]") == "fceumm [copy] [copy]");
    EXPECT(LaunchPresets::defaultClonePresetName("").empty());
    EXPECT(LaunchPresets::defaultClonePresetName("   ").empty());

    LaunchPresets::PresetEditor editor;
    EXPECT(
        editor.load(testOptions(), "nes", "source-uuid", "", "RetroArch", sourcePreset(), error));
    EXPECT(editor.sourcePresetName().empty());
    EXPECT(editor.preset().name == "Source");
}

TEST_CASE(optionEditorSavesStrictlySparseNitropodPresetDocument)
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
    // Unset the explicit threaded-video value so only the explicit core value remains.
    EXPECT(editor.resetValue("retroarch.video_threaded", error));
    std::string savedUuid;
    EXPECT(editor.saveAsPreset(store, "Sparse", savedUuid, error));
    EXPECT(error.empty());

    ProfilePresets::UserPreset saved;
    bool found {false};
    EXPECT(store.getUserPreset(savedUuid, saved, found, error));
    EXPECT(found);
    Configurator::Preset parsed;
    Configurator::Error parseError;
    EXPECT(Configurator::parsePresetText(saved.optionSetJson, parsed, parseError));
    EXPECT(parsed.templateId == "nes-retroarch");
    EXPECT(parsed.selection.size() == 1);
    const auto core {parsed.selection.find("core")};
    EXPECT(core != parsed.selection.end() && core->second == "fceumm");
    EXPECT(saved.optionSetJson.find("retroarch.video_threaded") == std::string::npos);
    EXPECT(saved.optionSetJson.find("fceumm.game_genie") == std::string::npos);
    EXPECT(saved.optionSetJson.find("\"default\"") == std::string::npos);
    EXPECT(saved.optionSetJson ==
           "{\"schema\":\"nitropod.preset\",\"version\":1,\"uuid\":\"" + savedUuid +
               "\",\"name\":\"Sparse\",\"origin\":\"user\",\"template\":\"nes-retroarch\","
               "\"selection\":{\"core\":\"fceumm\"}}");
}
