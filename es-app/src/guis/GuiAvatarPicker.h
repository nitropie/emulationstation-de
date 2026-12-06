//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiAvatarPicker.h
//
//  The shared 4x4 avatar picker dialog. Reads a loaded manifest and reports the
//  chosen id; the caller owns the flow around it. Reused by the New Profile
//  flow and by PROFILE INFO.
//

#ifndef ES_APP_GUIS_GUI_AVATAR_PICKER_H
#define ES_APP_GUIS_GUI_AVATAR_PICKER_H

#include "GuiComponent.h"
#include "components/BackgroundComponent.h"
#include "components/ImageComponent.h"
#include "components/TextComponent.h"
#include "profiles/AvatarManifest.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class GuiAvatarPicker : public GuiComponent
{
public:
    // `onChosen` receives the manifest id; `onBack` runs when the caller's flow
    // should step back. The dialog deletes itself before either callback.
    GuiAvatarPicker(ProfileAvatars::Manifest manifest,
                    std::string selectedId,
                    std::function<void(const std::string&)> onChosen,
                    std::function<void()> onBack);

    void render(const glm::mat4& parentTrans) override;
    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

    std::string sceneState() const;

private:
    void refreshFocus();
    float scale() const;
    glm::vec2 tilePosition(int index) const;
    int columns() const;
    int visibleRows() const;
    void ensureFocusVisible();

    BackgroundComponent mBackground;
    ProfileAvatars::Manifest mManifest;
    std::string mSelectedId;
    std::function<void(const std::string&)> mOnChosen;
    std::function<void()> mOnBack;
    float mTileSize {96.0f};
    float mTileGap {14.0f};
    float mGridLeft {0.0f};
    float mGridTop {0.0f};
    float mTitleDividerY {0.0f};
    int mFocus {0};
    int mScrollRow {0};
    std::vector<std::shared_ptr<ImageComponent>> mTiles;
    std::shared_ptr<TextComponent> mHeading;
};

#endif // ES_APP_GUIS_GUI_AVATAR_PICKER_H
