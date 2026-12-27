//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSettings.cpp
//
//  User interface template for a settings GUI.
//  The saving of es_settings.xml, the reload of gamelists and some other actions are
//  also triggered to be executed here via flags set by the menu entries' lambda functions.
//

#include "guis/GuiSettings.h"
#include "guis/GuiMsgBox.h"

#include "CollectionSystemsManager.h"
#include "FileFilterIndex.h"
#include "Settings.h"
#include "SystemData.h"
#include "SystemStatus.h"
#include "Window.h"
#include "components/HelpComponent.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiSettingScopeDialog.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileSettingsStore.h"
#include "views/GamelistView.h"
#include "views/ViewController.h"

#include <SDL2/SDL.h>

namespace
{
    class InheritedValueLabel : public TextComponent
    {
    public:
        InheritedValueLabel(std::string key, unsigned int color)
            : TextComponent {_("default") + std::string {"  "}, Font::get(FONT_SIZE_SMALL), color}
            , mKey {std::move(key)}
        {
            setSelectable(false);
        }

        void render(const glm::mat4& parentTrans) override
        {
            const auto* store = ProfileMode::settingsStore();
            if (!Settings::getInstance()->isPolicyKey(mKey) && store != nullptr &&
                store->isInherited(mKey)) {
                TextComponent::render(parentTrans);
            }
        }

    private:
        std::string mKey;
    };
}

GuiSettings::GuiSettings(std::string title, const bool addBackButton)
    : mRenderer {Renderer::getInstance()}
    , mMenu {title}
    , mGoToSystem {nullptr}
    , mNeedsSaving {false}
    , mNeedsCollectionsUpdate {false}
    , mNeedsSorting {false}
    , mNeedsSortingCollections {false}
    , mNeedsResetFilters {false}
    , mNeedsRescanROMDirectory {false}
    , mNeedsReloading {false}
    , mNeedsGoToStart {false}
    , mNeedsGoToSystem {false}
    , mNeedsGoToGroupedCollections {false}
    , mNeedsUpdateStatusComponents {false}
    , mNeedsClearHelpPromptsImageCache {false}
    , mInvalidateCachedBackground {false}
{
    addChild(&mMenu);
    if (addBackButton)
        mMenu.addButton(_("BACK"), _("back"), [this] { delete this; });

    setSize(Renderer::getScreenWidth(), Renderer::getScreenHeight());
    mMenu.setPosition((mSize.x - mMenu.getSize().x) / 2.0f, Renderer::getScreenHeight() * 0.13f);
}

void GuiSettings::centerMenu(const float referenceWidth)
{
    glm::vec2 menuSize {mMenu.getSize()};
    menuSize.x = Renderer::getScreenWidth() * (referenceWidth / 1280.0f);
    mMenu.setSize(menuSize);
    // Center in the content area above the bottom help bar.
    mMenu.setPosition((Renderer::getScreenWidth() - menuSize.x) / 2.0f,
                      (Renderer::getScreenHeight() * 0.94f - menuSize.y) / 2.0f);
}

GuiSettings::~GuiSettings()
{
    // Save on exit.
    save();
}

