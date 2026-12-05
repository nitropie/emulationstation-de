//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSettingScopeDialog.cpp
//

#include "guis/GuiSettingScopeDialog.h"

#include "Window.h"
#include "components/ComponentGrid.h"
#include "components/OptionListComponent.h"
#include "components/SliderComponent.h"
#include "components/SwitchComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/DeviceSettingsStore.h"
#include "profiles/HistoryRefreshApply.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/SessionAction.h"
#include "utils/LocalizationUtil.h"

#include <cmath>
#include <functional>
#include <memory>

namespace
{
    std::shared_ptr<ComponentGrid> sectionLabel(const std::string& section,
                                                const std::string& label,
                                                const unsigned int primary,
                                                const unsigned int secondary,
                                                const float rowHeight)
    {
        auto heading = std::make_shared<TextComponent>(section, Font::get(FONT_SIZE_MINI),
                                                       secondary, ALIGN_LEFT, ALIGN_CENTER,
                                                       glm::ivec2 {0, 0});
        auto action = std::make_shared<TextComponent>(label, Font::get(FONT_SIZE_MEDIUM), primary,
                                                      ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0});
        auto grid = std::make_shared<ComponentGrid>(glm::ivec2 {1, 2});
        grid->setSize(1.0f, rowHeight);
        grid->setRowHeightPerc(0, 0.34f);
        grid->setEntry(heading, {0, 0}, false);
        grid->setEntry(action, {0, 1}, false);
        return grid;
    }

    std::string labelForKey(const std::string& key)
    {
        if (key == "Theme")
            return _("THEME");
        if (key == "ThemeColorScheme")
            return _("THEME COLOR SCHEME");
        if (key == "ThemeFontSize")
            return _("THEME FONT SIZE");
        if (key == "ThemeVariant")
            return _("THEME VARIANT");
        if (key == "UIMode")
            return _("UI MODE");
        return key;
    }

    std::string controlValue(const std::shared_ptr<GuiComponent>& control,
                             const Settings::Type type)
    {
        if (auto toggle = std::dynamic_pointer_cast<SwitchComponent>(control))
            return toggle->getState() ? "true" : "false";
        if (auto slider = std::dynamic_pointer_cast<SliderComponent>(control)) {
            if (type == Settings::Type::Int)
                return std::to_string(static_cast<long long>(std::llround(slider->getValue())));
            return ProfileSettings::formatValueText(Settings::Value {
                Settings::Type::Float, false, 0, slider->getValue(), std::string()});
        }
        if (auto options =
                std::dynamic_pointer_cast<OptionListComponent<std::string>>(control))
            return options->getSelected();
        return std::string();
    }

    void setControlValue(const std::shared_ptr<GuiComponent>& control,
                         const std::string& value,
                         const Settings::Type type)
    {
        if (auto toggle = std::dynamic_pointer_cast<SwitchComponent>(control))
            toggle->setState(value == "true");
        else if (auto slider = std::dynamic_pointer_cast<SliderComponent>(control))
            slider->setValue(static_cast<float>(std::atof(value.c_str())));
        else if (auto options =
                     std::dynamic_pointer_cast<OptionListComponent<std::string>>(control)) {
            for (int index {0}; index < options->getNumEntries(); ++index) {
                if (options->getEntryObject(index) == value) {
                    options->selectEntryByObject(value);
                    return;
                }
            }
            if (options->getNumEntries() > 0)
                options->selectEntryByObject(options->getEntryObject(0));
        }
    }

    std::shared_ptr<GuiComponent> cloneControl(const std::shared_ptr<GuiComponent>& source,
                                               const std::string& value)
    {
        if (auto toggle = std::dynamic_pointer_cast<SwitchComponent>(source)) {
            (void)toggle;
            auto clone = std::make_shared<SwitchComponent>(value == "true");
            clone->setState(value == "true");
            return clone;
        }
        if (auto slider = std::dynamic_pointer_cast<SliderComponent>(source)) {
            auto clone = std::make_shared<SliderComponent>(slider->getMin(), slider->getMax(),
                                                           slider->getIncrement());
            clone->setValue(static_cast<float>(std::atof(value.c_str())));
            return clone;
        }
        if (auto options =
                std::dynamic_pointer_cast<OptionListComponent<std::string>>(source)) {
            auto clone = std::make_shared<OptionListComponent<std::string>>("", false);
            for (int index {0}; index < options->getNumEntries(); ++index) {
                const std::string object {options->getEntryObject(index)};
                clone->add(options->getEntryName(index), object, object == value);
            }
            if (clone->getSelectedObjects().empty() && clone->getNumEntries() > 0)
                clone->selectEntry(0);
            return clone;
        }
        return nullptr;
    }

    bool readDefault(const std::string& key, std::optional<DeviceSettings::Setting>& setting,
                     std::string& error)
    {
        std::vector<DeviceSettings::Setting> rows;
        if (!DeviceSettings::readScope("defaults", rows, error))
            return false;
        setting.reset();
        for (const DeviceSettings::Setting& row : rows) {
            if (row.name == key) {
                setting = row;
                break;
            }
        }
        return true;
    }
} // namespace

