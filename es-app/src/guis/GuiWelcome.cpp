//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiWelcome.cpp
//

#include "guis/GuiWelcome.h"

#include "SystemStatus.h"
#include "UiTestDriver.h"
#include "Window.h"
#include "guis/GuiChooserSystemMenu.h"
#include "guis/GuiOnboarding.h"
#include "renderers/Renderer.h"
#include "utils/LocalizationUtil.h"
#include "utils/TimeUtil.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr unsigned int sCanvasColor {0x373737FF};
    constexpr unsigned int sTextColor {0xFAFAFAFF};
    constexpr unsigned int sDimTextColor {0xA8A8AEFF};
    constexpr unsigned int sLineColor {0x9A9AA0FF};
    constexpr float sLogoHeight {170.0f};
} // namespace

GuiWelcome::GuiWelcome()
{
    mWidth = Renderer::getInstance()->getScreenWidth();
    mHeight = Renderer::getInstance()->getScreenHeight();
    setPosition(0.0f, 0.0f);
    setSize(mWidth, mHeight);

    const float s {scale()};

    mLogo.setImage(Window::getSplashImagePath());
    mLogo.setResize(0.0f, sLogoHeight * s);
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

    mCta = std::make_shared<ButtonComponent>(
        _("CREATE NEW PROFILE"), _("Select"), [this] { createProfile(); });
    mCta->setSize(std::round(420.0f * s), std::round(52.0f * s));
    mCta->setPosition(std::round((mWidth - mCta->getSize().x) / 2.0f), std::round(460.0f * s));
    mCta->onFocusGained();
    addChild(mCta.get());

    mClock = std::make_shared<TextComponent>(
        UiTest::isActive() ?
            std::string {"00:00"} :
            Utils::Time::timeToString(Utils::Time::now(), "%H:%M"),
        Font::get(FONT_SIZE_SMALL), sDimTextColor, ALIGN_LEFT, ALIGN_CENTER, glm::ivec2 {0, 0},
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
    if (config->isMappedTo("a", input)) {
        createProfile();
        return true;
    }
    return true;
}

void GuiWelcome::update(const int deltaTime)
{
    mTestClock = UiTest::isActive();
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
    return "welcome focus=0 cta=" + (mCta != nullptr ? mCta->getText() : std::string());
}

void GuiWelcome::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float s {scale()};
    renderer->setMatrix(trans);
    renderer->drawRect(0.0f, 0.0f, mWidth, mHeight, sCanvasColor, sCanvasColor);
    renderer->drawRect(0.0f, mHeight - 44.0f * s, mWidth, 44.0f * s, 0x000000FF, 0x000000FF);

    const float line {std::max(1.0f, s)};
    const float ruleY {262.0f * s};
    renderer->drawRect(200.0f * s, ruleY, 220.0f * s, line, sLineColor, sLineColor);
    renderer->drawRect(860.0f * s, ruleY, 220.0f * s, line, sLineColor, sLineColor);

    if (mLogo.getSize().x > 0.0f)
        mLogo.setPosition(std::round((mWidth - mLogo.getSize().x) / 2.0f), 174.0f * s);
    GuiComponent::render(trans);

    if (Window::getInstance()->peekGui() == this)
        Window::getInstance()->renderHelpPromptsEarly();
}
