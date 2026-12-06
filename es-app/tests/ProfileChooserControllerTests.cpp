//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileChooserControllerTests.cpp
//
//  Test cases for the boot chooser focus rules: the four-per-row layout, clamping without
//  wrapping, inert cancel/start/select, the one-shot activation guard, the failure reset and the
//  unusable-model case. These are pure rules, independent of the GUI.
//

#include "TestHarness.h"

#include "profiles/ProfileChooserController.h"
#include "profiles/ProfileChooserModel.h"
#include "profiles/ProfileSession.h"
#include "profiles/ProfileStateFile.h"

#include "ProfileDatabaseTestSupport.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    using Action = ProfileChooser::Controller::Action;
    using Controller = ProfileChooser::Controller;

    constexpr const char* sA {"11111111-1111-4111-8111-111111111111"};
    constexpr const char* sB {"22222222-2222-4222-8222-222222222222"};
    constexpr const char* sC {"33333333-3333-4333-8333-333333333333"};

    void writeFile(const fs::path& path, const std::string& contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << contents;
    }

    // A three-profile catalog in a temporary root. Corrupt metadata makes the model unusable and
    // a valid last-profile file moves the initial highlight.
    struct Fixture {
        fs::path root;
        ProfileSession::Catalog catalog;

        Fixture(const std::string& name, const bool corruptAll, const bool lastIsB)
            : root {fs::temp_directory_path() / ("es-de-chooser-controller-" + name)}
        {
            fs::remove_all(root);
            fs::create_directories(root);
            writeFile(root / "avatars.json",
                      "{\"version\":1,\"default\":\"dog\",\"avatars\":["
                      "{\"id\":\"dog\",\"file\":\"dog.png\",\"label\":\"Dog\"}]}\n");
            if (corruptAll) {
                writeFile(root / "a.db", "{not json");
                writeFile(root / "b.db", "{not json");
                writeFile(root / "c.db", "{not json");
            }
            else {
                EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(root / "a.db", sA, "David"));
                EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(root / "b.db", sB, "Dolly"));
                EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(root / "c.db", sC, "Carol"));
            }
            writeFile(root / "catalog.json",
                      "{\"version\":1,\"default\":\"" + std::string {sA} +
                          "\",\"libraryRoot\":\"" + root.string() +
                          "/library\",\"avatarManifest\":\"" + (root / "avatars.json").string() +
                          "\",\"profiles\":[" + entry(sA, "a.json") + "," + entry(sB, "b.json") +
                          "," + entry(sC, "c.json") + "]}\n");

            if (lastIsB) {
                writeFile(root / "session/last-profile.json",
                          "{\"schema\":\"nitropie.profile-last\",\"version\":1,\"profileId\":\"" +
                              std::string {sB} + "\",\"committedAt\":\"2026-01-01T00:00:00Z\"}\n");
            }

            std::string bytes;
            ProfileState::systemFileOperations().readFile((root / "catalog.json").string(),
                                                          bytes);
            std::string error;
            EXPECT(ProfileSession::readCatalog(bytes, catalog, error));
        }

        ~Fixture() { fs::remove_all(root); }

        std::string entry(const std::string& id, const std::string& metadataFile) const
        {
            const fs::path home {root / "home" / id};
            return "{\"id\":\"" + id + "\",\"metadata\":\"" + (root / metadataFile).string() +
                   "\",\"home\":\"" + home.string() + "\",\"appdata\":\"" +
                   (home / "ES-DE").string() + "\",\"saves\":\"" + (home / "saves").string() +
                   "\",\"xdgConfigHome\":\"" + (home / ".config").string() +
                   "\",\"xdgDataHome\":\"" + (home / ".local/share").string() +
                   "\",\"xdgStateHome\":\"" + (home / ".local/state").string() +
                   "\",\"xdgCacheHome\":\"" + (home / ".cache").string() + "\"}";
        }

        ProfileChooser::Model model() const
        {
            return ProfileChooser::Model::load(catalog, (root / "session").string(), "",
                                               ProfileState::systemFileOperations());
        }
    };

    void expectFocus(Controller& controller, const int expected)
    {
        EXPECT(controller.focus() == expected);
    }

    // A step that must move the focus and a step that must be clamped in place.
    void move(Controller& controller, const Action action, const int expected)
    {
        const Controller::Result result {controller.handle(action)};
        EXPECT(result.handled);
        EXPECT(result.activated == -1);
        expectFocus(controller, expected);
    }

    void clamp(Controller& controller, const Action action, const int expected)
    {
        const Controller::Result result {controller.handle(action)};
        EXPECT(!result.handled);
        EXPECT(result.activated == -1);
        expectFocus(controller, expected);
    }
} // namespace

TEST_CASE(chooser_controller_single_entry)
{
    Controller controller {1, 0};
    EXPECT(controller.count() == 1);
    expectFocus(controller, 0);

    clamp(controller, Action::Left, 0);
    clamp(controller, Action::Right, 0);
    clamp(controller, Action::Up, 0);
    clamp(controller, Action::Down, 0);

    const Controller::Result accepted {controller.handle(Action::Accept)};
    EXPECT(accepted.handled);
    EXPECT(accepted.activated == 0);
}

