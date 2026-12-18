//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSettingScopeDialog.cpp
//

#include "guis/GuiSettingScopeDialog.h"

#include "Window.h"
#include "utils/LocalizationUtil.h"
#include "components/MenuComponent.h"
#include "components/OptionListComponent.h"
#include "components/SliderComponent.h"
#include "components/SwitchComponent.h"
#include "components/TextComponent.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiSettings.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/DeviceSettingsStore.h"
#include "profiles/HistoryRefreshApply.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/SessionAction.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "views/ViewController.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
    constexpr float sCardWidth {610.0f};
    constexpr float sSidePadding {22.0f};
    constexpr float sRowTextInset {14.0f};
    constexpr float sSectionTopPadding {14.0f};
    constexpr float sHeaderToRowGap {6.0f};
    constexpr float sRowGap {8.0f};
    constexpr float sSectionBottomPadding {16.0f};
    constexpr float sCardBottomPadding {22.0f};
    constexpr const char* sProfileDefaultToken {"__nitropie_profile_default__"};

    bool isLightMenuScheme()
    {
        return Settings::getInstance()->getString("MenuColorScheme") == "light";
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

    std::shared_ptr<OptionListComponent<std::string>> cloneProfileControl(
        const std::shared_ptr<GuiComponent>& source,
        const std::string& currentValue,
        const bool inherited,
        const bool enforced)
    {
        const bool selectDefault {!enforced && inherited};
        if (auto options =
                std::dynamic_pointer_cast<OptionListComponent<std::string>>(source)) {
            auto clone = std::make_shared<OptionListComponent<std::string>>("", false);
            clone->add(_("DEFAULT"), sProfileDefaultToken, selectDefault);
            for (int index {0}; index < options->getNumEntries(); ++index) {
                const std::string object {options->getEntryObject(index)};
                clone->add(options->getEntryName(index), object,
                           !selectDefault && object == currentValue);
            }
            if (clone->getSelectedObjects().empty() && clone->getNumEntries() > 0)
                clone->selectEntry(enforced && clone->getNumEntries() > 1 ? 1 : 0);
            return clone;
        }
        if (auto toggle = std::dynamic_pointer_cast<SwitchComponent>(source)) {
            (void)toggle;
            auto clone = std::make_shared<OptionListComponent<std::string>>("", false);
            clone->add(_("DEFAULT"), sProfileDefaultToken, selectDefault);
            clone->add(_("ON"), "true", !selectDefault && currentValue == "true");
            clone->add(_("OFF"), "false", !selectDefault && currentValue != "true");
            if (clone->getSelectedObjects().empty())
                clone->selectEntry(0);
            return clone;
        }
        return nullptr;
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

    bool readDefault(const std::string& key,
                     std::optional<DeviceSettings::Setting>& setting,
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
    : mRenderer {Renderer::getInstance()}
    , mWindow {Window::getInstance()}
    , mParent {parent}
    , mKey {std::move(key)}
    , mParentControl {control}
{
    mScale = mRenderer->getScreenWidth() / sReferenceWidth;
    const float s {mScale};
    const float width {std::round(sCardWidth * s)};
    const float rowX {sSidePadding * s};
    const float rowWidth {width - sSidePadding * 2.0f * s};
    const auto titleFont {Font::get(FONT_SIZE_LARGE)};
    const auto headerFont {Font::get(FONT_SIZE_MINI)};
    const auto rowFont {Font::get(FONT_SIZE_MEDIUM)};
    const float rowHeight {std::round(rowFont->getHeight())};
    const float headerHeight {std::round(headerFont->getHeight())};
    const float textInset {sRowTextInset * s};

    mTitleDividerY = std::round(titleFont->getLetterHeight() + mRenderer->getScreenHeight() * 0.055f);
    mTitleText = std::make_shared<TextComponent>(
        labelForKey(mKey), titleFont, mMenuColorTitle, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {rowX, 0.0f, 0.0f}, glm::vec2 {rowWidth, mTitleDividerY});
    addChild(mTitleText.get());

    Settings* settings {Settings::getInstance()};
    Settings::Type type;
    Settings::Value current;
    Settings::Value compiled;
    if (!settings->settingType(mKey, type) || !settings->currentValue(mKey, current) ||
        !settings->defaultValue(mKey, compiled)) {
        const float y {mTitleDividerY + sSectionTopPadding * s};
        Row row;
        row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
        row.label = std::make_shared<TextComponent>(
            _("THIS SETTING IS NOT MANAGED"), rowFont, mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
            glm::vec2 {rowWidth * 0.65f, rowHeight});
        row.value = std::make_shared<TextComponent>(
            _("NOT AVAILABLE"), Font::get(FONT_SIZE_SMALL), mMenuColorSecondary, ALIGN_RIGHT,
            ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {rowX + rowWidth * 0.65f, y, 0.0f},
            glm::vec2 {rowWidth * 0.35f - textInset, rowHeight});
        addChild(row.label.get());
        addChild(row.value.get());
        mRows.push_back(std::move(row));

        setSize(width, std::round(y + rowHeight + sCardBottomPadding * s));
        mBackground.fitTo(mSize);
        setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                    (mRenderer->getScreenHeight() * 0.94f - mSize.y) / 2.0f);
        updateRowVisuals();
        return;
    }

    const std::string currentText {ProfileSettings::formatValueText(current)};
    mFactoryValue = ProfileSettings::formatValueText(compiled);
    mType = type;
    const auto* store {ProfileMode::settingsStore()};
    const bool canManageDefaults {ProfileRbac::canManageGlobalPrivileged(ProfileRbac::current())};
    std::optional<DeviceSettings::Setting> committed;
    std::string error;
    bool haveDefaults {false};
    if (canManageDefaults)
        haveDefaults = readDefault(mKey, committed, error);
    const bool admin {canManageDefaults && haveDefaults};
    if (canManageDefaults) {
        mDeviceInitial = committed ? committed->value : mFactoryValue;
        mEnforced = committed && committed->enforced;
    }
    else {
        ProfileSettings::DeviceDefault deviceDefault;
        if (store != nullptr && store->deviceDefault(mKey, deviceDefault)) {
            mDeviceInitial = ProfileSettings::formatValueText(deviceDefault.value);
            mEnforced = deviceDefault.enforced;
        }
        else {
            mDeviceInitial = mFactoryValue;
            mEnforced = false;
        }
    }
    std::string defaultText {mDeviceInitial};
    if (canManageDefaults && !haveDefaults) {
        Settings::Value seeded;
        if (store != nullptr && store->seedValue(mKey, seeded))
            defaultText = ProfileSettings::formatValueText(seeded);
    }
    const bool inherited {store != nullptr && store->isInherited(mKey)};

    auto addHeader = [&](const std::string& text, const float y) {
        auto header = std::make_shared<TextComponent>(
            text, headerFont, mMenuColorSecondary, ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0},
            glm::vec3 {rowX, y, 0.0f}, glm::vec2 {rowWidth, headerHeight});
        addChild(header.get());
        mSectionHeaders.push_back(std::move(header));
    };

    float y {mTitleDividerY + sSectionTopPadding * s};
    addHeader(_("MY PROFILE"), y);
    y += headerHeight + sHeaderToRowGap * s;

    {
        mProfileControl = cloneProfileControl(control, currentText, inherited, mEnforced);
        Row row;
        row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
        if (mProfileControl != nullptr) {
            row.label = std::make_shared<TextComponent>(
                _("VALUE"), rowFont, mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
                glm::vec2 {rowWidth * 0.48f, rowHeight});
            row.control = mProfileControl;
            addChild(row.label.get());
            addChild(mProfileControl.get());
            mProfileInitial = mProfileControl->getSelected();
        }
        else {
            row.label = std::make_shared<TextComponent>(
                _("USE DEVICE DEFAULT"), rowFont, mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
                glm::vec2 {rowWidth * 0.62f, rowHeight});
            row.value = std::make_shared<TextComponent>(
                mEnforced ? currentText : defaultText, rowFont, mMenuColorSecondary, ALIGN_RIGHT,
                ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {rowX + rowWidth * 0.62f, y, 0.0f},
                glm::vec2 {rowWidth * 0.38f - textInset, rowHeight});
            row.onAccept = [this, control, type] {
                if (Settings::getInstance()->isPolicyKey(mKey))
                    return;
                mApplyDevice = false;
                if (ProfileSettings::Store* profileStore = ProfileMode::settingsStore())
                    profileStore->inheritKey(mKey);
                // The parent menu holds the same control; without this refresh its
                // save-on-close would stage the removed override again.
                Settings::Value value;
                if (Settings::getInstance()->currentValue(mKey, value))
                    setControlValue(control, ProfileSettings::formatValueText(value), type);
                delete this;
            };
            addChild(row.label.get());
            addChild(row.value.get());
        }
        mRows.push_back(std::move(row));
    }

    y += rowHeight + sSectionBottomPadding * s;

    if (admin) {
        mSectionDividerY = std::round(y);
        y = mSectionDividerY + sSectionTopPadding * s;
        addHeader(std::string {_("DEVICE")} + "  " + ViewController::SHIELD_CHAR, y);
        y += headerHeight + sHeaderToRowGap * s;

        {
            std::shared_ptr<GuiComponent> deviceControl {cloneControl(control, defaultText)};
            Row row;
            row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
            row.label = std::make_shared<TextComponent>(
                _("DEFAULT VALUE"), rowFont, mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
                glm::vec2 {rowWidth * 0.48f, rowHeight});
            addChild(row.label.get());
            if (deviceControl != nullptr) {
                if (auto slider = std::dynamic_pointer_cast<SliderComponent>(deviceControl))
                    slider->setSize(180.0f * s, rowHeight * 0.6f);
                row.control = deviceControl;
                addChild(deviceControl.get());
                mApplyDevice = true;
                mDeviceControl = deviceControl;
                mDeviceInitial = controlValue(mDeviceControl, mType);
            }
            else {
                row.value = std::make_shared<TextComponent>(
                    defaultText, rowFont, mMenuColorSecondary, ALIGN_RIGHT, ALIGN_CENTER,
                    glm::ivec2 {0, 0}, glm::vec3 {rowX + rowWidth * 0.48f, y, 0.0f},
                    glm::vec2 {rowWidth * 0.52f - textInset, rowHeight});
                addChild(row.value.get());
                row.onAccept = [this, defaultText] {
                    auto apply = [this](const std::string& value) {
                        publishDefault(value, "Device default");
                    };
                    if (Settings::getInstance()->getBool("VirtualKeyboard"))
                        mWindow->pushGui(new GuiTextEditKeyboardPopup(0.0f, _("DEVICE DEFAULT"),
                                                                      defaultText, apply, false));
                    else
                        mWindow->pushGui(new GuiTextEditPopup(_("DEVICE DEFAULT"), defaultText,
                                                              apply, false));
                };
            }
            mRows.push_back(std::move(row));
            y += rowHeight + sRowGap * s;
        }

        {
            mEnforcement = std::make_shared<SwitchComponent>();
            mEnforcement->setState(mEnforced);
            mEnforcement->setCallback([this] {
                const std::string value {mDeviceControl != nullptr ?
                                             controlValue(mDeviceControl, mType) : mDeviceInitial};
                publishDefault(value, "Change policy enforcement");
            });

            Row row;
            row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
            row.label = std::make_shared<TextComponent>(
                _("ENFORCE AS POLICY"), rowFont, mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
                glm::vec2 {rowWidth * 0.72f, rowHeight});
            const glm::vec2 switchSize {mEnforcement->getSize()};
            mEnforcement->setPosition(rowX + rowWidth - textInset - switchSize.x,
                                      y + (rowHeight - switchSize.y) / 2.0f);
            row.control = mEnforcement;
            addChild(row.label.get());
            addChild(mEnforcement.get());
            mRows.push_back(std::move(row));
            y += rowHeight + sRowGap * s;
        }

        {
            Row row;
            row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
            row.label = std::make_shared<TextComponent>(
                _("RESET TO FACTORY DEFAULT"), rowFont, mMenuColorPrimary, ALIGN_LEFT, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
                glm::vec2 {rowWidth - textInset * 2.0f, rowHeight});
            row.onAccept = [this] { publishDefault(std::nullopt, "Reset to factory default"); };
            addChild(row.label.get());
            mRows.push_back(std::move(row));
            y += rowHeight + sCardBottomPadding * s;
        }
    }
    else {
        y += (sCardBottomPadding - sSectionBottomPadding) * s;
    }

    setSize(width, std::round(y));
    mBackground.fitTo(mSize);
    setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                (mRenderer->getScreenHeight() * 0.94f - mSize.y) / 2.0f);
    positionRowControl(0, mProfileControl);
    positionRowControl(1, mDeviceControl);
    updateRowVisuals();
}

