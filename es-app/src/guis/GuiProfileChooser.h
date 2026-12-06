//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfileChooser.h
//
//  The Linear-style boot chooser carousel: the most recently used profile first,
//  then the catalog order, Guest and New Profile. The chrome shows the clock and
//  the available connectivity; START opens the system menu.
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
    void update(int deltaTime) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

    // The focus and entry state as one line, for the native UI test driver.
    std::string sceneState() const;

private:
    void buildTiles();
    void updateCarouselLayout();
    void showNotice();
    void openSystemMenu();
    std::string noticeHeadline() const;
    void select(int index);
    void selectProfile(const std::string& targetId, const std::string& passcode);
    void publish(const SessionAction::Request& request);
    float scale() const;
    float focusedSize() const;
    float sideSize() const;
    float tileSizeFor(int index) const;
    glm::vec2 tilePosition(int index) const;
    glm::vec2 labelPosition(int index) const;
    void drawTile(const glm::mat4& trans, int index);

    ProfileChooser::Model mModel;
    int mFocus {0};
    float mAnimatedFocus {0.0f};
    bool mSelectionSent {false};
    float mWidth {1280.0f};
    float mHeight {720.0f};

    std::shared_ptr<TextComponent> mMessage;
    std::shared_ptr<TextComponent> mNoticeDetail;
    std::shared_ptr<TextComponent> mAdminBadge;
    std::vector<std::shared_ptr<ImageComponent>> mTiles;
    std::vector<std::shared_ptr<TextComponent>> mNames;

    std::shared_ptr<TextComponent> mClock;
    ImageComponent mWifi;
    ImageComponent mBluetooth;
    int mClockAccumulator {0};
    bool mTestClock {false};
};

#endif // ES_APP_GUIS_GUI_PROFILE_CHOOSER_H
