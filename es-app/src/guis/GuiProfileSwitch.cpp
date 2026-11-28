//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileSwitch.cpp
//

#include "guis/GuiProfileSwitch.h"

#include "Window.h"
#include "guis/GuiMenu.h"
#include "guis/GuiMsgBox.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileSwitch.h"
#include "profiles/ProfileSwitchUi.h"
#include "utils/LocalizationUtil.h"

#include <utility>

namespace
{
    constexpr unsigned int sTextColor {0xF5F5F5FF};

    std::string entryName(const ProfileChooser::Entry& entry)
    {
        return entry.resolved ? entry.displayName : _(ProfileChooser::PLACEHOLDER_NAME);
    }
} // namespace

GuiProfileSwitch::GuiProfileSwitch(GuiMenu* parentMenu, ProfileChooser::Model model)
    : GuiSettings(_("SWITCH PROFILE"))
    , mParentMenu {parentMenu}
    , mModel {std::move(model)}
{
    mActiveId = ProfileMode::session().profileId();

    int firstOther {0};
    for (std::size_t index {0}; index < mModel.entries().size(); ++index) {
        if (mModel.entries()[index].id != mActiveId) {
            firstOther = static_cast<int>(index);
            break;
        }
    }

    for (std::size_t index {0}; index < mModel.entries().size(); ++index) {
        const ProfileChooser::Entry& entry {mModel.entries()[index]};
        std::string label {entryName(entry)};
        if (entry.id == mActiveId)
            label += "  " + std::string {_("ACTIVE")};

        ComponentListRow row;
        row.addElement(std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                       sTextColor),
                       true);
        const std::string targetId {entry.id};
        row.makeAcceptInputHandler([this, targetId] { choose(targetId); });
        addRow(row, static_cast<int>(index) == firstOther);
    }
}

void GuiProfileSwitch::choose(const std::string& targetId)
{
    std::vector<std::string> catalogIds;
    catalogIds.reserve(mModel.entries().size());
    for (const ProfileChooser::Entry& entry : mModel.entries())
        catalogIds.push_back(entry.id);

    const ProfileSwitchUi::Decision decision {
        ProfileSwitchUi::decide(targetId, mActiveId, catalogIds)};

    // Deleting the dialog and the menu inside the row's input handler would invalidate the list
    // that is still processing this input. Defer the whole choice to the next frame's update,
    // which runs after the input callback has returned.
    Window* window {mWindow};
    GuiMenu* parentMenu {mParentMenu};
    window->defer([this, window, parentMenu, targetId, decision] {
        delete this;
        delete parentMenu;

        if (decision == ProfileSwitchUi::Decision::Request) {
            std::string error;
            if (!ProfileSwitch::requestSwitch(targetId, error))
                window->pushGui(new GuiMsgBox(ProfileSwitchUi::failureText(error)));
        }
        else if (decision == ProfileSwitchUi::Decision::Invalid) {
            window->pushGui(new GuiMsgBox(ProfileSwitchUi::failureText(
                "the target is not in the profile catalog")));
        }
    });
}
