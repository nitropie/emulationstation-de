//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSignupPasscodeChoice.cpp
//

#include "guis/GuiSignupPasscodeChoice.h"

#include "components/ButtonComponent.h"
#include "components/MenuComponent.h"
#include "components/TextComponent.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
    constexpr float sWidth {560.0f};
    constexpr float sPadding {28.0f};
    constexpr unsigned int sMutedColor {0xB0B0B8FF};
} // namespace

GuiSignupPasscodeChoice::GuiSignupPasscodeChoice(std::function<void()> onSetPasscode,
                                                 std::function<void()> onSkip)
    : mRenderer {Renderer::getInstance()}
    , mGrid {glm::ivec2 {1, 4}}
    , mOnSkip {std::move(onSkip)}
{
    mTitle = std::make_shared<TextComponent>(_("PROTECT YOUR PROFILE?"),
                                             Font::get(FONT_SIZE_LARGE), mMenuColorPrimary,
                                             ALIGN_CENTER, ALIGN_CENTER);
    mBodyFirst = std::make_shared<TextComponent>(
        _("SET A PASSCODE TO KEEP THIS PROFILE PRIVATE."), Font::get(FONT_SIZE_MEDIUM),
        sMutedColor, ALIGN_CENTER, ALIGN_CENTER);
    mBodySecond = std::make_shared<TextComponent>(_("YOU CAN ADD OR CHANGE IT LATER."),
                                                  Font::get(FONT_SIZE_MEDIUM), sMutedColor,
                                                  ALIGN_CENTER, ALIGN_CENTER);

    mGrid.setEntry(mTitle, glm::ivec2 {0, 0}, false, false);
    mGrid.setEntry(mBodyFirst, glm::ivec2 {0, 1}, false, false);
    mGrid.setEntry(mBodySecond, glm::ivec2 {0, 2}, false, false);

    mSetButton = std::make_shared<ButtonComponent>(
        _("SET PASSCODE"), _("SET PASSCODE"),
        std::bind(&GuiSignupPasscodeChoice::deleteMeAndCall, this, onSetPasscode));
    std::shared_ptr<ButtonComponent> skipButton {std::make_shared<ButtonComponent>(
        _("SKIP FOR NOW"), _("SKIP FOR NOW"),
        std::bind(&GuiSignupPasscodeChoice::deleteMeAndCall, this, mOnSkip))};
    mButtonGrid = MenuComponent::makeButtonGrid({mSetButton, skipButton});
    mGrid.setEntry(mButtonGrid, glm::ivec2 {0, 3}, true, false);

    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    const float padding {sPadding * scale};
    // The card has to fit the widest row, not just the reference width, or a
    // longer translation overflows it.
    const float content {std::max({mTitle->getSize().x, mBodyFirst->getSize().x,
                                   mBodySecond->getSize().x, mButtonGrid->getSize().x})};
    const float width {std::min(std::max(sWidth * scale, content + padding * 2.0f),
                                mRenderer->getScreenWidth() * 0.9f)};
    const float gap {8.0f * scale};
    const float height {padding + mTitle->getSize().y + gap + mBodyFirst->getSize().y + gap +
                        mBodySecond->getSize().y + gap * 2.0f + mButtonGrid->getSize().y +
                        padding};
    setSize(std::round(width), std::round(height));

    // Button columns are sized by the shared button grid; the grid row itself
    // takes the buttons' height.
    mGrid.setRowHeightPerc(0, (mTitle->getSize().y + gap) / mSize.y);
    mGrid.setRowHeightPerc(1, (mBodyFirst->getSize().y + gap) / mSize.y);
    mGrid.setRowHeightPerc(2, (mBodySecond->getSize().y + gap * 2.0f) / mSize.y);
    mGrid.setSize(mSize.x - padding * 2.0f, mSize.y - padding * 2.0f);
    mGrid.setPosition(padding, padding);

    setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                (mRenderer->getScreenHeight() - mSize.y) / 2.0f);

    addChild(&mBackground);
    addChild(&mGrid);

    // The dialog opens with SET PASSCODE focused.
    mGrid.setCursorTo(mSetButton);
}

void GuiSignupPasscodeChoice::onSizeChanged()
{
    mBackground.fitTo(mSize);
}

bool GuiSignupPasscodeChoice::input(InputConfig* config, Input input)
{
    if (input.value != 0 && config->isMappedTo("b", input)) {
        deleteMeAndCall(mOnSkip);
        return true;
    }
    return GuiComponent::input(config, input);
}

void GuiSignupPasscodeChoice::deleteMeAndCall(const std::function<void()>& action)
{
    std::function<void()> callback {action};
    delete this;
    if (callback)
        callback();
}
