//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiWelcome.h
//
//  The zero-profile Welcome screen: the NitroPie lockup, the create-a-profile
//  call to action and the START system menu.
//

#ifndef ES_APP_GUIS_GUI_WELCOME_H
#define ES_APP_GUIS_GUI_WELCOME_H

#include "GuiComponent.h"
#include "components/ImageComponent.h"
#include "components/TextComponent.h"

#include <memory>

class GuiWelcome : public GuiComponent
{
public:
    GuiWelcome();

    void render(const glm::mat4& parentTrans) override;
    bool input(InputConfig* config, Input input) override;
    void update(int deltaTime) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

    std::string sceneState() const;

private:
    void openSystemMenu();
    void createProfile();
    float scale() const;

    float mWidth {1280.0f};
    float mHeight {720.0f};
    std::shared_ptr<TextComponent> mClock;
    std::shared_ptr<TextComponent> mHeading;
    std::shared_ptr<TextComponent> mBody;
    std::shared_ptr<TextComponent> mCta;
    std::shared_ptr<TextComponent> mCtaArrow;
    ImageComponent mLogo;
    ImageComponent mWifi;
    ImageComponent mBluetooth;
    int mClockAccumulator {0};
    bool mTestClock {false};
};

#endif // ES_APP_GUIS_GUI_WELCOME_H