GuiSettingScopeDialog::~GuiSettingScopeDialog()
{
    applyPendingProfileChange();
    if (mApplyDevice && mDeviceControl != nullptr) {
        const std::string value {controlValue(mDeviceControl, mType)};
        // Opening and closing the dialog must not publish an unchanged default.
        if (value != mDeviceInitial)
            publishDefault(value, "Device default");
    }
}

void GuiSettingScopeDialog::applyPendingProfileChange()
{
    if (mProfileControl == nullptr || Settings::getInstance()->isPolicyKey(mKey))
        return;
    const std::string selected {mProfileControl->getSelected()};
    if (selected == mProfileInitial)
        return;
    mProfileInitial = selected;
    if (selected == sProfileDefaultToken) {
        if (ProfileSettings::Store* store = ProfileMode::settingsStore())
            store->inheritKey(mKey);
        Settings::Value effective;
        if (mParentControl != nullptr && Settings::getInstance()->currentValue(mKey, effective))
            setControlValue(mParentControl, ProfileSettings::formatValueText(effective), mType);
        if (mParent != nullptr)
            ProfileHistory::applyScreenFlags(*mParent, ProfileHistory::effectsFor({mKey}));
        return;
    }
    Settings::Value parsed;
    std::string parseError;
    if (!ProfileSettings::parseValueText(mType, selected, parsed, parseError))
        return;
    if (Settings::getInstance()->setValue(mKey, parsed)) {
        Settings::getInstance()->saveFile();
        if (mParentControl != nullptr)
            setControlValue(mParentControl, selected, mType);
        if (mParent != nullptr)
            ProfileHistory::applyScreenFlags(*mParent, ProfileHistory::effectsFor({mKey}));
    }
}

