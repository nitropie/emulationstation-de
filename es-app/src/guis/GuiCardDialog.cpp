//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiCardDialog.cpp
//

#include "guis/GuiCardDialog.h"

#include "components/TextComponent.h"
#include "guis/CardDraw.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
    constexpr float sPadding {32.0f};
    constexpr float sTitleHeight {30.0f};
    constexpr float sLineHeight {25.0f};
    constexpr float sButtonHeight {44.0f};
    constexpr float sButtonGap {12.0f};
    constexpr unsigned int sCardFill {0x1C1C22FF};
    constexpr unsigned int sCardBorder {0x4A4A54FF};
    constexpr unsigned int sTitleColor {0xFAFAFAFF};
    constexpr unsigned int sBodyColor {0xB0B0B8FF};
    constexpr unsigned int sButtonFill {0xFAFAFAFF};
    constexpr unsigned int sButtonText {0x18181AFF};
} // namespace

GuiCardDialog::GuiCardDialog(std::string title,
                             std::vector<std::string> bodyLines,
                             std::vector<Button> buttons)
    : mRenderer {Renderer::getInstance()}
    , mTitle {std::move(title)}
    , mBody {std::move(bodyLines)}
    , mButtons {std::move(buttons)}
{
    if (mButtons.empty())
        mButtons.push_back({_("OK"), nullptr});

    const bool destructive {mButtons.size() == 2 && mButtons.front().destructive};
    if (destructive)
        mFocus = 1;
    const float s {mRenderer->getScreenWidth() / sReferenceWidth};
    const float width {(destructive ? 500.0f : 380.0f) * s};
    float height {sPadding * s + sTitleHeight * s};
    if (!mBody.empty())
        height += 10.0f * s + static_cast<float>(mBody.size()) * sLineHeight * s;
    height += 18.0f * s + sButtonHeight * s + sPadding * s;
    setSize(std::round(width), std::round(height));
    setPosition((mRenderer->getScreenWidth() - mSize.x) / 2.0f,
                (mRenderer->getScreenHeight() * 0.94f - mSize.y) / 2.0f);

    // Every text is laid out in an explicit box: the dialog is small and fixed, and measuring a
    // live TextComponent would make the layout depend on the theme's font scaling.
    const float innerWidth {mSize.x - sPadding * 2.0f * s};
    float y {sPadding * s};
    mTitleText = std::make_shared<TextComponent>(
        mTitle, Font::get(25.0f * s), sTitleColor, ALIGN_CENTER, ALIGN_CENTER,
        glm::ivec2 {0, 0}, glm::vec3 {sPadding * s, y, 0.0f},
        glm::vec2 {innerWidth, sTitleHeight * s});
    addChild(mTitleText.get());
    y += sTitleHeight * s + 10.0f * s;

    for (const std::string& line : mBody) {
        mBodyText.push_back(std::make_shared<TextComponent>(
            line, Font::get(16.0f * s), sBodyColor, ALIGN_CENTER, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {sPadding * s, y, 0.0f},
            glm::vec2 {innerWidth, sLineHeight * s}));
        addChild(mBodyText.back().get());
        y += sLineHeight * s;
    }

    y = mSize.y - sPadding * s - sButtonHeight * s;
    const float available {(innerWidth - sButtonGap * s *
                                                static_cast<float>(mButtons.size() - 1)) /
                           static_cast<float>(mButtons.size())};
    const float buttonWidth {std::min((destructive ? 196.0f : 160.0f) * s, available)};
    float x {(mSize.x - (buttonWidth * static_cast<float>(mButtons.size()) +
                         sButtonGap * s * static_cast<float>(mButtons.size() - 1))) /
             2.0f};
    for (const Button& button : mButtons) {
        mButtonText.push_back(std::make_shared<TextComponent>(
            button.label, Font::get(18.0f * s), sButtonText, ALIGN_CENTER, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {x, y, 0.0f},
            glm::vec2 {buttonWidth, sButtonHeight * s}));
        addChild(mButtonText.back().get());
        mButtonRects.emplace_back(x, y, buttonWidth, sButtonHeight * s);
        x += buttonWidth + sButtonGap * s;
    }
}

void GuiCardDialog::onSizeChanged()
{
}

void GuiCardDialog::activate(const int index)
{
    if (index < 0 || index >= static_cast<int>(mButtons.size()))
        return;
    std::function<void()> action {mButtons[static_cast<std::size_t>(index)].action};
    delete this;
    if (action)
        action();
}

bool GuiCardDialog::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return false;
    if (config->isMappedLike("left", input)) {
        mFocus = std::max(0, mFocus - 1);
        return true;
    }
    if (config->isMappedLike("right", input)) {
        mFocus = std::min(static_cast<int>(mButtons.size()) - 1, mFocus + 1);
        return true;
    }
    if (config->isMappedTo("a", input)) {
        activate(mFocus);
        return true;
    }
    if (config->isMappedTo("b", input)) {
        activate(static_cast<int>(mButtons.size()) - 1);
        return true;
    }
    return true;
}

std::vector<HelpPrompt> GuiCardDialog::getHelpPrompts()
{
    std::vector<HelpPrompt> prompts;
    if (mButtons.size() > 1)
        prompts.emplace_back("left/right", _("Choose"));
    prompts.emplace_back("a", _("Select"));
    prompts.emplace_back("b", _("Back"));
    return prompts;
}

void GuiCardDialog::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float s {renderer->getScreenWidth() / sReferenceWidth};
    renderer->setMatrix(trans);
    CardDraw::rounded(renderer, 0.0f, 0.0f, mSize.x, mSize.y, 6.0f * s,
                      std::max(1.0f, 1.0f * s), sCardFill, sCardBorder);

    for (std::size_t index {0}; index < mButtonRects.size(); ++index) {
        const glm::vec4& rect {mButtonRects[index]};
        if (mButtons[index].destructive) {
            CardDraw::roundedFill(renderer, rect.x, rect.y, rect.z, rect.w, 6.0f * s,
                                  0xD94B43FF);
            if (static_cast<int>(index) == mFocus)
                CardDraw::roundedOutline(renderer, rect.x, rect.y, rect.z, rect.w, 6.0f * s,
                                         std::max(1.0f, s), sTitleColor);
        }
        else if (static_cast<int>(index) == mFocus)
            CardDraw::roundedFill(renderer, rect.x, rect.y, rect.z, rect.w, 6.0f * s,
                                  sButtonFill);
        else
            CardDraw::roundedOutline(renderer, rect.x, rect.y, rect.z, rect.w, 6.0f * s,
                                     std::max(1.0f, 1.0f * s), sCardBorder);
        mButtonText[index]->setColor(static_cast<int>(index) == mFocus &&
                                             !mButtons[index].destructive ?
                                         sButtonText :
                                         sTitleColor);
    }

    renderChildren(trans);
}