void GuiSettings::save()
{
    if (!mSaveFuncs.size())
        return;

    // A policy value is read-only for the whole save pass: even a lambda that writes
    // unconditionally cannot change it or mark the settings dirty.
    Settings::getInstance()->beginPolicyWriteGuard();
    for (auto it = mSaveFuncs.cbegin(); it != mSaveFuncs.cend(); ++it)
        (*it)();
    Settings::getInstance()->endPolicyWriteGuard();

    if (mNeedsSaving)
        Settings::getInstance()->saveFile();

    if (mNeedsRescanROMDirectory) {
        if (CollectionSystemsManager::getInstance()->isEditing())
            CollectionSystemsManager::getInstance()->exitEditMode();
        mWindow->stopInfoPopup();
        //  Write any gamelist.xml changes before proceeding with the rescan.
        if (Settings::getInstance()->getString("SaveGamelistsMode") == "on exit") {
            for (SystemData* system : SystemData::allGameSystems())
                system->writeMetaData();
        }
        // If a close menu function was passed to us, then run it.
        if (mCloseMenuFunction) {
            mCloseMenuFunction();
            mCloseMenuFunction = nullptr;
        }
        ViewController::getInstance()->rescanROMDirectory();
    }

    if (mNeedsCollectionsUpdate) {
        CollectionSystemsManager::getInstance()->loadEnabledListFromSettings();
        CollectionSystemsManager::getInstance()->updateSystemsList();
    }

    if (mNeedsSorting) {
        for (SystemData* system : SystemData::sHiddenGameSystems)
            system->sortSystem(false);
        for (auto it = SystemData::sSystemVector.cbegin(); it != SystemData::sSystemVector.cend();
             ++it) {
            if (!(!mNeedsSortingCollections && (*it)->isCollection()))
                (*it)->sortSystem(true);

            // Jump to the first row of the gamelist.
            GamelistView* gameList {ViewController::getInstance()->getGamelistView((*it)).get()};
            gameList->setCursor(gameList->getFirstEntry());
        }
    }

    if (mNeedsResetFilters) {
        for (SystemData* system : SystemData::sHiddenGameSystems)
            system->getIndex()->resetFilters();
        for (auto it = SystemData::sSystemVector.cbegin(); // Line break.
             it != SystemData::sSystemVector.cend(); ++it) {
            if ((*it)->getThemeFolder() == "custom-collections") {
                for (FileData* customSystem : (*it)->getRootFolder()->getChildrenListToDisplay())
                    customSystem->getSystem()->getIndex()->resetFilters();
            }
            (*it)->getIndex()->resetFilters();
        }
    }

    if (mNeedsReloading)
        ViewController::getInstance()->reloadAll();

    if (mNeedsGoToStart)
        ViewController::getInstance()->goToStart(false);

    // Special case from GuiCollectionSystemsOptions where we didn't yet know whether a matching
    // theme existed when creating a new custom collection.
    if (mNeedsGoToSystem && mNeedsGoToGroupedCollections) {
        mNeedsGoToSystem = false;
        for (SystemData* system : SystemData::sSystemVector) {
            if (system->getThemeFolder() == mGoToSystem->getThemeFolder()) {
                mNeedsGoToSystem = true;
                mNeedsGoToGroupedCollections = false;
                break;
            }
        }
    }

    if (mNeedsGoToSystem)
        ViewController::getInstance()->goToSystem(mGoToSystem, false);

    if (mNeedsGoToGroupedCollections) {
        bool groupedSystemExists {false};
        for (SystemData* system : SystemData::sSystemVector) {
            if (system->getThemeFolder() == "custom-collections") {
                ViewController::getInstance()->goToSystem(system, false);
                groupedSystemExists = true;
                break;
            }
        }
        if (!groupedSystemExists)
            // No grouped custom collection system exists, so go to the first system instead.
            ViewController::getInstance()->goToSystem(SystemData::sSystemVector.front(), false);
    }

    if (mNeedsUpdateStatusComponents) {
        SystemStatus::getInstance().setCheckFlags();
        SystemStatus::getInstance().setPollImmediately(true);
        // If we're not done within this time window it's not the end of the world,
        // the indicators will still get updated shortly.
        SDL_Delay(100);
        mWindow->updateSystemStatusComponents();
    }

    if (mNeedsClearHelpPromptsImageCache)
        mWindow->clearHelpPromptsImageCache();

    if (mNeedsCollectionsUpdate) {
        auto state = ViewController::getInstance()->getState();
        // If we're in any view other than the grouped custom collections, always jump to the
        // system view in case of any collection updates. This is overkill in some instances but
        // these views can behave a bit strange during collection changes so it's better to be on
        // the safe side.
        if (state.getSystem()->isCollection() &&
            state.getSystem()->getThemeFolder() != "custom-collections") {
            ViewController::getInstance()->goToStart(false);
            ViewController::getInstance()->resetCamera();
            SDL_Delay(100);
            mWindow->invalidateCachedBackground();
            ViewController::getInstance()->goToSystem(SystemData::sSystemVector.front(), false);
            // We don't want to invalidate the cached background when there has been a collection
            // systen change as that may show a black screen in some circumstances.
            return;
        }
        // If the last displayed custom collection was just disabled, then go to start (to the
        // system view).
        if (std::find(SystemData::sSystemVector.begin(), SystemData::sSystemVector.end(),
                      state.getSystem()) == SystemData::sSystemVector.end()) {
            ViewController::getInstance()->goToStart(false);
            ViewController::getInstance()->resetCamera();
            SDL_Delay(100);
            mWindow->invalidateCachedBackground();
            return;
        }
        ViewController::getInstance()->resetCamera();
    }

    // If a close menu function was passed to us, then run it.
    if (mCloseMenuFunction)
        mCloseMenuFunction();

    if (mInvalidateCachedBackground) {
        // This delay reduces the likelyhood that the SVG rasterizer which is running in a
        // separate thread is not done until the cached background is invalidated. Without
        // this delay there's a high chance that some theme elements are not rendered in
        // time and thus not getting included in the regenerated cached background.
        // This is just a hack though and a better mechanism is needed to handle this.
        SDL_Delay(100);
        mWindow->invalidateCachedBackground();
    }
}