GuiSettingScopeDialog::GuiSettingScopeDialog(std::string key,
                                             std::shared_ptr<GuiComponent> control,
                                             GuiSettings* parent)
    : GuiSettings(labelForKey(key))
    , mWindow {Window::getInstance()}
    , mParent {parent}
    , mKey {std::move(key)}
    , mParentControl {control}
{
    Settings* settings {Settings::getInstance()};
    Settings::Type type;
    Settings::Value current;
    Settings::Value compiled;
    if (!settings->settingType(mKey, type) || !settings->currentValue(mKey, current) ||
        !settings->defaultValue(mKey, compiled)) {
        addWithLabel(_("THIS SETTING IS NOT MANAGED"),
                     std::make_shared<TextComponent>(_("NOT AVAILABLE"),
                                                     Font::get(FONT_SIZE_SMALL),
                                                     mMenuColorSecondary));
        return;
    }

    const std::string currentText {ProfileSettings::formatValueText(current)};
    mFactoryValue = ProfileSettings::formatValueText(compiled);
    mType = type;
    std::optional<DeviceSettings::Setting> committed;
    std::string error;
    const bool haveDefaults {readDefault(mKey, committed, error)};
    const bool admin {ProfileRbac::canManageGlobalPrivileged(ProfileRbac::current()) && haveDefaults};
    mDeviceInitial = committed ? committed->value : mFactoryValue;
    mEnforced = committed && committed->enforced;
    std::string defaultText {mDeviceInitial};
    if (!haveDefaults) {
        const auto* store {ProfileMode::settingsStore()};
        Settings::Value seeded;
        if (store != nullptr && store->seedValue(mKey, seeded))
            defaultText = ProfileSettings::formatValueText(seeded);
    }

    const float rowHeight {std::round(Font::get(FONT_SIZE_MEDIUM)->getHeight() * 1.45f)};
    getMenu().getList()->setRowHeight(rowHeight);

    {
        ComponentListRow useDefault;
        useDefault.makeAcceptInputHandler([this, control, type] {
            if (Settings::getInstance()->isPolicyKey(mKey))
                return;
            mApplyDevice = false;
            if (ProfileSettings::Store* store = ProfileMode::settingsStore())
                store->inheritKey(mKey);
            // The parent menu holds the same control; without this refresh its
            // save-on-close would stage the removed override again.
            Settings::Value value;
            if (Settings::getInstance()->currentValue(mKey, value))
                setControlValue(control, ProfileSettings::formatValueText(value), type);
            delete this;
        });
        auto label = sectionLabel(_("MY PROFILE"), _("USE DEVICE DEFAULT"), mMenuColorPrimary,
                                  mMenuColorSecondary, rowHeight);
        useDefault.addElement(label, true);
        useDefault.addElement(std::make_shared<TextComponent>(
                                  mEnforced ? currentText : defaultText,
                                  Font::get(FONT_SIZE_MEDIUM), mMenuColorSecondary),
                              false);
        addRow(useDefault);
    }

    if (admin) {
        std::shared_ptr<GuiComponent> deviceControl {cloneControl(control, defaultText)};
        ComponentListRow device;
        auto deviceLabel = sectionLabel(std::string {_("DEVICE")} + "  \uf132", _("DEFAULT VALUE"),
                                        mMenuColorPrimary, mMenuColorSecondary, rowHeight);
        device.addElement(deviceLabel, true);
        if (deviceControl != nullptr) {
            device.addElement(deviceControl, false);
        }
        else {
            device.addElement(std::make_shared<TextComponent>(
                                  defaultText, Font::get(FONT_SIZE_MEDIUM), mMenuColorSecondary),
                              false);
            device.makeAcceptInputHandler([this, defaultText] {
                auto apply = [this](const std::string& value) {
                    publishDefault(value, "Device default");
                };
                if (Settings::getInstance()->getBool("VirtualKeyboard"))
                    mWindow->pushGui(new GuiTextEditKeyboardPopup(0.0f, _("DEVICE DEFAULT"),
                                                                  defaultText, apply, false));
                else
                    mWindow->pushGui(
                        new GuiTextEditPopup(_("DEVICE DEFAULT"), defaultText, apply, false));
            });
        }
        addRow(device);
        if (deviceControl != nullptr) {
            mApplyDevice = true;
            mDeviceControl = deviceControl;
            mDeviceInitial = controlValue(mDeviceControl, mType);
        }
        mEnforcement = std::make_shared<SwitchComponent>();
        mEnforcement->setState(mEnforced);
        mEnforcement->setCallback([this] {
            const std::string value {mDeviceControl != nullptr ?
                                         controlValue(mDeviceControl, mType) : mDeviceInitial};
            publishDefault(value, "Change policy enforcement");
        });
        addWithLabel(_("ENFORCE AS POLICY"), mEnforcement);

        ComponentListRow copy;
        copy.makeAcceptInputHandler([this, currentText] {
            publishDefault(currentText, "Copy profile value");
        });
        auto copyLabel = std::make_shared<TextComponent>(_("COPY MY CURRENT VALUE"),
                                                         Font::get(FONT_SIZE_MEDIUM),
                                                         mMenuColorPrimary);
        copyLabel->setSelectable(true);
        copy.addElement(copyLabel, true);
        addRow(copy);

        ComponentListRow reset;
        reset.makeAcceptInputHandler([this] {
            publishDefault(std::nullopt, "Reset to factory default");
        });
        auto resetLabel = std::make_shared<TextComponent>(_("RESET TO FACTORY DEFAULT"),
                                                          Font::get(FONT_SIZE_MEDIUM),
                                                          mMenuColorPrimary);
        resetLabel->setSelectable(true);
        reset.addElement(resetLabel, true);
        addRow(reset);
    }
    centerMenu(610.0f);
}