void GuiSettingScopeDialog::refreshProfileControl()
{
    if (mProfileControl == nullptr)
        return;
    const auto* store {ProfileMode::settingsStore()};
    const bool inherited {!mEnforced && store != nullptr && store->isInherited(mKey)};
    if (inherited) {
        mProfileControl->selectEntryByObject(sProfileDefaultToken);
    }
    else {
        Settings::Value effective;
        if (Settings::getInstance()->currentValue(mKey, effective)) {
            const std::string effectiveText {ProfileSettings::formatValueText(effective)};
            bool matched {false};
            for (int index {0}; index < mProfileControl->getNumEntries(); ++index) {
                if (mProfileControl->getEntryObject(index) == effectiveText) {
                    mProfileControl->selectEntryByObject(effectiveText);
                    matched = true;
                    break;
                }
            }
            if (!matched && mProfileControl->getNumEntries() > 0)
                mProfileControl->selectEntry(mEnforced && mProfileControl->getNumEntries() > 1 ? 1 :
                                                                                                 0);
        }
    }
    mProfileInitial = mProfileControl->getSelected();
    positionRowControl(0, mProfileControl);
}

void GuiSettingScopeDialog::positionRowControl(const std::size_t rowIndex,
                                               const std::shared_ptr<GuiComponent>& control)
{
    if (control == nullptr || mRows.size() <= rowIndex)
        return;
    const glm::vec4& rect {mRows[rowIndex].rect};
    const float inset {sRowTextInset * mScale};
    const float maxControlWidth {rect.z * 0.50f};
    if (control->getSize().x > maxControlWidth)
        control->setSize(maxControlWidth, control->getSize().y);
    const glm::vec2 size {control->getSize()};
    control->setPosition(rect.x + rect.z - inset - size.x, rect.y + (rect.w - size.y) / 2.0f);
}