GuiSettings::PolicyLockState GuiSettings::policyLockState(const std::string& key)
{
    PolicyLockState state;
    state.locked = Settings::getInstance()->isPolicyKey(key);
    state.enabled = !state.locked;
    state.opacity = state.locked ? DISABLED_OPACITY : 1.0f;
    state.editSuppressed = state.locked;
    return state;
}

bool GuiSettings::lockPolicyRow(const std::string& key,
                                GuiComponent* control,
                                GuiComponent* label,
                                GuiComponent* bracket)
{
    const PolicyLockState state {policyLockState(key)};
    if (!state.locked)
        return false;

    if (control != nullptr) {
        control->setPolicyLocked(state.locked);
        control->setEnabled(state.enabled);
        control->setOpacity(state.opacity);
    }
    GuiComponent* rowLabel {label};
    if (rowLabel == nullptr && control != nullptr && control->getParent() != nullptr &&
        control->getChildIndex() > 0) {
        rowLabel = control->getParent()->getChild(control->getChildIndex() - 1);
    }
    if (rowLabel != nullptr)
        rowLabel->setOpacity(state.opacity);
    if (bracket != nullptr)
        bracket->setOpacity(state.opacity);
    return true;
}

void GuiSettings::addManagedRow(const ComponentListRow& row,
                                const std::string& key,
                                bool setCursorHere)
{
    const int index {getMenu().getList()->size()};
    mRowKeys[index] = key;
    if (row.elements.empty()) {
        addRow(row, setCursorHere);
        return;
    }

    mRowControls[index] = row.elements.back().component;
    mRowLabels[index] = row.elements.front().component;
    if (auto labelText = std::dynamic_pointer_cast<TextComponent>(row.elements.front().component))
        mRowBaseLabels[index] = labelText->getValue();
    ComponentListRow decorated {row};
    decorated.elements.insert(decorated.elements.end() - 1,
                              ComponentListElement(
                                  std::make_shared<InheritedValueLabel>(key, mMenuColorSecondary),
                                  false, true));
    addRow(decorated, setCursorHere);
    refreshManagedPolicy(key);
}

