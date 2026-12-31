//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiGraphicsSettings.cpp
//
//  Graphics settings screen.
//

#include "guis/GuiGraphicsSettings.h"

#include "Window.h"
#include "components/OptionListComponent.h"
#include "components/TextComponent.h"
#include "display/DisplayManager.h"
#include "guis/GuiDisplayConfirmation.h"
#include "guis/GuiMsgBox.h"
#include "profiles/ProfileRbac.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"
#include "utils/StringUtil.h"

#include <glm/vec2.hpp>

GuiGraphicsSettings::GuiGraphicsSettings()
    : GuiSettings {_("GRAPHICS SETTINGS")}
{
    DisplayManager& manager {DisplayManager::getInstance()};
    const std::shared_ptr<const DisplaySnapshot> snapshot {manager.getSnapshot()};
    if (snapshot != nullptr) {
        mLastError = snapshot->lastError;
        mErrorSequence = snapshot->errorSequence;
        mOutputs = DisplaySettings::outputs(*snapshot);
        const DisplaySettings::Selection selection {
            DisplaySettings::initialSelection(*snapshot, mOutputs)};
        mSelectedOutput = selection.output;
        mSelectedMode = selection.mode;
    }
    mSequence = manager.getSequence();
    rebuild();
}

void GuiGraphicsSettings::update(int deltaTime)
{
    GuiSettings::update(deltaTime);

    DisplayManager& manager {DisplayManager::getInstance()};
    const std::shared_ptr<const DisplaySnapshot> snapshot {manager.getSnapshot()};
    if (snapshot == nullptr)
        return;

    if (snapshot->errorSequence != mErrorSequence) {
        mErrorSequence = snapshot->errorSequence;
        mLastError = snapshot->lastError;
        if (!mLastError.empty())
            mWindow->pushGui(new GuiMsgBox(Utils::String::toUpper(mLastError)));
    }

    const std::uint64_t sequence {manager.getSequence()};
    if (sequence == mSequence)
        return;
    mSequence = sequence;

    if (mResyncSelection && !snapshot->pending.has_value()) {
        const std::vector<DisplaySettings::OutputOption> options {
            DisplaySettings::outputs(*snapshot)};
        const DisplaySettings::Selection selection {
            DisplaySettings::initialSelection(*snapshot, options)};
        mSelectedOutput = selection.output;
        mSelectedMode = selection.mode;
        mResyncSelection = false;
    }
    rebuild();
}

void GuiGraphicsSettings::addMessageRow(const std::string& text)
{
    ComponentListRow row;
    auto label {std::make_shared<TextComponent>(text, Font::get(FONT_SIZE_MEDIUM),
                                                mMenuColorSecondary, ALIGN_LEFT)};
    label->setEnabled(false);
    row.addElement(label, true);
    getMenu().addRow(row, false, false);
}

bool GuiGraphicsSettings::prepareSnapshot(const DisplaySnapshot* snapshot)
{
    if (snapshot == nullptr || !snapshot->available) {
        addMessageRow(_("DISPLAY SETTINGS ARE NOT AVAILABLE"));
        if (snapshot != nullptr && !snapshot->lastError.empty())
            addMessageRow(Utils::String::toUpper(snapshot->lastError));
        return false;
    }
    if (snapshot->problem.has_value() && !snapshot->problem->empty()) {
        addMessageRow(_("DISPLAY SETTINGS ARE UNAVAILABLE"));
        addMessageRow(Utils::String::toUpper(*snapshot->problem));
        return false;
    }

    mOutputs = DisplaySettings::outputs(*snapshot);
    if (mOutputs.empty()) {
        addMessageRow(_("NO CONNECTED DISPLAY OUTPUTS"));
        return false;
    }

    if (DisplaySettings::findOutput(mOutputs, mSelectedOutput) == nullptr) {
        const DisplaySettings::Selection selection {
            DisplaySettings::initialSelection(*snapshot, mOutputs)};
        mSelectedOutput = selection.output;
        mSelectedMode = selection.mode;
    }
    else {
        const DisplaySettings::OutputOption* output {
            DisplaySettings::findOutput(mOutputs, mSelectedOutput)};
        mSelectedMode = DisplaySettings::selectedMode(*output, mSelectedMode);
    }
    return true;
}

