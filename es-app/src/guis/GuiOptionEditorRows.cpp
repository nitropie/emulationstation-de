//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiOptionEditorRows.cpp
//
//  Row builders, multi-level submenu navigation, footer synchronization, and scene-state
//  formatting for GuiOptionEditor.
//

#include "guis/GuiOptionEditor.h"

#include "components/OptionListComponent.h"
#include "components/SwitchComponent.h"
#include "components/TextComponent.h"
#include "profiles/ConfiguratorClient.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"

#include <utility>

namespace
{
    constexpr float sMarkerGap {8.0f};

    std::string optionValueText(const std::optional<std::string>& value)
    {
        return value.has_value() ? *value : "null";
    }

    std::string choiceKey(const std::optional<std::string>& value)
    {
        return value.has_value() ? "v:" + *value : "null";
    }

    std::optional<std::string> choiceValue(const std::string& key)
    {
        if (key == "null")
            return std::nullopt;
        if (key.rfind("v:", 0) == 0)
            return key.substr(2);
        return std::nullopt;
    }

    std::string optionDisplayLabel(const LaunchPresets::EditorOption& option)
    {
        std::string label {option.label};
        if (option.explicitValue)
            label += " [" + std::string {_("EXPLICIT")} + "]";
        if (!option.available) {
            label += " [" + std::string {_("UNAVAILABLE")};
            if (!option.unavailableReason.empty())
                label += ": " + option.unavailableReason;
            label += "]";
        }
        for (const Configurator::RowProblem& problem : option.problems)
            label += " [" + problem.message + "]";
        return label;
    }
} // namespace

void GuiOptionEditor::syncFooterButtons()
{
    const LaunchPresets::FooterMode nextMode {
        LaunchPresets::footerModeFor(mRepairMode, mActiveGroupPath.empty())};
    if (mFooterMode == nextMode)
        return;
    const bool hadMode {mFooterMode.has_value()};
    mFooterMode = nextMode;
    mMenu.clearButtons();

    if (nextMode == LaunchPresets::FooterMode::rootRepair) {
        mMenu.addButton(_("FIX AUTOMATICALLY"), _("fix automatically"), [this, alive = mAlive] {
            if (alive == nullptr || !*alive || mLoading || mRepairBusy)
                return;
            fixAutomatically();
        });
        mMenu.addButton(_("SAVE"), _("save"), [this, alive = mAlive] {
            if (alive == nullptr || !*alive || mLoading || mRepairBusy || !mRepairFixed)
                return;
            queueAction([this, alive] {
                if (alive != nullptr && *alive && !mLoading && !mRepairBusy && mRepairFixed)
                    confirmSaveRepaired();
            });
        });
    }
    else if (nextMode == LaunchPresets::FooterMode::rootNormal) {
        mMenu.addButton(_("LAUNCH"), _("launch"), [this, alive = mAlive] {
            if (alive == nullptr || !*alive || mLoading)
                return;
            launch();
        });
        mMenu.addButton(_("SAVE AS PRESET"), _("save preset"), [this, alive = mAlive] {
            if (alive == nullptr || !*alive || mLoading)
                return;
            queueAction([this, alive] {
                if (alive != nullptr && *alive && !mLoading)
                    saveAsPreset();
            });
        });
    }

    mMenu.addButton(_("BACK"), _("back"), [this, alive = mAlive] {
        if (alive == nullptr || !*alive)
            return;
        stepBack();
    });
    if (hadMode)
        mMenu.setCursorToList();
}

void GuiOptionEditor::stepBack()
{
    std::string focusKey;
    if (LaunchPresets::popGroupLevel(mActiveGroupPath, mReturnFocusKeys, focusKey)) {
        mMenu.setCursorToList();
        rebuildRows(focusKey);
        return;
    }
    close();
}

void GuiOptionEditor::addStatusRow(const std::string& text, const std::string& key)
{
    ComponentListRow row;
    auto labelText {std::make_shared<TextComponent>(text, Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary, ALIGN_LEFT)};
    labelText->setOpacity(DISABLED_OPACITY);
    labelText->setEnabled(false);
    row.addElement(labelText, true);
    mRows.addRow(row, key);
}

void GuiOptionEditor::addTemplateRow()
{
    ComponentListRow row;
    auto labelText {std::make_shared<TextComponent>(_("TEMPLATE"), Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary, ALIGN_LEFT)};
    labelText->setSelectable(true);
    row.addElement(labelText, true);
    auto list {std::make_shared<OptionListComponent<std::string>>(_("TEMPLATE"), false)};
    bool selected {false};
    for (const Configurator::TemplateInfo& templateInfo : mEditor.templates()) {
        const bool current {templateInfo.id == mEditor.templateId()};
        list->add(templateInfo.label, templateInfo.id, current);
        selected = selected || current;
    }
    if (!selected && !mEditor.templateId().empty())
        list->add(mEditor.templateId(), mEditor.templateId(), true);
    list->setCallback([this, alive = mAlive](const std::string& templateId) {
        if (alive == nullptr || !*alive)
            return;
        changeTemplate(templateId);
    });
    row.addElement(list, false);
    mRows.addRow(row, "template");
}

