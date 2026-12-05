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
#include "guis/CardDraw.h"
#include "guis/GuiMsgBox.h"
#include "guis/GuiSettings.h"
#include "guis/GuiTextEditKeyboardPopup.h"
#include "guis/GuiTextEditPopup.h"
#include "profiles/DeviceSettingsStore.h"
#include "profiles/HistoryRefreshApply.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/SessionAction.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
    constexpr float sCardWidth {610.0f};
    constexpr float sCardRadius {8.0f};
    constexpr float sRowRadius {6.0f};
    constexpr float sSidePadding {24.0f};
    constexpr float sRowTextInset {16.0f};
    constexpr float sTitleBarHeight {68.0f};
    constexpr float sSectionTopPadding {16.0f};
    constexpr float sSectionHeaderHeight {18.0f};
    constexpr float sHeaderToRowGap {10.0f};
    constexpr float sRowHeight {46.0f};
    constexpr float sRowGap {8.0f};
    constexpr float sSectionBottomPadding {18.0f};
    constexpr float sCardBottomPadding {24.0f};

    constexpr unsigned int sCardFill {0x1C1C22FF};
    constexpr unsigned int sCardBorder {0x4A4A54FF};
    constexpr unsigned int sDividerColor {0x383842FF};
    constexpr unsigned int sTitleColor {0xFAFAFAFF};
    constexpr unsigned int sSectionHeaderColor {0x9A9AA4FF};
    constexpr unsigned int sRowFill {0x26262EFF};
    constexpr unsigned int sRowBorder {0x34343EFF};
    constexpr unsigned int sRowTextColor {0xE4E4EAFF};
    constexpr unsigned int sRowValueColor {0xA8A8B4FF};
    constexpr unsigned int sRowDisabledColor {0x787884FF};
    constexpr unsigned int sFocusLightFill {0xFAFAFAFF};
    constexpr unsigned int sFocusLightText {0x18181AFF};
    constexpr unsigned int sFocusLightValue {0x3A3A44FF};
    constexpr unsigned int sFocusDarkFill {0x2E2E3CFF};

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
    const float rowHeight {sRowHeight * s};
    const float textInset {sRowTextInset * s};

    mTitleDividerY = std::round(sTitleBarHeight * s);
    mTitleText = std::make_shared<TextComponent>(
        labelForKey(mKey), Font::get(25.0f * s), sTitleColor, ALIGN_CENTER, ALIGN_CENTER,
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
            _("THIS SETTING IS NOT MANAGED"), Font::get(18.0f * s), sRowTextColor, ALIGN_LEFT,
            ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
            glm::vec2 {rowWidth * 0.65f, rowHeight});
        row.value = std::make_shared<TextComponent>(
            _("NOT AVAILABLE"), Font::get(16.0f * s), sRowValueColor, ALIGN_RIGHT, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {rowX + rowWidth * 0.65f, y, 0.0f},
            glm::vec2 {rowWidth * 0.35f - textInset, rowHeight});
        addChild(row.label.get());
        addChild(row.value.get());
        mRows.push_back(std::move(row));

        setSize(width, std::round(y + rowHeight + sCardBottomPadding * s));
        setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                    (mRenderer->getScreenHeight() * 0.94f - mSize.y) / 2.0f);
        updateRowVisuals();
        return;
    }

    const std::string currentText {ProfileSettings::formatValueText(current)};
    mFactoryValue = ProfileSettings::formatValueText(compiled);
    mType = type;
    std::optional<DeviceSettings::Setting> committed;
    std::string error;
    const bool haveDefaults {readDefault(mKey, committed, error)};
    const bool admin {ProfileRbac::canManageGlobalPrivileged(ProfileRbac::current()) &&
                      haveDefaults};
    mDeviceInitial = committed ? committed->value : mFactoryValue;
    mEnforced = committed && committed->enforced;
    std::string defaultText {mDeviceInitial};
    if (!haveDefaults) {
        const auto* store {ProfileMode::settingsStore()};
        Settings::Value seeded;
        if (store != nullptr && store->seedValue(mKey, seeded))
            defaultText = ProfileSettings::formatValueText(seeded);
    }

    auto addHeader = [&](const std::string& text, const float y) {
        auto header = std::make_shared<TextComponent>(
            text, Font::get(13.0f * s), sSectionHeaderColor, ALIGN_LEFT, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {rowX, y, 0.0f},
            glm::vec2 {rowWidth, sSectionHeaderHeight * s});
        addChild(header.get());
        mSectionHeaders.push_back(std::move(header));
    };

    float y {mTitleDividerY + sSectionTopPadding * s};
    addHeader(_("MY PROFILE"), y);
    y += sSectionHeaderHeight * s + sHeaderToRowGap * s;

    {
        Row row;
        row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
        row.label = std::make_shared<TextComponent>(
            _("USE DEVICE DEFAULT"), Font::get(18.0f * s), sRowTextColor, ALIGN_LEFT, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
            glm::vec2 {rowWidth * 0.62f, rowHeight});
        row.value = std::make_shared<TextComponent>(
            mEnforced ? currentText : defaultText, Font::get(18.0f * s), sRowValueColor,
            ALIGN_RIGHT, ALIGN_CENTER, glm::ivec2 {0, 0},
            glm::vec3 {rowX + rowWidth * 0.62f, y, 0.0f},
            glm::vec2 {rowWidth * 0.38f - textInset, rowHeight});
        row.onAccept = [this, control, type] {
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
        };
        addChild(row.label.get());
        addChild(row.value.get());
        mRows.push_back(std::move(row));
    }

    y += rowHeight + sSectionBottomPadding * s;

    if (admin) {
        mSectionDividerY = std::round(y);
        y = mSectionDividerY + sSectionTopPadding * s;
        addHeader(std::string {_("DEVICE")} + "  \uf132", y);
        y += sSectionHeaderHeight * s + sHeaderToRowGap * s;

        {
            std::shared_ptr<GuiComponent> deviceControl {cloneControl(control, defaultText)};
            Row row;
            row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
            row.label = std::make_shared<TextComponent>(
                _("DEFAULT VALUE"), Font::get(18.0f * s), sRowTextColor, ALIGN_LEFT, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
                glm::vec2 {rowWidth * 0.48f, rowHeight});
            addChild(row.label.get());
            if (deviceControl != nullptr) {
                if (auto slider = std::dynamic_pointer_cast<SliderComponent>(deviceControl))
                    slider->setSize(180.0f * s, rowHeight * 0.6f);
                row.control = deviceControl;
                row.darkFocusPill = true;
                addChild(deviceControl.get());
                mApplyDevice = true;
                mDeviceControl = deviceControl;
                mDeviceInitial = controlValue(mDeviceControl, mType);
            }
            else {
                row.value = std::make_shared<TextComponent>(
                    defaultText, Font::get(18.0f * s), sRowValueColor, ALIGN_RIGHT, ALIGN_CENTER,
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
                _("ENFORCE AS POLICY"), Font::get(18.0f * s), sRowTextColor, ALIGN_LEFT,
                ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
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
            const std::string copyText {currentText.empty() ?
                                            _("COPY MY CURRENT VALUE") :
                                            _("COPY MY CURRENT VALUE") + std::string {" ("} +
                                                currentText + ")"};
            Row row;
            row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
            row.label = std::make_shared<TextComponent>(
                copyText, Font::get(18.0f * s), sRowTextColor, ALIGN_LEFT, ALIGN_CENTER,
                glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
                glm::vec2 {rowWidth - textInset * 2.0f, rowHeight});
            row.onAccept = [this, currentText] {
                publishDefault(currentText, "Copy profile value");
            };
            addChild(row.label.get());
            mRows.push_back(std::move(row));
            y += rowHeight + sRowGap * s;
        }

        {
            Row row;
            row.rect = glm::vec4 {rowX, y, rowWidth, rowHeight};
            row.label = std::make_shared<TextComponent>(
                _("RESET TO FACTORY DEFAULT"), Font::get(18.0f * s), sRowTextColor, ALIGN_LEFT,
                ALIGN_CENTER, glm::ivec2 {0, 0}, glm::vec3 {rowX + textInset, y, 0.0f},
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
    setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                (mRenderer->getScreenHeight() * 0.94f - mSize.y) / 2.0f);
    positionDeviceControl();
    updateRowVisuals();
}

GuiSettingScopeDialog::~GuiSettingScopeDialog()
{
    if (mApplyDevice && mDeviceControl != nullptr) {
        const std::string value {controlValue(mDeviceControl, mType)};
        // Opening and closing the dialog must not publish an unchanged default.
        if (value != mDeviceInitial)
            publishDefault(value, "Device default");
    }
}

void GuiSettingScopeDialog::positionDeviceControl()
{
    if (mDeviceControl == nullptr || mRows.size() <= 1)
        return;
    const glm::vec4& rect {mRows[1].rect};
    const float inset {sRowTextInset * mScale};
    const float maxControlWidth {rect.z * 0.50f};
    if (mDeviceControl->getSize().x > maxControlWidth)
        mDeviceControl->setSize(maxControlWidth, mDeviceControl->getSize().y);
    const glm::vec2 size {mDeviceControl->getSize()};
    mDeviceControl->setPosition(rect.x + rect.z - inset - size.x,
                                rect.y + (rect.w - size.y) / 2.0f);
}

void GuiSettingScopeDialog::updateRowVisuals()
{
    for (std::size_t index {0}; index < mRows.size(); ++index) {
        const bool focused {static_cast<int>(index) == mFocus};
        const bool enforcedRow0 {index == 0 && mEnforced};
        const Row& row {mRows[index]};
        if (row.label != nullptr) {
            if (focused && !row.darkFocusPill)
                row.label->setColor(enforcedRow0 ? sFocusLightValue : sFocusLightText);
            else if (focused)
                row.label->setColor(sTitleColor);
            else
                row.label->setColor(enforcedRow0 ? sRowDisabledColor : sRowTextColor);
        }
        if (row.value != nullptr) {
            if (focused && !row.darkFocusPill)
                row.value->setColor(sFocusLightValue);
            else if (focused)
                row.value->setColor(sTitleColor);
            else
                row.value->setColor(enforcedRow0 ? sRowDisabledColor : sRowValueColor);
        }
        if (row.control == mEnforcement && mEnforcement != nullptr) {
            const unsigned int switchColor {focused ? sFocusLightText : sRowTextColor};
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
        if (active.control != nullptr && !config->isMappedLike("up", input) &&
            !config->isMappedLike("down", input) && !config->isMappedTo("b", input)) {
            if (active.control->input(config, input)) {
                if (active.control == mDeviceControl)
                    positionDeviceControl();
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
    if (mDeviceControl != nullptr) {
        mDeviceControl->update(deltaTime);
        positionDeviceControl();
    }
    GuiComponent::update(deltaTime);
}

void GuiSettingScopeDialog::render(const glm::mat4& parentTrans)
{
    const glm::mat4 trans {parentTrans * getTransform()};
    const float s {mScale};
    const float border {std::max(1.0f, 1.0f * s)};
    const float focusBorder {std::max(2.0f, 2.0f * s)};
    mRenderer->setMatrix(trans);

    CardDraw::rounded(mRenderer, 0.0f, 0.0f, mSize.x, mSize.y, sCardRadius * s, border, sCardFill,
                      sCardBorder);
    mRenderer->drawRect(border, mTitleDividerY, mSize.x - border * 2.0f, border, sDividerColor,
                        sDividerColor);
    if (mSectionDividerY > 0.0f) {
        mRenderer->drawRect(border, mSectionDividerY, mSize.x - border * 2.0f, border,
                            sDividerColor, sDividerColor);
    }

    for (std::size_t index {0}; index < mRows.size(); ++index) {
        const glm::vec4& rect {mRows[index].rect};
        const bool focused {static_cast<int>(index) == mFocus};
        if (focused && mRows[index].darkFocusPill) {
            CardDraw::rounded(mRenderer, rect.x, rect.y, rect.z, rect.w, sRowRadius * s,
                              focusBorder, sFocusDarkFill, sFocusLightFill);
        }
        else if (focused) {
            CardDraw::roundedFill(mRenderer, rect.x, rect.y, rect.z, rect.w, sRowRadius * s,
                                  sFocusLightFill);
        }
        else {
            CardDraw::rounded(mRenderer, rect.x, rect.y, rect.z, rect.w, sRowRadius * s, border,
                              sRowFill, sRowBorder);
        }
    }

    renderChildren(trans);
}

std::vector<HelpPrompt> GuiSettingScopeDialog::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    if (mFocus >= 0 && static_cast<std::size_t>(mFocus) < mRows.size()) {
        const Row& active {mRows[static_cast<std::size_t>(mFocus)]};
        if (active.control != nullptr) {
            prompts = active.control->getHelpPrompts();
        }
        else {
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
        positionDeviceControl();
    }
    if (!accepted || !readError.empty()) {
        if (error.empty())
            error = readError;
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
    if (!mRows.empty() && mRows[0].value != nullptr) {
        Settings::Value effective;
        if (mEnforced && Settings::getInstance()->currentValue(mKey, effective))
            mRows[0].value->setText(ProfileSettings::formatValueText(effective));
        else
            mRows[0].value->setText(mDeviceInitial);
    }
    updateRowVisuals();
    return true;
}
