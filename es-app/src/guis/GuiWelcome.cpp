//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiWelcome.cpp
//

#include "guis/GuiWelcome.h"

#include "SystemStatus.h"
#include "Window.h"
#include "guis/CardDraw.h"
#include "guis/GuiChooserSystemMenu.h"
#include "guis/GuiOnboarding.h"
#include "renderers/Renderer.h"
#include "views/ViewController.h"
#include "utils/LocalizationUtil.h"
#include "utils/TimeUtil.h"

#include <cstdlib>

#include <algorithm>

namespace
{
    constexpr unsigned int sCanvasColor {0x373737FF};
    constexpr unsigned int sTextColor {0xFAFAFAFF};
    constexpr unsigned int sDimTextColor {0xA8A8AEFF};
    constexpr unsigned int sLineColor {0x9A9AA0FF};
    constexpr float sLogoHeight {170.0f};
    constexpr unsigned int sCtaFill {0xFAFAFAFF};
    constexpr unsigned int sCtaText {0x1A1A1AFF};
} // namespace

GuiWelcome::GuiWelcome()
{
    mWidth = Renderer::getInstance()->getScreenWidth();
    mHeight = Renderer::getInstance()->getScreenHeight();
    setPosition(0.0f, 0.0f);
    setSize(mWidth, mHeight);

    const float s {scale()};

    mLogo.setImage(":/graphics/nitropie.svg");
    // Keep the SVG's aspect; 2x the previous area (height x sqrt(2)), centred.
    const float logoHeight {sLogoHeight * s};
    mLogo.setResize(0.0f, logoHeight);
    mLogo.setPosition(0.0f, 174.0f * s);
    addChild(&mLogo);

    mHeading = std::make_shared<TextComponent>(_("Welcome"), Font::get(FONT_SIZE_MEDIUM),
                                               sTextColor, ALIGN_CENTER, ALIGN_CENTER,
                                               glm::ivec2 {0, 0},
                                               glm::vec3 {0.0f, 358.0f * s, 0.0f},
                                               glm::vec2 {mWidth, 30.0f * s});
    addChild(mHeading.get());

    mBody = std::make_shared<TextComponent>(_("Create a profile to get started."),
                                            Font::get(FONT_SIZE_MEDIUM), sDimTextColor,
                                            ALIGN_CENTER, ALIGN_CENTER, glm::ivec2 {0, 0},
                                            glm::vec3 {0.0f, 400.0f * s, 0.0f},
                                            glm::vec2 {mWidth, 30.0f * s});
    addChild(mBody.get());

    // The label sits at the left of the bar and the arrow at the right, as in the mock.
    mCta = std::make_shared<TextComponent>(_("CREATE NEW PROFILE"), Font::get(FONT_SIZE_MEDIUM),
                                           sCtaText, ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0},
                                           glm::vec3 {(mWidth - 420.0f * s) / 2.0f + 24.0f * s,
                                                      468.0f * s, 0.0f},
                                           glm::vec2 {360.0f * s, 42.0f * s});
    addChild(mCta.get());
    mCtaArrow = std::make_shared<TextComponent>(
        "\u203A", Font::get(FONT_SIZE_MEDIUM), sCtaText, ALIGN_RIGHT, ALIGN_CENTER,
        glm::ivec2 {0, 0},
        glm::vec3 {(mWidth - 420.0f * s) / 2.0f + 420.0f * s - 24.0f * s - 24.0f * s,
                   468.0f * s, 0.0f},
        glm::vec2 {24.0f * s, 42.0f * s});
    addChild(mCtaArrow.get());

    mClock = std::make_shared<TextComponent>(
        std::getenv("ES_DE_UI_TEST_SCRIPT") != nullptr ?
            std::string {"00:00"} :
            Utils::Time::timeToString(Utils::Time::now(), "%H:%M"),
        Font::get(FONT_SIZE_SMALL),
        sDimTextColor, ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0},
        glm::vec3 {24.0f * s, 14.0f * s, 0.0f}, glm::vec2 {160.0f * s, 22.0f * s});
    addChild(mClock.get());

    mWifi.setImage(":/graphics/systemstatus/wifi.svg");
    mWifi.setResize(0.0f, 18.0f * s);
    mWifi.setPosition(mWidth - 58.0f * s, 16.0f * s);
    mWifi.setVisible(false);
    addChild(&mWifi);
    mBluetooth.setImage(":/graphics/systemstatus/bluetooth.svg");
    mBluetooth.setResize(0.0f, 18.0f * s);
    mBluetooth.setPosition(mWidth - 30.0f * s, 16.0f * s);
    mBluetooth.setVisible(false);
    addChild(&mBluetooth);

    const SystemStatus::Status status {SystemStatus::getInstance().getStatus(false)};
    mWifi.setVisible(status.hasWifi);
    mBluetooth.setVisible(status.hasBluetooth);
}