TEST_CASE(chooser_controller_two_entries)
{
    Controller controller {2, 0};
    move(controller, Action::Right, 1);
    clamp(controller, Action::Right, 1);
    move(controller, Action::Left, 0);
    clamp(controller, Action::Left, 0);
    // One row: the vertical moves stay where they are.
    clamp(controller, Action::Down, 0);
    clamp(controller, Action::Up, 0);
}

TEST_CASE(chooser_controller_five_entries_rows_of_four)
{
    // Row 0: 0 1 2 3, row 1: 4.
    Controller controller {5, 0};
    move(controller, Action::Right, 1);
    move(controller, Action::Right, 2);
    move(controller, Action::Right, 3);
    clamp(controller, Action::Right, 3);
    // Row 1 is shorter, so the column clamps to its last tile.
    move(controller, Action::Down, 4);
    clamp(controller, Action::Down, 4);
    clamp(controller, Action::Left, 4);
    move(controller, Action::Up, 0);

    // Column 2 has no tile in row 1 either.
    move(controller, Action::Right, 1);
    move(controller, Action::Right, 2);
    move(controller, Action::Down, 4);
    move(controller, Action::Up, 0);
    clamp(controller, Action::Up, 0);
}

TEST_CASE(chooser_controller_nine_entries_rows_of_four)
{
    // Row 0: 0 1 2 3, row 1: 4 5 6 7, row 2: 8.
    Controller controller {9, 0};
    move(controller, Action::Right, 1);
    move(controller, Action::Down, 5);
    move(controller, Action::Down, 8);
    clamp(controller, Action::Down, 8);
    move(controller, Action::Up, 4);
    move(controller, Action::Up, 0);
    move(controller, Action::Right, 1);
    move(controller, Action::Right, 2);
    move(controller, Action::Right, 3);
    move(controller, Action::Down, 7);
    clamp(controller, Action::Right, 7);
    move(controller, Action::Up, 3);
    move(controller, Action::Left, 2);
    move(controller, Action::Left, 1);
    move(controller, Action::Left, 0);
    clamp(controller, Action::Left, 0);
}

TEST_CASE(chooser_controller_initial_index_clamps)
{
    EXPECT(Controller(3, -5).focus() == 0);
    EXPECT(Controller(3, 99).focus() == 2);
    EXPECT(Controller(0, 2).focus() == -1);
    EXPECT(Controller(-1, 0).count() == 0);
    EXPECT(Controller(0, 0).activate() == -1);
}

TEST_CASE(chooser_controller_cancel_start_select_are_inert)
{
    Controller controller {3, 1};
    for (const Action action : {Action::Cancel, Action::Start, Action::Select}) {
        const Controller::Result result {controller.handle(action)};
        EXPECT(!result.handled);
        EXPECT(result.activated == -1);
        expectFocus(controller, 1);
        EXPECT(!controller.activated());
    }
    // The rejected actions must not have consumed the one activation either.
    EXPECT(controller.activate() == 1);
}

TEST_CASE(chooser_controller_activate_once_and_in_flight_guard)
{
    Controller controller {3, 1};
    EXPECT(controller.activate() == 1);
    EXPECT(controller.activated());
    EXPECT(controller.activate() == -1);

    // Every action is ignored while the activation is in flight.
    clamp(controller, Action::Left, 1);
    clamp(controller, Action::Right, 1);
    clamp(controller, Action::Up, 1);
    clamp(controller, Action::Down, 1);
    const Controller::Result again {controller.handle(Action::Accept)};
    EXPECT(!again.handled);
    EXPECT(again.activated == -1);
}

TEST_CASE(chooser_controller_failure_resets_the_guard)
{
    Controller controller {2, 0};
    EXPECT(controller.activate() == 0);
    controller.releaseAfterFailure();
    EXPECT(!controller.activated());

    // The user can move and try again after a refused request.
    move(controller, Action::Right, 1);
    const Controller::Result accepted {controller.handle(Action::Accept)};
    EXPECT(accepted.handled);
    EXPECT(accepted.activated == 1);
    EXPECT(controller.activate() == -1);
}

TEST_CASE(chooser_controller_uses_the_model_highlight_and_count)
{
    // David is the default (most recently used), so the carousel starts on index 0
    // even though Dolly was committed last.
    Fixture fixture {"highlight", false, true};
    const ProfileChooser::Model model {fixture.model()};
    EXPECT(model.isUsable());
    EXPECT(model.entries().size() == 3);
    EXPECT(model.highlight() == 0);

    Controller controller {Controller::fromModel(model)};
    EXPECT(controller.count() == 3);
    expectFocus(controller, 0);
    EXPECT(controller.activate() == 0);
}