void GuiOptionEditor::addOptionRow(const LaunchPresets::EditorOption& option)
{
    ComponentListRow row;
    const std::string label {optionDisplayLabel(option)};
    auto labelText {std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary, ALIGN_LEFT)};
    if (option.available)
        labelText->setSelectable(true);
    else
        labelText->setOpacity(DISABLED_OPACITY);
    row.addElement(labelText, true);

    std::shared_ptr<GuiComponent> control;
    if (option.widget == Configurator::RowWidget::Switch) {
        const bool initialState {
            option.value.has_value() ?
                *option.value == option.onLabel :
                (option.defaultValue.has_value() && *option.defaultValue == option.onLabel)};
        auto toggle {std::make_shared<SwitchComponent>(initialState)};
        toggle->setState(initialState);
        toggle->setChangedColor(mMenuColorBlue);
        const std::string optionId {option.id};
        const std::weak_ptr<SwitchComponent> weakToggle {toggle};
        toggle->setCallback([this, alive = mAlive, optionId, weakToggle] {
            if (alive == nullptr || !*alive)
                return;
            if (const auto switchControl = weakToggle.lock()) {
                const bool on {switchControl->getState()};
                applyEdit([this, optionId, on](std::string& error) {
                    return mEditor.setSwitch(optionId, on, error);
                });
            }
        });
        control = toggle;
    }
    else {
        auto list {std::make_shared<OptionListComponent<std::string>>(option.label, false)};
        bool selected {false};
        for (const LaunchPresets::EditorChoice& choice : option.choices) {
            const bool isCurrent {option.value == choice.value};
            list->add(choice.label, choiceKey(choice.value), isCurrent);
            selected = selected || isCurrent;
        }
        if (!selected && option.value.has_value())
            list->add(optionValueText(option.value), choiceKey(option.value), true);
        const std::string optionId {option.id};
        list->setCallback([this, alive = mAlive, optionId](const std::string& key) {
            if (alive == nullptr || !*alive)
                return;
            const std::optional<std::string> value {choiceValue(key)};
            applyEdit([this, optionId, value](std::string& error) {
                return mEditor.setChoice(optionId, value, error);
            });
        });
        control = list;
    }

    if (!option.available) {
        control->setEnabled(false);
        control->setOpacity(DISABLED_OPACITY);
    }
    const std::string optionId {option.id};
    const std::weak_ptr<GuiComponent> weakControl {control};
    row.inputHandler = [this, alive = mAlive, optionId, weakControl](InputConfig* config,
                                                                     Input input) {
        if (alive == nullptr || !*alive)
            return false;
        if (input.value != 0 && config->isMappedTo("y", input)) {
            resetOption(optionId);
            return true;
        }
        if (const auto locked = weakControl.lock())
            return locked->input(config, input);
        return false;
    };
    row.addElement(control, false);
    mRows.addRow(row, "option:" + option.id);
}

void GuiOptionEditor::addOptionRows(const std::vector<std::size_t>& optionIndices)
{
    const auto& options {mEditor.options()};
    for (const std::size_t index : optionIndices)
        addOptionRow(options[index]);
}

void GuiOptionEditor::addSubmenuRow(const LaunchPresets::MenuNode& submenu)
{
    ComponentListRow row;
    auto labelText {std::make_shared<TextComponent>(submenu.label, Font::get(FONT_SIZE_MEDIUM),
                                                    mMenuColorPrimary, ALIGN_LEFT)};
    labelText->setSelectable(true);
    row.addElement(labelText, true);
    if (submenu.problemCount > 0) {
        auto badge {std::make_shared<TextComponent>(
            ViewController::EXCLAMATION_CHAR + " " + std::to_string(submenu.problemCount),
            Font::get(FONT_SIZE_MEDIUM), mMenuColorRed, ALIGN_RIGHT)};
        badge->setSelectable(false);
        row.addElement(badge, false, false);
        auto gap {std::make_shared<GuiComponent>()};
        gap->setSize(sMarkerGap, 0.0f);
        row.addElement(gap, false, false);
    }
    row.addElement(mMenu.makeArrow(), false);
    const std::string submenuKey {submenu.key};
    row.makeAcceptInputHandler([this, alive = mAlive, submenuKey] {
        if (alive == nullptr || !*alive)
            return;
        queueAction([this, alive, submenuKey] {
            if (alive == nullptr || !*alive)
                return;
            LaunchPresets::pushGroupLevel(mActiveGroupPath, mReturnFocusKeys, submenuKey);
            rebuildRows("");
        });
    });
    mRows.addRow(row, LaunchPresets::submenuFocusKey(submenu.key));
}

