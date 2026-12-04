//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiSignupPasscodeChoice.h
//
//  The self-signup passcode gate: a dedicated centred dialog before the
//  unified passcode prompt, with SET PASSCODE focused first. The first admin
//  never sees it; its passcode is mandatory.
//

#ifndef ES_APP_GUIS_GUI_SIGNUP_PASSCODE_CHOICE_H
#define ES_APP_GUIS_GUI_SIGNUP_PASSCODE_CHOICE_H

#include "GuiComponent.h"
#include "components/BackgroundComponent.h"
#include "components/ComponentGrid.h"

#include <functional>
#include <memory>

class ButtonComponent;
class Renderer;
class TextComponent;

class GuiSignupPasscodeChoice : public GuiComponent
{
public:
    GuiSignupPasscodeChoice(std::function<void()> onSetPasscode,
                            std::function<void()> onSkip);

    bool input(InputConfig* config, Input input) override;
    void onSizeChanged() override;

private:
    void deleteMeAndCall(const std::function<void()>& action);

    Renderer* mRenderer;
    BackgroundComponent mBackground;
    ComponentGrid mGrid;
    std::shared_ptr<TextComponent> mTitle;
    std::shared_ptr<TextComponent> mBodyFirst;
    std::shared_ptr<TextComponent> mBodySecond;
    std::shared_ptr<ComponentGrid> mButtonGrid;
    std::shared_ptr<ButtonComponent> mSetButton;
    std::function<void()> mOnSkip;
};

#endif // ES_APP_GUIS_GUI_SIGNUP_PASSCODE_CHOICE_H
