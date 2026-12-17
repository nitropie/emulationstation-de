//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  LaunchPresetEditorTests.cpp
//
//  Test cases for the option-editor model: visibleWhen visibility, unavailable options,
//  editing a copy without mutating the source, Save as preset with a fresh UUID even for
//  equivalent presets, and the kid/kiosk entry permission matrix.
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

    Configurator::OptionDescriptor testDescriptor()
    {
        Configurator::OptionDescriptor descriptor;
        descriptor.schema = "nitropie.configurator.options";
        descriptor.version = 1;
        descriptor.system = "nes";
        descriptor.components = {{"retroarch", 1}, {"fceumm", 1}};

        Configurator::DescriptorOption core;
        core.id = "core";
        core.component = "retroarch";
        core.type = Configurator::OptionType::Enum;
        core.label = "Core";
        core.defaultValue.kind = Configurator::ValueKind::String;
        core.defaultValue.text = "fceumm";
        core.values = {"fceumm", "nestopia"};
        core.availability = {true, ""};
        descriptor.options.push_back(core);

        Configurator::DescriptorOption threaded;
        threaded.id = "retroarch.video_threaded";
        threaded.component = "retroarch";
        threaded.type = Configurator::OptionType::Bool;
        threaded.label = "Threaded video";
        threaded.defaultValue.kind = Configurator::ValueKind::Bool;
        threaded.defaultValue.boolean = true;
        threaded.availability = {true, ""};
        descriptor.options.push_back(threaded);

        Configurator::DescriptorOption genie;
        genie.id = "fceumm.game_genie";
        genie.component = "fceumm";
        genie.type = Configurator::OptionType::Bool;
        genie.label = "Lock-on Game Genie";
        genie.defaultValue.kind = Configurator::ValueKind::Bool;
        genie.defaultValue.boolean = false;
        genie.visibleWhen = Configurator::VisibleWhen {
            "core", Configurator::Value {Configurator::ValueKind::String, false, "fceumm", 0, 0.0}};
        genie.availability = {false, "gamegenie.nes not installed"};
        descriptor.options.push_back(genie);
        return descriptor;
    }

    std::string sourceOptionSet()
    {
        return R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{)"
               R"("fceumm":{"version":1,"values":{"fceumm.game_genie":false}},)"
               R"("retroarch":{"version":1,"values":{"core":"fceumm","retroarch.video_threaded":true}}}})";
    }

} // namespace