void GuiSettings::refreshManagedPolicy(const std::string& key)
{
    const PolicyLockState state {policyLockState(key)};
    const auto* store {ProfileMode::settingsStore()};
    const bool adminPolicy {state.locked && store != nullptr && store->isAdminPolicy(key)};
    for (const auto& entry : mRowKeys) {
        if (entry.second != key)
            continue;
        if (const auto control = mRowControls.find(entry.first); control != mRowControls.end()) {
            control->second->setPolicyLocked(state.locked);
            control->second->setEnabled(state.enabled);
            control->second->setOpacity(state.opacity);
        }
        if (const auto label = mRowLabels.find(entry.first); label != mRowLabels.end()) {
            label->second->setOpacity(state.opacity);
            if (auto labelText = std::dynamic_pointer_cast<TextComponent>(label->second)) {
                if (const auto base = mRowBaseLabels.find(entry.first);
                    base != mRowBaseLabels.end()) {
                    std::string decorated {base->second};
                    if (adminPolicy)
                        decorated += "  \uf023 " + ViewController::SHIELD_CHAR;
                    else if (state.locked)
                        decorated += "  \uf023";
                    if (labelText->getValue() != decorated)
                        labelText->setText(decorated);
                }
            }
        }
    }
}

void GuiSettings::addWithLabel(const std::string& label,
                               const std::shared_ptr<GuiComponent>& comp,
                               const std::string& key,
                               bool setCursorHere)
{
    ComponentListRow row;
    row.addElement(std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM),
                                                   mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
                                                   glm::ivec2 {0, 0}),
                   true);
    row.addElement(comp, false);
    addManagedRow(row, key, setCursorHere);
}

void GuiSettings::openSettingScope(const std::string& key,
                                   const std::shared_ptr<GuiComponent>& control)
{
    mWindow->pushGui(new GuiSettingScopeDialog(key, control, this));
}

void GuiSettings::addEditableTextComponent(const std::string label,
                                           std::shared_ptr<GuiComponent> ed,
                                           std::string value,
                                           std::string defaultValue,
                                           bool isPassword,
                                           const std::string& policyKey)
{
    ComponentListRow row;
    row.elements.clear();
    const PolicyLockState lockState {policyLockState(policyKey)};

    auto lbl = std::make_shared<TextComponent>(Utils::String::toUpper(label),
                                               Font::get(FONT_SIZE_MEDIUM), mMenuColorPrimary,
                                               ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0});
    row.addElement(lbl, false);
    row.addElement(ed, true);

    const float maxLabelWidth {mMenu.getSize().x * 0.65f};
    lbl->setSize(glm::clamp(lbl->getTextCache()->metrics.size.x, 0.0f, maxLabelWidth),
                 lbl->getSize().y);

    auto spacer = std::make_shared<GuiComponent>();
    spacer->setSize(Renderer::getScreenWidth() * 0.005f, 0.0f);
    row.addElement(spacer, false);

    auto bracket = std::make_shared<ImageComponent>();
    bracket->setResize(glm::vec2 {0.0f, lbl->getFont()->getLetterHeight()});
    bracket->setImage(":/graphics/arrow.svg");
    bracket->setColorShift(mMenuColorPrimary);
    row.addElement(bracket, false);

    // OK callback (apply new value to ed).
    auto updateVal = [ed, defaultValue, isPassword](const std::string& newVal) {
        // If the field is blank, apply the default value if it's been passes as an argument.
        if (defaultValue != "" && newVal == "") {
            ed->setValue(defaultValue);
        }
        // If it's a password and actually set to something, then show a star mask.
        else if (isPassword && newVal == "") {
            ed->setValue("");
            ed->setHiddenValue("");
        }
        else if (isPassword) {
            ed->setValue("********");
            ed->setHiddenValue(newVal);
        }
        else {
            ed->setValue(newVal);
        }
    };

    if (!lockState.editSuppressed) {
        if (Settings::getInstance()->getBool("VirtualKeyboard")) {
            row.makeAcceptInputHandler([this, label, ed, updateVal, isPassword] {
                // Never display the value if it's a password, instead set it to blank.
                if (isPassword)
                    mWindow->pushGui(new GuiTextEditKeyboardPopup(
                        getMenu().getPosition().y, label, "", updateVal, false, _("SAVE"),
                        _("SAVE CHANGES?")));
                else
                    mWindow->pushGui(new GuiTextEditKeyboardPopup(
                        getMenu().getPosition().y, label, ed->getValue(), updateVal, false,
                        _("SAVE"), _("SAVE CHANGES?")));
            });
        }
        else {
            row.makeAcceptInputHandler([this, label, ed, updateVal, isPassword] {
                if (isPassword)
                    mWindow->pushGui(
                        new GuiTextEditPopup(label, "", updateVal, false, _("SAVE"),
                                             _("SAVE CHANGES?")));
                else
                    mWindow->pushGui(
                        new GuiTextEditPopup(label, ed->getValue(), updateVal, false, _("SAVE"),
                                             _("SAVE CHANGES?")));
            });
        }
    }

    assert(ed);
    if (policyKey.empty()) {
        addRow(row);
    }
    else {
        addManagedRow(row, policyKey);
        mRowControls[getMenu().getList()->size() - 1] = ed;
        if (lockState.locked) {
            lbl->setSize(glm::clamp(lbl->getTextCache()->metrics.size.x, 0.0f, maxLabelWidth),
                         lbl->getSize().y);
            mMenu.getList()->onSizeChanged();
        }
    }

    if (lockState.locked) {
        ed->setPolicyLocked(true);
        ed->setEnabled(false);
        ed->setOpacity(DISABLED_OPACITY);
        lbl->setOpacity(DISABLED_OPACITY);
        bracket->setOpacity(DISABLED_OPACITY);
    }

    ed->setValue(value);
}

