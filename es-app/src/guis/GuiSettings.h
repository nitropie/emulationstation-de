//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSettings.h
//
//  User interface template for a settings GUI.
//  The saving of es_settings.xml, the reload of gamelists and some other actions are
//  also triggered to be executed here via flags set by the menu entries' lambda functions.
//

#ifndef ES_APP_GUIS_GUI_SETTINGS_H
#define ES_APP_GUIS_GUI_SETTINGS_H

#include "SystemData.h"
#include "components/MenuComponent.h"
#include "views/ViewController.h"

// This is just a really simple template for a GUI that calls some save functions when closed.
class GuiSettings : public GuiComponent
{
public:
    // Main menus pass false: they use the same chrome as GuiMenu and close on B.
    GuiSettings(std::string title, bool addBackButton = true);
    virtual ~GuiSettings();

    void save();
    void centerMenu(float referenceWidth);
    void addRow(const ComponentListRow& row, bool setCursorHere = false)
    {
        mMenu.addRow(row, setCursorHere);
    }
    void addWithLabel(const std::string& label, const std::shared_ptr<GuiComponent>& comp)
    {
        mMenu.addWithLabel(label, comp);
    }
    // A row whose setting key is tracked for the Y scope dialog.
    void addWithLabel(const std::string& label,
                      const std::shared_ptr<GuiComponent>& comp,
                      const std::string& key,
                      bool setCursorHere = false);
    void addManagedRow(const ComponentListRow& row,
                       const std::string& key,
                       bool setCursorHere = false);
    // The rendered state of one settings row under the profile policy. locked means the key is
    // owned by the appliance: the control is disabled and faded, its label fades with it, and an
    // editable text row never opens an editor. Pure so the decisions are unit-testable.
    struct PolicyLockState {
        bool locked {false};
        bool enabled {true};
        float opacity {1.0f};
        bool editSuppressed {false};
    };
    static PolicyLockState policyLockState(const std::string& key);
    // Applies the state above to one row. The label is taken from the control's previous sibling
    // (the addWithLabel layout) unless the caller passes it, which edit rows do. Returns true when
    // the row is policy-locked.
    static bool lockPolicyRow(const std::string& key,
                              GuiComponent* control,
                              GuiComponent* label = nullptr,
                              GuiComponent* bracket = nullptr);

    void addEditableTextComponent(const std::string label,
                                  std::shared_ptr<GuiComponent> ed,
                                  std::string value,
                                  std::string defaultValue = "",
                                  bool isPassword = false,
                                  const std::string& policyKey = "");
    void addSaveFunc(const std::function<void()>& func) { mSaveFuncs.push_back(func); }

    // A configuration-history screen restored the settings tree that this menu's widgets were
    // built from. Their editors and save functions describe the pre-restore state, so they must
    // not run on close and write that state back over the restored one. Dropping them is the
    // minimal existing-mechanics fix: the menu still closes normally, and reopening it rebuilds
    // every row from the restored Settings.
    void discardPendingSaves()
    {
        mSaveFuncs.clear();
        mNeedsSaving = false;
    }

    MenuComponent& getMenu() { return mMenu; }
    glm::vec2 getMenuSize() { return mMenu.getSize(); }
    void setMenuSize(glm::vec2 size) { mMenu.setSize(size); }
    glm::vec3 getMenuPosition() { return mMenu.getPosition(); }
    void setMenuPosition(glm::vec3 position) { mMenu.setPosition(position); }

    void setNeedsSaving(bool state = true) { mNeedsSaving = state; }
    void setNeedsCollectionsUpdate() { mNeedsCollectionsUpdate = true; }
    void setNeedsSorting() { mNeedsSorting = true; }
    void setNeedsSortingCollections() { mNeedsSortingCollections = true; }
    void setNeedsResetFilters() { mNeedsResetFilters = true; }
    void setNeedsRescanROMDirectory() { mNeedsRescanROMDirectory = true; }
    void setNeedsReloading() { mNeedsReloading = true; }
    void setNeedsGoToStart() { mNeedsGoToStart = true; }
    void setNeedsGoToSystem(SystemData* goToSystem)
    {
        mNeedsGoToSystem = true;
        mGoToSystem = goToSystem;
    };
    void setNeedsGoToGroupedCollections() { mNeedsGoToGroupedCollections = true; }
    void setNeedsUpdateStatusComponents() { mNeedsUpdateStatusComponents = true; }
    void setNeedsClearHelpPromptsImageCache() { mNeedsClearHelpPromptsImageCache = true; }
    void setNeedsCloseMenu(std::function<void()> closeFunction)
    {
        mCloseMenuFunction = closeFunction;
    }
    void setInvalidateCachedBackground() { mInvalidateCachedBackground = true; }

    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;
    void openSettingScope(const std::string& key, const std::shared_ptr<GuiComponent>& control);
    void refreshManagedPolicy(const std::string& key);

private:
    Renderer* mRenderer;
    MenuComponent mMenu;
    std::vector<std::function<void()>> mSaveFuncs;
    std::map<int, std::string> mRowKeys;
    std::map<int, std::shared_ptr<GuiComponent>> mRowControls;
    std::map<int, std::shared_ptr<GuiComponent>> mRowLabels;
    std::map<int, std::string> mRowBaseLabels;
    std::function<void()> mCloseMenuFunction;
    SystemData* mGoToSystem;

    bool mNeedsSaving;
    bool mNeedsCollectionsUpdate;
    bool mNeedsSorting;
    bool mNeedsSortingCollections;
    bool mNeedsResetFilters;
    bool mNeedsRescanROMDirectory;
    bool mNeedsReloading;
    bool mNeedsGoToStart;
    bool mNeedsGoToSystem;
    bool mNeedsGoToGroupedCollections;
    bool mNeedsUpdateStatusComponents;
    bool mNeedsClearHelpPromptsImageCache;
    bool mInvalidateCachedBackground;
};

#endif // ES_APP_GUIS_GUI_SETTINGS_H
