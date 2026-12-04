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

#include <functional>
#include <memory>
#include <vector>

class Renderer;
class TextComponent;

class GuiSignupPasscodeChoice : public GuiComponent
{
public:
    // B closes the dialog through onBack when given, otherwise it skips.
    GuiSignupPasscodeChoice(std::function<void()> onSetPasscode,
                            std::function<void()> onSkip,
                            std::function<void()> onBack = nullptr);

    bool input(InputConfig* config, Input input) override;
    void render(const glm::mat4& parentTrans) override;
    void onSizeChanged() override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    void layout();
    void choose();
    void deleteMeAndCall(const std::function<void()>& action);

    Renderer* mRenderer;
    std::shared_ptr<TextComponent> mTitle;
    std::shared_ptr<TextComponent> mBodyFirst;
    std::shared_ptr<TextComponent> mBodySecond;
    std::shared_ptr<TextComponent> mSetLabel;
    std::shared_ptr<TextComponent> mSkipLabel;
    std::function<void()> mOnSet;
    std::function<void()> mOnSkip;
    std::function<void()> mOnBack;
    // 0 is SET PASSCODE, 1 is SKIP FOR NOW.
    int mFocus {0};
};

#endif // ES_APP_GUIS_GUI_SIGNUP_PASSCODE_CHOICE_H