GuiSettingScopeDialog::~GuiSettingScopeDialog()
{
    if (mApplyDevice && mDeviceControl != nullptr) {
        const std::string value {controlValue(mDeviceControl, mType)};
        // Opening and closing the dialog must not publish an unchanged default.
        if (value != mDeviceInitial)
            publishDefault(value, "Device default");
    }
    // The device default was published above; the base save functions ran after
    // this object's members were destroyed, so nothing may survive to run there.
    discardPendingSaves();
}

std::string GuiSettingScopeDialog::sceneState() const
{
    return "setting-scope key=" + mKey + " enforce=" +
           (mEnforcement == nullptr ? "unavailable" : mEnforcement->getState() ? "on" : "off");
}

bool GuiSettingScopeDialog::publishDefault(const std::optional<std::string>& value,
                                           const std::string& summary)
{
    Settings::Type type;
    if (!Settings::getInstance()->settingType(mKey, type))
        return false;
    SessionAction::Request request;
    request.kind = SessionAction::Kind::UpdateDeviceSettings;
    request.scope = "defaults";
    request.summary = summary;
    if (value) {
        request.settings.push_back(SessionAction::Request::Setting {
            mKey, ProfileSettings::typeName(type), *value});
        request.enforced = mEnforcement->getState();
    }
    else {
        request.unsetKeys.push_back(mKey);
    }
    std::string error;
    const bool accepted {SessionAction::publish(request, error)};
    std::optional<DeviceSettings::Setting> committed;
    std::string readError;
    if (readDefault(mKey, committed, readError)) {
        mDeviceInitial = committed ? committed->value : mFactoryValue;
        mEnforced = committed && committed->enforced;
    }
    mEnforcement->setState(mEnforced);
    setControlValue(mDeviceControl, mDeviceInitial, type);
    if (mDeviceControl != nullptr)
        mDeviceInitial = controlValue(mDeviceControl, type);
    if (!accepted || !readError.empty()) {
        if (error.empty())
            error = readError;
        mWindow->pushGui(new GuiMsgBox(error.empty() ? _("THE DEVICE DEFAULT WAS NOT CHANGED")
                                                     : error));
        return false;
    }
    // The accepted RPC already rewrote the session bundle. Re-apply the live defaults to every
    // inherited key in this process and carry the reload flags onto the screen that survives the
    // dialog, so an open menu shows the effective value without a relogin.
    std::set<std::string> changed;
    if (ProfileMode::refreshDeviceDefaults(changed) && !changed.empty()) {
        if (mParent != nullptr)
            ProfileHistory::applyScreenFlags(*mParent, ProfileHistory::effectsFor(changed));
        ProfileSettings::Store* store {ProfileMode::settingsStore()};
        Settings::Type currentType;
        Settings::Value effective;
        if (mParent != nullptr)
            mParent->refreshManagedPolicy(mKey);
        if (mParentControl != nullptr && store != nullptr && changed.count(mKey) != 0 &&
            Settings::getInstance()->settingType(mKey, currentType) &&
            Settings::getInstance()->currentValue(mKey, effective)) {
            setControlValue(mParentControl, ProfileSettings::formatValueText(effective),
                            currentType);
        }
    }
    return true;
}
