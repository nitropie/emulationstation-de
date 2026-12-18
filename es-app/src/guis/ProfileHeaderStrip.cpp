//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileHeaderStrip.cpp
//

#include "guis/ProfileHeaderStrip.h"

#include "profiles/ProfileMode.h"
#include "profiles/ProfileRbac.h"
#include "renderers/Renderer.h"
#include "resources/Font.h"
#include "utils/LocalizationUtil.h"
#include "views/ViewController.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr float sReferenceWidth {1280.0f};
} // namespace

float ProfileHeaderStrip::height() const
{
    // The bar is twice a menu row tall, so the avatar and the badge breathe.
    return 2.0f * Font::get(FONT_SIZE_MEDIUM)->getHeight();
}

ProfileHeaderStrip::ProfileHeaderStrip(std::string displayName,
                                       std::string avatarPath,
                                       const Badge badge,
                                       const float width)
    : mDisplayName {std::move(displayName)}
    , mAvatarPath {std::move(avatarPath)}
    , mBadge {badge}
{
    const float s {Renderer::getInstance()->getScreenWidth() / sReferenceWidth};
    setSize(width, height());

    mName = std::make_shared<TextComponent>(mDisplayName, Font::get(FONT_SIZE_MEDIUM,
                                                                   FONT_PATH_BOLD),
                                            mMenuColorTitle, ALIGN_LEFT, ALIGN_CENTER);
    addChild(mName.get());

    std::string badgeText;
    switch (mBadge) {
        case Badge::Admin:
            badgeText = std::string {_("ADMIN")} + "  " + ViewController::SHIELD_CHAR;
            break;
        case Badge::Guest:
            badgeText = _("GUEST");
            break;
        case Badge::Kiosk:
            badgeText = _("KIOSK");
            break;
        case Badge::None:
            break;
    }
    if (!badgeText.empty()) {
        mBadgeText = std::make_shared<TextComponent>(
            badgeText, Font::get(FONT_SIZE_SMALL), mMenuColorPrimary, ALIGN_CENTER, ALIGN_CENTER,
            glm::ivec2 {0, 0}, glm::vec3 {0.0f, 0.0f, 0.0f},
            glm::vec2 {108.0f * s, 24.0f * s});
        addChild(mBadgeText.get());
    }
}

std::shared_ptr<ProfileHeaderStrip> ProfileHeaderStrip::current(const float width)
{
    std::string name;
    std::string avatar;
    if (ProfileMode::metadata() != nullptr) {
        name = ProfileMode::metadata()->displayName();
        if (ProfileMode::manifest() != nullptr)
            avatar = ProfileMode::manifest()->pathFor(
                ProfileMode::manifest()->displayFor(ProfileMode::metadata()->avatarId()));
    }
    const ProfileRbac::Role role {ProfileRbac::permanentRole()};
    const Badge badge {ProfileRbac::isKiosk() ? Badge::Kiosk :
                        role == ProfileRbac::Role::Admin ? Badge::Admin :
                                                           Badge::None};
    auto strip = std::make_shared<ProfileHeaderStrip>(name, avatar, badge, width);
    // The main menu can stay open beneath PROFILE INFO; the header follows the
    // committed metadata instead of the values it was built with.
    strip->mIsLive = true;
    return strip;
}

std::shared_ptr<ProfileHeaderStrip> ProfileHeaderStrip::guest(const float width)
{
    std::string avatar;
    if (ProfileMode::manifest() != nullptr) {
        if (const ProfileAvatars::AvatarEntry* entry =
                ProfileMode::manifest()->find("trenchcoat"))
            avatar = ProfileMode::manifest()->pathFor(*entry);
        else
            avatar = ProfileMode::manifest()->pathFor(
                ProfileMode::manifest()->displayFor(ProfileMode::manifest()->defaultId()));
    }
    return std::make_shared<ProfileHeaderStrip>(_("Guest"), avatar, Badge::Guest, width);
}

void ProfileHeaderStrip::render(const glm::mat4& parentTrans)
{
    Renderer* renderer {Renderer::getInstance()};
    const glm::mat4 trans {parentTrans * getTransform()};
    const float s {renderer->getScreenWidth() / sReferenceWidth};
    renderer->setMatrix(trans);

    if (mIsLive && ProfileMode::metadata() != nullptr) {
        const std::string& name {ProfileMode::metadata()->displayName()};
        if (name != mDisplayName) {
            mDisplayName = name;
            mName->setText(name);
        }
        if (ProfileMode::manifest() != nullptr) {
            const ProfileAvatars::AvatarEntry& entry {
                ProfileMode::manifest()->displayFor(ProfileMode::metadata()->avatarId())};
            mAvatarPath = ProfileMode::manifest()->pathFor(entry);
        }
    }

    // Match the list's horizontal padding so the header lines up with the rows below.
    const float listPadding {20.0f * (1.778f / renderer->getScreenAspectRatio()) *
                             renderer->getScreenWidthModifier()};
    const float edge {listPadding / 2.0f};

    // Avatar swatch. It stays square: a custom strip cannot know the theme background it would
    // have to mask the corners with, and a mismatched mask shows as a halo.
    const float avatarSize {52.0f * s};
    const float avatarX {edge};
    const float avatarY {(mSize.y - avatarSize) / 2.0f};
    renderer->drawRect(avatarX, avatarY, avatarSize, avatarSize, mMenuColorButtonFlatUnfocused,
                       mMenuColorButtonFlatUnfocused);
    if (!mAvatarPath.empty()) {
        mAvatar.setImage(mAvatarPath);
        mAvatar.setResize(avatarSize, avatarSize);
        mAvatar.setPosition(avatarX, avatarY);
        mAvatar.render(trans);
        renderer->setMatrix(trans);
    }
    mName->setPosition(avatarX + avatarSize + 14.0f * s,
                       std::round((mSize.y - mName->getSize().y) / 2.0f));
    mName->render(trans);
    renderer->setMatrix(trans);

    if (mBadgeText != nullptr) {
        const float badgeWidth {148.0f * s};
        const float badgeHeight {40.0f * s};
        const float badgeX {mSize.x - badgeWidth - edge};
        const float badgeY {(mSize.y - badgeHeight) / 2.0f};
        const float line {std::max(1.0f, renderer->getScreenResolutionModifier())};
        renderer->drawRect(badgeX, badgeY, badgeWidth, line, mMenuColorSeparators,
                           mMenuColorSeparators);
        renderer->drawRect(badgeX, badgeY + badgeHeight - line, badgeWidth, line,
                           mMenuColorSeparators, mMenuColorSeparators);
        renderer->drawRect(badgeX, badgeY, line, badgeHeight, mMenuColorSeparators,
                           mMenuColorSeparators);
        renderer->drawRect(badgeX + badgeWidth - line, badgeY, line, badgeHeight,
                           mMenuColorSeparators, mMenuColorSeparators);
        mBadgeText->setSize(badgeWidth, badgeHeight);
        mBadgeText->setPosition(std::round(badgeX), std::round(badgeY));
        mBadgeText->render(trans);
    }
}