void GuiOptionEditor::addUnmatchedProblemRows()
{
    for (const Configurator::Problem& problem : mEditor.unmatchedProblems()) {
        const std::string label {problem.path + " [" +
                                 std::string {Configurator::problemKindName(problem.kind)} + "]"};
        addStatusRow(label, "problem:" + problem.path);
    }
}

void GuiOptionEditor::rebuildRows(const std::string& focusKey)
{
    const std::shared_ptr<Font> titleFont {
        Font::get(FONT_SIZE_LARGE * Utils::Localization::sMenuTitleScaleFactor)};
    if (mLoading) {
        syncFooterButtons();
        mMenu.setTitle(_("OPENING OPTION EDITOR"), titleFont);
        mRows.beginRebuild(focusKey);
        addStatusRow(_("LOADING..."), "loading");
        mRows.finishRebuild(*this);
        return;
    }

    const LaunchPresets::MenuNode tree {LaunchPresets::buildOptionMenuTree(mEditor.options())};
    if (!mTemplateSwitching)
        LaunchPresets::reconcileGroupPath(tree, mActiveGroupPath, mReturnFocusKeys);
    const LaunchPresets::MenuNode& activeNode {
        LaunchPresets::nodeAtGroupPath(tree, mActiveGroupPath)};
    syncFooterButtons();

    if (mRepairMode && mRepairBusy)
        mMenu.setTitle(_("REPAIRING..."), titleFont);
    else if (!mRepairMode && mRefreshing)
        mMenu.setTitle(_("UPDATING OPTIONS..."), titleFont);
    else if (!mActiveGroupPath.empty())
        mMenu.setTitle(LaunchPresets::submenuTitle(activeNode, mRepairMode), titleFont);
    else
        mMenu.setTitle(mRepairMode ? _("REPAIR OPTIONS") : _("LAUNCH OPTIONS"), titleFont);

    mRows.beginRebuild(focusKey);
    const bool atRoot {mActiveGroupPath.empty()};
    if (atRoot && mEditor.templates().size() > 1)
        addTemplateRow();
    if (mTemplateSwitching) {
        mRows.finishRebuild(*this);
        return;
    }
    addOptionRows(activeNode.optionIndices);
    for (const LaunchPresets::MenuNode& submenu : activeNode.submenus)
        addSubmenuRow(submenu);
    if (atRoot)
        addUnmatchedProblemRows();
    mRows.finishRebuild(*this);
}

std::string GuiOptionEditor::sceneState() const
{
    if (mLoading) {
        std::string loading {"option-editor loading=1 system=" + mSystem +
                             " source=" + mSourceUuid};
        if (mRepairMode)
            loading += " repair=1";
        return loading;
    }
    std::string state {"option-editor system=" + mSystem + " source=" + mSourceUuid +
                       " template=" + mEditor.templateId()};
    if (mRepairMode)
        state += " repair=1";
    if (mEditor.templates().size() > 1) {
        state += " templates=";
        bool first {true};
        for (const Configurator::TemplateInfo& templateInfo : mEditor.templates()) {
            if (!first)
                state += "|";
            first = false;
            state += templateInfo.id + ":" + templateInfo.label;
        }
    }
    if (mRepairBusy)
        state += " repairing=1";
    if (mRepairFixed)
        state += " repaired=1";
    if (mRefreshing)
        state += " updating=1";
    const LaunchPresets::MenuNode tree {LaunchPresets::buildOptionMenuTree(mEditor.options())};
    const std::vector<std::string> activePath {
        LaunchPresets::resolveActiveGroupPath(tree, mActiveGroupPath)};
    state += " path=" + LaunchPresets::formatGroupPath(activePath);
    if (!mTemplateSwitching) {
        for (const LaunchPresets::EditorOption& option : mEditor.options()) {
            state += " " + option.id + "[explicit=" + (option.explicitValue ? "1" : "0") +
                     ",available=" + (option.available ? "1" : "0") +
                     ",value=" + optionValueText(option.value) +
                     ",default=" + optionValueText(option.defaultValue) + ",problems=";
            for (std::size_t index {0}; index < option.problems.size(); ++index) {
                if (index > 0)
                    state += " | ";
                state += option.problems[index].message;
            }
            state += "]";
        }
        for (const Configurator::Problem& problem : mEditor.unmatchedProblems()) {
            state += " problem[path=" + problem.path +
                     ",kind=" + Configurator::problemKindName(problem.kind) + "]";
        }
        const LaunchPresets::MenuNode& activeNode {
            LaunchPresets::nodeAtGroupPath(tree, activePath)};
        for (const LaunchPresets::MenuNode& submenu : activeNode.submenus) {
            state += " submenu[label=" + submenu.label +
                     ",problems=" + std::to_string(submenu.problemCount) + "]";
        }
    }
    return state;
}
