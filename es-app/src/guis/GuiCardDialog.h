//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiCardDialog.h
//
//  A reusable dark card dialog: uppercase title, up to two centred body lines,
//  one or two buttons (first focused). Used by the profile dialogs here and by
//  the settings/factory-reset dialogs in .23/.24.
//

#ifndef ES_APP_GUIS_GUI_CARD_DIALOG_H
#define ES_APP_GUIS_GUI_CARD_DIALOG_H

#include "GuiComponent.h"
#include "components/BackgroundComponent.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class Renderer;
class TextComponent;

class GuiCardDialog : public GuiComponent
{
public:
    struct Button {
        std::string label;
        std::function<void()> action;
        bool destructive {false};
    };

    GuiCardDialog(std::string title,
                  std::vector<std::string> bodyLines,
                  std::vector<Button> buttons);

    bool input(InputConfig* config, Input input) override;
    void render(const glm::mat4& parentTrans) override;
    void onSizeChanged() override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    void activate(int index);

    Renderer* mRenderer;
    BackgroundComponent mBackground;
    std::string mTitle;
    std::vector<std::string> mBody;
    std::vector<Button> mButtons;
    std::shared_ptr<TextComponent> mTitleText;
    std::vector<std::shared_ptr<TextComponent>> mBodyText;
    std::vector<std::shared_ptr<TextComponent>> mButtonText;
    std::vector<glm::vec4> mButtonRects;
    int mFocus {0};
};

#endif // ES_APP_GUIS_GUI_CARD_DIALOG_H