void GuiSettingScopeDialog::updateRowVisuals()
{
    for (std::size_t index {0}; index < mRows.size(); ++index) {
        const bool focused {static_cast<int>(index) == mFocus};
        const bool enforcedRow0 {index == 0 && mEnforced};
        const float opacity {enforcedRow0 ? DISABLED_OPACITY : 1.0f};
        const Row& row {mRows[index]};
        if (row.label != nullptr) {
            row.label->setColor(focused ? mMenuColorButtonTextFocused : mMenuColorPrimary);
            row.label->setOpacity(opacity);
        }
        if (row.value != nullptr) {
            row.value->setColor(focused ? mMenuColorButtonTextFocused : mMenuColorSecondary);
            row.value->setOpacity(opacity);
        }
        if (row.control == mProfileControl && mProfileControl != nullptr) {
            mProfileControl->setEnabled(!mEnforced);
            mProfileControl->setOpacity(opacity);
        }
        if (row.control == mEnforcement && mEnforcement != nullptr) {
            const unsigned int switchColor {focused ? mMenuColorButtonTextFocused :
                                                      mMenuColorPrimary};
            mEnforcement->setOriginalColor(switchColor);
            mEnforcement->setChangedColor(switchColor);
            mEnforcement->setColorShift(switchColor);
        }
    }
}