float GuiWelcome::scale() const
{
    return mHeight / 720.0f;
}

void GuiWelcome::openSystemMenu()
{
    // The chooser runs without a theme; use the same menu colours the settings
    // screens use, with a dark selector so the white row text stays readable.
    ViewController::getInstance()->setMenuColors();
    mMenuColorSelector = 0x3E3E46FF;
    mWindow->pushGui(new GuiChooserSystemMenu());
}

void GuiWelcome::createProfile()
{
    mWindow->pushGui(new GuiOnboarding(GuiOnboarding::Purpose::Onboarding));
}

bool GuiWelcome::input(InputConfig* config, Input input)
{
    if (input.value == 0)
        return false;
    if (config->isMappedTo("start", input)) {
        openSystemMenu();
        return true;
    }
    if (config->isMappedTo("a", input) || config->isMappedLike("down", input) ||
        config->isMappedLike("up", input)) {
        createProfile();
        return true;
    }
    return true;
}

void GuiWelcome::update(const int deltaTime)
{
    mTestClock = std::getenv("ES_DE_UI_TEST_SCRIPT") != nullptr;
    mClockAccumulator += deltaTime;
    if (mClockAccumulator >= 500) {
        mClockAccumulator = 0;
        if (!mTestClock)
            mClock->setText(Utils::Time::timeToString(Utils::Time::now(), "%H:%M"));
        const SystemStatus::Status status {SystemStatus::getInstance().getStatus(false)};
        mWifi.setVisible(status.hasWifi);
        mBluetooth.setVisible(status.hasBluetooth);
    }
    GuiComponent::update(deltaTime);
}

std::vector<HelpPrompt> GuiWelcome::getHelpPrompts()
{
    return {HelpPrompt("a", _("Select")), HelpPrompt("start", _("System menu"))};
}

std::string GuiWelcome::sceneState() const
{
    return "welcome focus=0";
}

void GuiWelcome::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float s {scale()};
    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, 0.0f, mWidth, mHeight, sCanvasColor, sCanvasColor);

    // Framing hairlines flanking the lockup.
    const float line {std::max(1.0f, 1.0f * s)};
    // The rules strike the lockup through its middle.
    const float ruleY {262.0f * s};
    renderer->drawRect(200.0f * s, ruleY, 220.0f * s, line, sLineColor, sLineColor);
    renderer->drawRect(860.0f * s, ruleY, 220.0f * s, line, sLineColor, sLineColor);

    // The focused call to action: a white padded bar.
    CardDraw::roundedFill(renderer, (mWidth - 420.0f * s) / 2.0f, 460.0f * s, 420.0f * s,
                          58.0f * s, 6.0f * s, sCtaFill);

    // The SVG's natural width is known after the image resolves; centre it here.
    if (mLogo.getSize().x > 0.0f)
        mLogo.setPosition(std::round((mWidth - mLogo.getSize().x) / 2.0f), 174.0f * s);
    GuiComponent::render(trans);

    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, mHeight - 44.0f * s, mWidth, 44.0f * s, 0x000000FF, 0x000000FF);
    Window::getInstance()->renderHelpPromptsEarly();
}
