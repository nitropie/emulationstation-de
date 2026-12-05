//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiProfile.h
//
//  PROFILE INFO: the display name and avatar of the live profile, committed
//  together over the session socket when the screen is left.
//

#ifndef ES_APP_GUIS_GUI_PROFILE_H
#define ES_APP_GUIS_GUI_PROFILE_H

#include "guis/GuiSettings.h"
#include "profiles/ProfileInfoDraft.h"

#include <memory>
#include <string>

class ImageComponent;

class Window;

class GuiProfile : public GuiSettings
{
public:
    GuiProfile();
    ~GuiProfile() override;

    std::string sceneState() const;

private:
    void openNameEditor();
    void openAvatarPicker();
    void commitOnExit();
    void buildRows();
    void refreshValues();
    void setMessage(const std::string& text, bool isError);

    Window* mWindow;
    std::unique_ptr<ProfileInfoDraft> mDraft;
    std::shared_ptr<TextComponent> mMessage;
    std::shared_ptr<TextComponent> mDisplayNameValue;
    std::shared_ptr<ImageComponent> mAvatarValue;
};

#endif // ES_APP_GUIS_GUI_PROFILE_H
