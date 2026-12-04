//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSignupPasscodeChoice.cpp
//

#include "guis/GuiSignupPasscodeChoice.h"

#include "InputConfig.h"
#include "components/TextComponent.h"
#include "guis/CardDraw.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
    constexpr float sCardWidth {620.0f};
    constexpr float sCardHeight {260.0f};
    constexpr float sCardRadius {8.0f};
    // Row centres and the button row, measured from the top of the card at 1280x720.
    constexpr float sTitleCenter {55.0f};
    constexpr float sBodyFirstCenter {111.0f};
    constexpr float sBodySecondCenter {137.0f};
    constexpr float sButtonTop {173.0f};
    constexpr float sButtonHeight {52.0f};
    constexpr float sButtonWidth {236.0f};
    constexpr float sButtonGap {20.0f};
    constexpr float sButtonRadius {6.0f};
    constexpr float sTitleFontSize {29.0f};
    constexpr float sBodyFontSize {16.0f};
    constexpr float sButtonFontSize {18.0f};

    constexpr unsigned int sCardFill {0x26262BFF};
    constexpr unsigned int sCardBorder {0x505059FF};
    constexpr unsigned int sTitleColor {0xFAFAFAFF};
    constexpr unsigned int sBodyColor {0xC9C9CFFF};
    constexpr unsigned int sMutedColor {0x8F8F98FF};
    constexpr unsigned int sFocusFill {0xFAFAFAFF};
    constexpr unsigned int sFocusText {0x18181AFF};
    constexpr unsigned int sIdleFill {0x303036FF};
    constexpr unsigned int sIdleBorder {0x4C4C56FF};
    constexpr unsigned int sIdleText {0xFAFAFAFF};
} // namespace

GuiSignupPasscodeChoice::GuiSignupPasscodeChoice(std::function<void()> onSetPasscode,
                                                 std::function<void()> onSkip,
                                                 std::function<void()> onBack)
    : mRenderer {Renderer::getInstance()}
    , mOnSet {std::move(onSetPasscode)}
    , mOnSkip {std::move(onSkip)}
    , mOnBack {std::move(onBack)}
{
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    mTitle = std::make_shared<TextComponent>(_("PROTECT YOUR PROFILE?"),
                                             Font::get(sTitleFontSize * scale), sTitleColor,
                                             ALIGN_CENTER, ALIGN_CENTER);
    mBodyFirst = std::make_shared<TextComponent>(
        _("Set a button passcode to require at login or kiosk exit."),
        Font::get(sBodyFontSize * scale), sBodyColor, ALIGN_CENTER, ALIGN_CENTER);
    mBodySecond = std::make_shared<TextComponent>(
        _("You can add or change this later in Security settings."),
        Font::get(sBodyFontSize * scale), sMutedColor, ALIGN_CENTER, ALIGN_CENTER);
    mSetLabel = std::make_shared<TextComponent>(_("SET PASSCODE"),
                                                Font::get(sButtonFontSize * scale), sFocusText,
                                                ALIGN_CENTER, ALIGN_CENTER);
    mSkipLabel = std::make_shared<TextComponent>(_("SKIP FOR NOW"),
                                                 Font::get(sButtonFontSize * scale), sIdleText,
                                                 ALIGN_CENTER, ALIGN_CENTER);

    addChild(mTitle.get());
    addChild(mBodyFirst.get());
    addChild(mBodySecond.get());
    addChild(mSetLabel.get());
    addChild(mSkipLabel.get());

    // The card is the mock's fixed 620x260 at 1280x720, narrower on a small screen.
    setSize(std::round(std::min(sCardWidth * scale, mRenderer->getScreenWidth() * 0.9f)),
            std::round(sCardHeight * scale));
    setPosition(std::round((mRenderer->getScreenWidth() - mSize.x) / 2.0f),
                std::round((mRenderer->getScreenHeight() - mSize.y) / 2.0f));
    layout();
}

void GuiSignupPasscodeChoice::layout()
{
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    // The text components size themselves from their text; centring is done here, so a longer
    // translation stays centred.
    const auto centre = [this](const std::shared_ptr<TextComponent>& text, const float centerY) {
        text->setPosition(std::round((mSize.x - text->getSize().x) / 2.0f),
                          std::round(centerY - text->getSize().y / 2.0f));
    };
    centre(mTitle, sTitleCenter * scale);
    centre(mBodyFirst, sBodyFirstCenter * scale);
    centre(mBodySecond, sBodySecondCenter * scale);

    const float buttonWidth {sButtonWidth * scale};
    const float buttonHeight {sButtonHeight * scale};
    const float total {buttonWidth * 2.0f + sButtonGap * scale};
    const float left {(mSize.x - total) / 2.0f};
    const float top {sButtonTop * scale};
    for (int index {0}; index < 2; ++index) {
        const std::shared_ptr<TextComponent>& label {index == 0 ? mSetLabel : mSkipLabel};
        const float buttonX {left + index * (buttonWidth + sButtonGap * scale)};
        label->setPosition(std::round(buttonX + (buttonWidth - label->getSize().x) / 2.0f),
                           std::round(top + (buttonHeight - label->getSize().y) / 2.0f));
        label->setColor(index == mFocus ? sFocusText : sIdleText);
    }
}

void GuiSignupPasscodeChoice::onSizeChanged()
{
    layout();
}

void GuiSignupPasscodeChoice::render(const glm::mat4& parentTrans)
{
    const glm::mat4 trans {parentTrans * getTransform()};
    const float scale {mRenderer->getScreenWidth() / sReferenceWidth};
    const float border {std::max(1.0f, 1.0f * scale)};
    mRenderer->setMatrix(trans);

    CardDraw::rounded(mRenderer, 0.0f, 0.0f, mSize.x, mSize.y, sCardRadius * scale, border,
                      sCardFill, sCardBorder);

    const float buttonWidth {sButtonWidth * scale};
    const float buttonHeight {sButtonHeight * scale};
    const float total {buttonWidth * 2.0f + sButtonGap * scale};
    const float left {(mSize.x - total) / 2.0f};
    for (int index {0}; index < 2; ++index) {
        const float x {std::round(left + index * (buttonWidth + sButtonGap * scale))};
        const bool focused {index == mFocus};
        CardDraw::rounded(mRenderer, x, std::round(sButtonTop * scale), buttonWidth, buttonHeight,
                          sButtonRadius * scale, border, focused ? sFocusFill : sIdleFill,
                          focused ? sFocusFill : sIdleBorder);
    }

    renderChildren(trans);
}

bool GuiSignupPasscodeChoice::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return true;
    if (config->isMappedLike("left", input)) {
        mFocus = 0;
        layout();
        return true;
    }
    if (config->isMappedLike("right", input)) {
        mFocus = 1;
        layout();
        return true;
    }
    if (config->isMappedTo("a", input)) {
        choose();
        return true;
    }
    if (config->isMappedTo("b", input)) {
        deleteMeAndCall(mOnBack ? mOnBack : mOnSkip);
        return true;
    }
    return true;
}

void GuiSignupPasscodeChoice::choose()
{
    deleteMeAndCall(mFocus == 0 ? mOnSet : mOnSkip);
}

std::vector<HelpPrompt> GuiSignupPasscodeChoice::getHelpPrompts()
{
    return {HelpPrompt("left/right", _("Choose")), HelpPrompt("a", _("Select")),
            HelpPrompt("b", _("Back"))};
}

void GuiSignupPasscodeChoice::deleteMeAndCall(const std::function<void()>& action)
{
    std::function<void()> callback {action};
    delete this;
    if (callback)
        callback();
}