bool GuiSettings::input(InputConfig* config, Input input)
{
    const auto selected {mRowKeys.find(getMenu().getList()->getCursorId())};
    if (input.value != 0 && selected != mRowKeys.end() &&
        Settings::getInstance()->isPolicyKey(selected->second)) {
        const auto* store {ProfileMode::settingsStore()};
        const bool adminPolicy {store != nullptr && store->isAdminPolicy(selected->second)};
        const bool canManage {ProfileRbac::canManageGlobalPrivileged(ProfileRbac::current())};
        if (config->isMappedTo("a", input) ||
            (config->isMappedTo("y", input) && (!adminPolicy || !canManage))) {
            std::string body {adminPolicy ? _("SETTING ENFORCED") : _("SETTING LOCKED")};
            body += "\n\n";
            if (adminPolicy) {
                body += _("This setting is enforced by administrators and cannot be edited.");
                if (canManage)
                    body += std::string {"\n"} + _("Press Y to edit or remove enforcement.");
            }
            else {
                body += _("Managed by system configuration");
            }
            mWindow->pushGui(new GuiMsgBox(body));
            return true;
        }
    }
    if (config->isMappedTo("y", input) && input.value != 0) {
        const auto found {mRowKeys.find(getMenu().getList()->getCursorId())};
        if (found != mRowKeys.end()) {
            const auto control {mRowControls.find(getMenu().getList()->getCursorId())};
            openSettingScope(found->second, control == mRowControls.end() ? nullptr :
                                                                           control->second);
            return true;
        }
    }
    if (config->isMappedTo("b", input) && input.value != 0) {
        delete this;
        return true;
    }

    return GuiComponent::input(config, input);
}

std::vector<HelpPrompt> GuiSettings::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts {mMenu.getHelpPrompts()};
    if (mRowKeys.find(getMenu().getList()->getCursorId()) != mRowKeys.end())
        prompts.push_back(HelpPrompt("y", _("Default / Policy")));
    prompts.push_back(HelpPrompt("b", _("back")));
    return prompts;
}