bool GuiSettingScopeDialog::input(InputConfig* config, Input input)
{
    if (mFocus >= 0 && static_cast<std::size_t>(mFocus) < mRows.size()) {
        Row& active {mRows[static_cast<std::size_t>(mFocus)]};
        if (active.control != nullptr && active.control->getEnabled() &&
            !config->isMappedLike("up", input) && !config->isMappedLike("down", input) &&
            !config->isMappedTo("b", input)) {
            if (active.control->input(config, input)) {
                if (active.control == mProfileControl)
                    positionRowControl(0, mProfileControl);
                else if (active.control == mDeviceControl)
                    positionRowControl(1, mDeviceControl);
                updateRowVisuals();
                return true;
            }
        }
    }

    if (input.value == 0)
        return false;

    if (config->isMappedTo("b", input)) {
        delete this;
        return true;
    }

    if (config->isMappedLike("up", input)) {
        if (mFocus > 0) {
            --mFocus;
            updateRowVisuals();
            updateHelpPrompts();
        }
        return true;
    }

    if (config->isMappedLike("down", input)) {
        if (mFocus + 1 < static_cast<int>(mRows.size())) {
            ++mFocus;
            updateRowVisuals();
            updateHelpPrompts();
        }
        return true;
    }

    if (config->isMappedTo("a", input) && mFocus >= 0 &&
        static_cast<std::size_t>(mFocus) < mRows.size()) {
        if (mRows[static_cast<std::size_t>(mFocus)].onAccept)
            mRows[static_cast<std::size_t>(mFocus)].onAccept();
        return true;
    }

    return true;
}

