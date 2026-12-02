//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileChooser.h
//
//  The boot chooser screen.
//

#ifndef ES_APP_GUIS_GUI_PROFILE_CHOOSER_H
#define ES_APP_GUIS_GUI_PROFILE_CHOOSER_H

#include "GuiComponent.h"
#include "components/ImageComponent.h"
#include "components/TextComponent.h"
#include "profiles/ProfileChooserController.h"
#include "profiles/ProfileChooserModel.h"
#include "profiles/SessionAction.h"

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

    // The focus and entry state as one line, for the native UI test driver.
    std::string sceneState() const;

private:
    void buildPowerButtons();
    void buildTiles();
    void refreshFocus();
    void showNotice();
    std::string noticeHeadline() const;
    void select(int index);
    void selectProfile(const std::string& targetId, const std::string& passcode);
    void publish(const SessionAction::Request& request);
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
    bool mPowerActionsEnabled {false};
    bool mSelectionSent {false};
    float mWidth {1280.0f};
    float mHeight {720.0f};

    std::shared_ptr<TextComponent> mTitle;
    std::shared_ptr<TextComponent> mMessage;
    std::shared_ptr<TextComponent> mNoticeDetail;
    std::shared_ptr<TextComponent> mHint;
    std::shared_ptr<TextComponent> mShutdownButton;
    std::shared_ptr<TextComponent> mRebootButton;
    std::vector<std::shared_ptr<ImageComponent>> mTiles;
    std::vector<std::shared_ptr<TextComponent>> mNames;
};

#endif // ES_APP_GUIS_GUI_PROFILE_CHOOSER_H