void GuiGraphicsSettings::rebuild()
{
    DisplayManager& manager {DisplayManager::getInstance()};
    const std::shared_ptr<const DisplaySnapshot> snapshot {manager.getSnapshot()};

    getMenu().clearRows();
    mModeSelector.reset();
    if (!prepareSnapshot(snapshot.get())) {
        getMenu().refreshSize();
        return;
    }

    const ProfileRbac::State rbac {ProfileRbac::current()};
    const bool editable {DisplaySettings::canEdit(rbac)};

    auto outputSelector {std::make_shared<OptionListComponent<std::string>>(_("OUTPUT"), false)};
    mRebuilding = true;
    for (const DisplaySettings::OutputOption& output : mOutputs)
        outputSelector->add(output.name, output.name, output.name == mSelectedOutput);
    if (outputSelector->getSelectedObjects().empty() && outputSelector->getNumEntries() > 0)
        outputSelector->selectEntry(0);
    mRebuilding = false;

    auto modeSelector {std::make_shared<OptionListComponent<std::string>>(_("MODE"), false)};
    const DisplaySettings::OutputOption* selectedOutput {
        DisplaySettings::findOutput(mOutputs, mSelectedOutput)};
    fillModeSelector(*modeSelector, *selectedOutput, mSelectedMode);
    mModeSelector = modeSelector;

    if (!editable) {
        outputSelector->setEnabled(false);
        outputSelector->setOpacity(DISABLED_OPACITY);
        modeSelector->setEnabled(false);
        modeSelector->setOpacity(DISABLED_OPACITY);
    }
    else {
        outputSelector->setCallback([this, modeSelector](const std::string& outputName) {
            if (mRebuilding)
                return;
            mSelectedOutput = outputName;
            const DisplaySettings::OutputOption* output {
                DisplaySettings::findOutput(mOutputs, outputName)};
            if (output == nullptr)
                return;
            mSelectedMode = DisplaySettings::selectedMode(*output, mSelectedMode);
            fillModeSelector(*modeSelector, *output, mSelectedMode);
        });
        modeSelector->setCallback([this](const std::string& modeId) {
            if (mRebuilding)
                return;
            mSelectedMode = modeId;
        });
    }

    auto addSelectorRow = [this](const std::string& label,
                                 const std::shared_ptr<GuiComponent>& selector) {
        ComponentListRow row;
        row.addElement(std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                       mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
                                                       glm::ivec2 {0, 0}),
                       true);
        row.addElement(selector, false);
        getMenu().addRow(row, false, false);
    };

    addSelectorRow(_("OUTPUT"), outputSelector);
    addSelectorRow(_("MODE"), modeSelector);

    if (editable) {
        const bool canApply {
            DisplaySettings::canApply(rbac, *snapshot, mSelectedOutput, mSelectedMode)};
        ComponentListRow applyRow;
        auto applyText {std::make_shared<TextComponent>(
            _("APPLY"), Font::get(FONT_SIZE_MEDIUM),
            canApply ? mMenuColorPrimary : mMenuColorSecondary, ALIGN_LEFT)};
        if (canApply) {
            applyText->setSelectable(true);
            applyRow.makeAcceptInputHandler([this] { applySelection(); });
        }
        else {
            applyText->setEnabled(false);
            applyText->setOpacity(DISABLED_OPACITY);
        }
        applyRow.addElement(applyText, true);
        getMenu().addRow(applyRow, false, false);
    }
    getMenu().refreshSize();
}

void GuiGraphicsSettings::applySelection()
{
    DisplayManager& manager {DisplayManager::getInstance()};
    const std::shared_ptr<const DisplaySnapshot> snapshot {manager.getSnapshot()};
    if (snapshot == nullptr || snapshot->pending.has_value())
        return;
    const ProfileRbac::State rbac {ProfileRbac::current()};
    if (!DisplaySettings::canApply(rbac, *snapshot, mSelectedOutput, mSelectedMode))
        return;

    manager.apply(mSelectedOutput, mSelectedMode);
    mResyncSelection = true;
    mWindow->pushGui(new GuiDisplayConfirmation([this] { mResyncSelection = true; }));
}

void GuiGraphicsSettings::fillModeSelector(OptionListComponent<std::string>& selector,
                                           const DisplaySettings::OutputOption& output,
                                           const std::string& selectedMode)
{
    const bool previousRebuilding {mRebuilding};
    mRebuilding = true;
    selector.clearEntries();
    for (const DisplaySettings::ModeOption& mode : output.modes)
        selector.add(mode.label, mode.id, mode.id == selectedMode);
    if (selector.getSelectedObjects().empty() && selector.getNumEntries() > 0)
        selector.selectEntry(0);
    mRebuilding = previousRebuilding;
}
