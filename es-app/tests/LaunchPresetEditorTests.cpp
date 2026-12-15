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
            "core", Configurator::Value {Configurator::ValueKind::String, false, "fceumm", 0,
                                         0.0}};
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

    fs::path makeTempDirectory()
    {
        static int counter {0};
        const fs::path path {fs::temp_directory_path() /
                             ("es-de-option-editor-" + std::to_string(++counter))};
        std::error_code ignored;
        fs::remove_all(path, ignored);
        fs::create_directories(path);
        return path;
    }
} // namespace

TEST_CASE(optionEditorVisibleWhenAndUnavailableRules)
{
    LaunchPresets::PresetEditor editor;
    std::string error;
    const std::string source {sourceOptionSet()};
    EXPECT(editor.load(testDescriptor(), "nes", "source-uuid", "Source", "RetroArch", source,
                       error));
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
    const fs::path directory {makeTempDirectory()};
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
