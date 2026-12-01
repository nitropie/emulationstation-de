//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileChooser.h
//
//  The boot chooser (design section 9): one tile per declared profile, in catalog order, with the
//  avatar and display name read from that profile's metadata. The last successful profile is
//  highlighted, but a selection is always required: there is no timeout, no auto-pick and no way
//  out, because the supervisor treats a chooser exit without a selection as a startup failure.
//  Two confirmed power buttons sit below the grid when ShowChooserPowerMenu is enabled.
//

#ifndef ES_APP_GUIS_GUI_PROFILE_CHOOSER_H
#define ES_APP_GUIS_GUI_PROFILE_CHOOSER_H

#include "GuiComponent.h"
#include "components/ImageComponent.h"
#include "components/TextComponent.h"
#include "profiles/ProfileChooserController.h"
#include "profiles/ProfileChooserModel.h"

#include <memory>
#include <string>
#include <vector>

class GuiProfileChooser : public GuiComponent
{
public:
    explicit GuiProfileChooser(ProfileChooser::Model model);

    void render(const glm::mat4& parentTrans) override;
    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

    // The focus and entry names as one line, for the native UI test driver. Rendering does not
    // use it; it is only read while a UI scenario is active.
    std::string sceneState() const;

private:
    void buildTiles();
    void buildPowerButtons();
    void refreshFocus();
    void showNotice();
    std::string noticeHeadline() const;
    void select(const int index);
    void confirmPower(ProfileChooser::Controller::PowerAction action);
    void executePowerAction(bool shutdown);
    float scale() const;
    float tileSize() const;
    float tileGap() const;
    float nameHeight() const;
    float gridTop() const;
    glm::vec2 tilePosition(int index) const;
    glm::vec2 namePosition(int index) const;
    glm::vec2 powerPosition(bool reboot) const;

    ProfileChooser::Model mModel;
    ProfileChooser::Controller mController;
    std::vector<std::shared_ptr<ImageComponent>> mTiles;
    std::vector<std::shared_ptr<TextComponent>> mNames;
    std::shared_ptr<TextComponent> mTitle;
    std::shared_ptr<TextComponent> mHint;
    std::shared_ptr<TextComponent> mMessage;
    std::shared_ptr<TextComponent> mNoticeDetail;
    std::shared_ptr<TextComponent> mShutdownButton;
    std::shared_ptr<TextComponent> mRebootButton;
    bool mPowerActionsEnabled {false};
    bool mSelectionSent {false};
    float mWidth {1280.0f};
    float mHeight {720.0f};
};

#endif // ES_APP_GUIS_GUI_PROFILE_CHOOSER_H