void GuiSettingScopeDialog::update(int deltaTime)
{
    if (mProfileControl != nullptr) {
        mProfileControl->update(deltaTime);
        positionRowControl(0, mProfileControl);
    }
    if (mDeviceControl != nullptr) {
        mDeviceControl->update(deltaTime);
        positionRowControl(1, mDeviceControl);
    }
    GuiComponent::update(deltaTime);
}

void GuiSettingScopeDialog::render(const glm::mat4& parentTrans)
{
    const glm::mat4 trans {parentTrans * getTransform()};
    const float border {std::max(1.0f, 1.0f * mRenderer->getScreenResolutionModifier())};
    const unsigned int focusedFill {isLightMenuScheme() ? mMenuColorButtonFocused :
                                                          mMenuColorSelector};
    mBackground.render(trans);

    mRenderer->setMatrix(trans);
    mRenderer->drawRect(0.0f, mTitleDividerY, mSize.x, border, mMenuColorSeparators,
                        mMenuColorSeparators);
    if (mSectionDividerY > 0.0f) {
        mRenderer->drawRect(0.0f, mSectionDividerY, mSize.x, border, mMenuColorSeparators,
                            mMenuColorSeparators);
    }

    for (std::size_t index {0}; index < mRows.size(); ++index) {
        const glm::vec4& rect {mRows[index].rect};
        const bool focused {static_cast<int>(index) == mFocus};
        const unsigned int fill {focused ? focusedFill : mMenuColorButtonFlatUnfocused};
        const unsigned int outline {focused ? mMenuColorScrollIndicators : mMenuColorSeparators};
        mRenderer->drawRect(rect.x, rect.y, rect.z, rect.w, outline, outline);
        mRenderer->drawRect(rect.x + border, rect.y + border, rect.z - border * 2.0f,
                            rect.w - border * 2.0f, fill, fill);
    }

    renderChildren(trans);
}

std::vector<HelpPrompt> GuiSettingScopeDialog::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    if (mFocus >= 0 && static_cast<std::size_t>(mFocus) < mRows.size()) {
        const Row& active {mRows[static_cast<std::size_t>(mFocus)]};
        if (active.control != nullptr && active.control->getEnabled()) {
            prompts = active.control->getHelpPrompts();
        }
        else if (active.onAccept) {
            prompts.emplace_back("a", _("Select"));
        }
    }
    if (mRows.size() > 1)
        prompts.emplace_back("up/down", _("Choose"));
    prompts.emplace_back("b", _("Back"));
    return prompts;
}

std::string GuiSettingScopeDialog::sceneState() const
{
    return "setting-scope key=" + mKey + " enforce=" +
           (mEnforcement == nullptr ? "unavailable" : mEnforcement->getState() ? "on" : "off");
}

bool GuiSettingScopeDialog::publishDefault(const std::optional<std::string>& value,
                                           const std::string& summary)
{
    applyPendingProfileChange();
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
    if (mEnforcement != nullptr)
        mEnforcement->setState(mEnforced);
    setControlValue(mDeviceControl, mDeviceInitial, type);
    if (mDeviceControl != nullptr) {
        mDeviceInitial = controlValue(mDeviceControl, type);
        positionRowControl(1, mDeviceControl);
    }
    if (!accepted || !readError.empty()) {
        if (error.empty())
            error = readError;
        refreshProfileControl();
        updateRowVisuals();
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
    if (mProfileControl != nullptr) {
        refreshProfileControl();
    }
    else if (!mRows.empty() && mRows[0].value != nullptr) {
        Settings::Value effective;
        if (mEnforced && Settings::getInstance()->currentValue(mKey, effective))
            mRows[0].value->setText(ProfileSettings::formatValueText(effective));
        else
            mRows[0].value->setText(mDeviceInitial);
    }
    updateRowVisuals();
    return true;
}