TEST_CASE(optionEditorVisibleWhenAndUnavailableRules)
{
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourceOptionSet()};
    EXPECT(
        editor.load(testDescriptor(), "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(error.empty());
    EXPECT(editor.sourceOptionSetJson() == source);
    EXPECT(editor.options().size() == 3);

    const LaunchPresets::EditorOption* genie {editor.findOption("fceumm.game_genie")};
    EXPECT(genie != nullptr);
    if (genie != nullptr) {
        EXPECT(genie->visible);
        EXPECT(!genie->available);
        EXPECT(genie->unavailableReason == "gamegenie.nes not installed");
        EXPECT(genie->value.kind == Configurator::ValueKind::Bool && !genie->value.boolean);
    }

    EXPECT(!editor.setBool("fceumm.game_genie", true, error));
    EXPECT(error.find("unavailable") != std::string::npos);
    genie = editor.findOption("fceumm.game_genie");
    EXPECT(genie != nullptr && !genie->value.boolean);

    EXPECT(editor.setEnum("core", "nestopia", error));
    genie = editor.findOption("fceumm.game_genie");
    EXPECT(genie != nullptr && !genie->visible);
    EXPECT(!editor.setBool("fceumm.game_genie", true, error));
    EXPECT(!error.empty());

    EXPECT(editor.setEnum("core", "fceumm", error));
    genie = editor.findOption("fceumm.game_genie");
    EXPECT(genie != nullptr && genie->visible);
    EXPECT(editor.optionSetJson().find("\"core\":\"fceumm\"") != std::string::npos);
    EXPECT(editor.sourceOptionSetJson() == source);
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
    const std::string source {sourceOptionSet()};
    std::string error;
    EXPECT(store.createUserPreset(
        ProfilePresets::UserPreset {sourceUuid, "Source", "nes", "RetroArch", source}, error));

    LaunchPresets::PresetEditor editor;
    EXPECT(editor.load(testDescriptor(), "nes", sourceUuid, "Source", "RetroArch", source, error));
    EXPECT(editor.setBool("retroarch.video_threaded", false, error));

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
    EXPECT(saved.optionSetJson == editor.optionSetJson());
    EXPECT(saved.optionSetJson.find("\"retroarch.video_threaded\":false") != std::string::npos);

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
    EXPECT(second.optionSetJson == saved.optionSetJson);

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

TEST_CASE(optionEditorLoadRejectsMalformedDescriptorsAndOptionSets)
{
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourceOptionSet()};
    EXPECT(
        editor.load(testDescriptor(), "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(error.empty());

    Configurator::OptionDescriptor wrongSystem {testDescriptor()};
    wrongSystem.system = "snes";
    EXPECT(!editor.load(wrongSystem, "nes", "source-uuid", "Source", "RetroArch", source, error));
    EXPECT(error.find("names system") != std::string::npos);
    EXPECT(editor.findOption("core") != nullptr);
    EXPECT(editor.sourceOptionSetJson() == source);

    EXPECT(!editor.load(testDescriptor(), "nes", "source-uuid", "Source", "RetroArch", "not json",
                        error));
    EXPECT(!error.empty());
    EXPECT(!editor.load(testDescriptor(), "nes", "source-uuid", "Source", "RetroArch",
                        R"({"schema":"wrong","version":1,"system":"nes","components":{}})", error));
    EXPECT(!error.empty());
    EXPECT(!editor.load(
        testDescriptor(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{}})", error));
    EXPECT(error.find("no components") != std::string::npos);
    EXPECT(!editor.load(
        testDescriptor(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{}},"retroarch":{"version":1,"values":{}}}})",
        error));
    EXPECT(error.find("duplicate") != std::string::npos);
    EXPECT(!editor.load(
        testDescriptor(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropie.option-set","version":1,"system":"snes","components":{"retroarch":{"version":1,"values":{}}}})",
        error));
    EXPECT(error.find("names system") != std::string::npos);
    EXPECT(!editor.load(
        testDescriptor(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{"core":[]}}}})",
        error));
    EXPECT(error.find("non-scalar") != std::string::npos);

    // A stored value whose scalar type contradicts the descriptor is rejected.
    EXPECT(!editor.load(
        testDescriptor(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{"retroarch.video_threaded":"yes"}}}})",
        error));
    EXPECT(error.find("non-boolean") != std::string::npos);
    EXPECT(!editor.load(
        testDescriptor(), "nes", "source-uuid", "Source", "RetroArch",
        R"({"schema":"nitropie.option-set","version":1,"system":"nes","components":{"retroarch":{"version":1,"values":{"core":7}}}})",
        error));
    EXPECT(error.find("non-string") != std::string::npos);
    EXPECT(editor.findOption("core") != nullptr);
    EXPECT(editor.optionSetJson() == source);
}

TEST_CASE(optionEditorSetValueAndSaveAsPresetRejectInvalidInput)
{
    ProfileDatabaseTestSupport::TempDirectory tempDirectory {"es-de-option-editor"};
    const fs::path directory {tempDirectory.path()};
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourceOptionSet()};
    EXPECT(
        editor.load(testDescriptor(), "nes", "source-uuid", "Source", "RetroArch", source, error));

    EXPECT(!editor.setEnum("core", "does-not-exist", error));
    EXPECT(error.find("does not allow") != std::string::npos);
    EXPECT(editor.setEnum("core", "fceumm", error));
    EXPECT(!editor.setBool("missing-option", true, error));
    EXPECT(error.find("unknown option") != std::string::npos);
    EXPECT(!editor.setEnum("missing-option", "x", error));
    EXPECT(error.find("unknown option") != std::string::npos);

    Configurator::Value wrongType;
    wrongType.kind = Configurator::ValueKind::String;
    wrongType.text = "true";
    EXPECT(!editor.setValue("retroarch.video_threaded", wrongType, error));
    EXPECT(error.find("needs a boolean") != std::string::npos);
    Configurator::Value wrongEnumType;
    wrongEnumType.kind = Configurator::ValueKind::Integer;
    wrongEnumType.integer = 1;
    EXPECT(!editor.setValue("core", wrongEnumType, error));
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