TEST_CASE(chooser_controller_unusable_model_has_no_selection)
{
    Fixture fixture {"unusable", true, false};
    const ProfileChooser::Model model {fixture.model()};
    EXPECT(!model.isUsable());

    Controller controller {Controller::fromModel(model)};
    EXPECT(controller.count() == 0);
    expectFocus(controller, -1);
    EXPECT(controller.activate() == -1);

    for (const Action action : {Action::Left, Action::Right, Action::Up, Action::Down,
                                Action::Accept, Action::Cancel, Action::Start, Action::Select}) {
        const Controller::Result result {controller.handle(action)};
        EXPECT(!result.handled);
        EXPECT(result.activated == -1);
    }
}

TEST_CASE(chooser_controller_power_row_is_opt_in)
{
    // Without the setting the last-row Down stays inert, exactly as before the power row.
    Controller disabled {3, 2};
    clamp(disabled, Action::Down, 2);
    EXPECT(disabled.powerFocus() == Controller::PowerAction::None);

    Controller enabled {3, 0, true};
    const Controller::Result down {enabled.handle(Action::Down)};
    EXPECT(down.handled);
    EXPECT(down.activated == -1);
    EXPECT(down.activatedPower == Controller::PowerAction::None);
    EXPECT(enabled.powerFocus() == Controller::PowerAction::Shutdown);
    EXPECT(enabled.focus() == 0);

    // Left/right select the other button and clamp at the ends.
    const Controller::Result right {enabled.handle(Action::Right)};
    EXPECT(right.handled);
    EXPECT(enabled.powerFocus() == Controller::PowerAction::Reboot);
    clamp(enabled, Action::Right, 0);
    EXPECT(enabled.powerFocus() == Controller::PowerAction::Reboot);
    const Controller::Result left {enabled.handle(Action::Left)};
    EXPECT(left.handled);
    EXPECT(enabled.powerFocus() == Controller::PowerAction::Shutdown);
    clamp(enabled, Action::Left, 0);
    EXPECT(enabled.powerFocus() == Controller::PowerAction::Shutdown);

    // Down is inert in the power row; Up returns to the remembered profile tile.
    const Controller::Result powerDown {enabled.handle(Action::Down)};
    EXPECT(!powerDown.handled);
    EXPECT(enabled.powerFocus() == Controller::PowerAction::Shutdown);
    const Controller::Result up {enabled.handle(Action::Up)};
    EXPECT(up.handled);
    EXPECT(enabled.powerFocus() == Controller::PowerAction::None);
    expectFocus(enabled, 0);
}

TEST_CASE(chooser_controller_power_row_keeps_the_column_side)
{
    // Columns 0-1 enter on the left button, columns 2-3 on the right one.
    Controller leftColumn {4, 1, true};
    leftColumn.handle(Action::Down);
    EXPECT(leftColumn.powerFocus() == Controller::PowerAction::Shutdown);

    Controller rightColumn {4, 3, true};
    rightColumn.handle(Action::Down);
    EXPECT(rightColumn.powerFocus() == Controller::PowerAction::Reboot);

    // Multi-row: only the last row reaches the power row; the remembered tile is restored.
    Controller grid {9, 4, true};
    move(grid, Action::Down, 8);
    const Controller::Result power {grid.handle(Action::Down)};
    EXPECT(power.handled);
    EXPECT(grid.powerFocus() == Controller::PowerAction::Shutdown);
    const Controller::Result back {grid.handle(Action::Up)};
    EXPECT(back.handled);
    expectFocus(grid, 8);
    EXPECT(grid.powerFocus() == Controller::PowerAction::None);
}

TEST_CASE(chooser_controller_power_accept_and_release)
{
    Controller controller {2, 0, true};
    controller.handle(Action::Down);
    const Controller::Result accepted {controller.handle(Action::Accept)};
    EXPECT(accepted.handled);
    EXPECT(accepted.activated == -1);
    EXPECT(accepted.activatedPower == Controller::PowerAction::Shutdown);
    EXPECT(controller.activated());

    // The confirmation was cancelled: the guard releases and the focus stays on the button.
    controller.releaseAfterFailure();
    EXPECT(!controller.activated());
    EXPECT(controller.powerFocus() == Controller::PowerAction::Shutdown);

    // Cancel/Start/Select stay inert in the power row too.
    for (const Action action : {Action::Cancel, Action::Start, Action::Select}) {
        const Controller::Result result {controller.handle(action)};
        EXPECT(!result.handled);
        EXPECT(result.activatedPower == Controller::PowerAction::None);
    }
}

TEST_CASE(chooser_controller_unusable_model_keeps_the_power_row)
{
    Fixture fixture {"unusable-power", true, false};
    const ProfileChooser::Model model {fixture.model()};
    EXPECT(!model.isUsable());

    Controller controller {Controller::fromModel(model, true)};
    EXPECT(controller.count() == 0);
    EXPECT(controller.focus() == -1);
    EXPECT(controller.powerFocus() == Controller::PowerAction::Shutdown);

    // Up has nowhere to go, but the power action is still available.
    const Controller::Result up {controller.handle(Action::Up)};
    EXPECT(!up.handled);
    EXPECT(controller.powerFocus() == Controller::PowerAction::Shutdown);

    const Controller::Result accepted {controller.handle(Action::Accept)};
    EXPECT(accepted.handled);
    EXPECT(accepted.activatedPower == Controller::PowerAction::Shutdown);
}
