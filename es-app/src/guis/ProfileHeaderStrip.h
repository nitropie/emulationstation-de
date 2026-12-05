//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileHeaderStrip.h
//
//  The active-profile header strip shared by the main, kiosk and guest menus:
//  avatar swatch, display name and an optional role/mode badge.
//

#ifndef ES_APP_GUIS_PROFILE_HEADER_STRIP_H
#define ES_APP_GUIS_PROFILE_HEADER_STRIP_H

#include "GuiComponent.h"
#include "components/ImageComponent.h"
#include "components/TextComponent.h"

#include <memory>
#include <string>

class ProfileHeaderStrip : public GuiComponent
{
public:
    enum class Badge { None, Admin, Guest, Kiosk };

    ProfileHeaderStrip(std::string displayName,
                       std::string avatarPath,
                       Badge badge,
                       float width);

    // The live profile (or kiosk mode) and the ephemeral Guest session.
    static std::shared_ptr<ProfileHeaderStrip> current(float width);
    static std::shared_ptr<ProfileHeaderStrip> guest(float width);

    void render(const glm::mat4& parentTrans) override;

    float height() const;

private:
    std::string mDisplayName;
    std::string mAvatarPath;
    Badge mBadge {Badge::None};
    bool mIsLive {false};
    ImageComponent mAvatar;
    std::shared_ptr<TextComponent> mName;
    std::shared_ptr<TextComponent> mBadgeText;
};

#endif // ES_APP_GUIS_PROFILE_HEADER_STRIP_H
