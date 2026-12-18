//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  BadgedGlyphComponent.cpp
//

#include "components/BadgedGlyphComponent.h"

#include "components/TextComponent.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr float sBadgeScale {0.6f};
    constexpr float sBadgeHorizontalAnchor {0.6f};
    constexpr float sBadgeVerticalLift {0.15f};
} // namespace

BadgedGlyphComponent::BadgedGlyphComponent(const std::string& mainGlyph,
                                           const std::string& badgeGlyph,
                                           const std::shared_ptr<Font>& rowFont,
                                           const unsigned int color)
{
    const std::shared_ptr<Font> badgeFont {
        Font::get(rowFont->getSize() * sBadgeScale, rowFont->getPath())};
    mMainGlyph = std::make_shared<TextComponent>(mainGlyph, rowFont, color, ALIGN_LEFT,
                                                 ALIGN_CENTER, glm::ivec2 {1, 0});
    mBadgeGlyph = std::make_shared<TextComponent>(badgeGlyph, badgeFont, color, ALIGN_LEFT,
                                                  ALIGN_CENTER, glm::ivec2 {1, 0});

    const glm::vec2 mainSize {mMainGlyph->getSize()};
    const glm::vec2 badgeSize {mBadgeGlyph->getSize()};
    const float badgeX {std::round(mainSize.x * sBadgeHorizontalAnchor)};
    const float badgeY {-std::round(badgeSize.y * sBadgeVerticalLift)};
    mMainGlyph->setPosition(0.0f, 0.0f);
    mBadgeGlyph->setPosition(badgeX, badgeY);

    addChild(mMainGlyph.get());
    addChild(mBadgeGlyph.get());
    setSize(std::max(mainSize.x, badgeX + badgeSize.x), mainSize.y);
}

void BadgedGlyphComponent::setColor(const unsigned int color)
{
    GuiComponent::setColor(color);
    if (mMainGlyph)
        mMainGlyph->setColor(color);
    if (mBadgeGlyph)
        mBadgeGlyph->setColor(color);
}

std::string BadgedGlyphComponent::getMainGlyph() const { return mMainGlyph->getValue(); }

std::string BadgedGlyphComponent::getBadgeGlyph() const { return mBadgeGlyph->getValue(); }

glm::vec2 BadgedGlyphComponent::getMainGlyphPosition() const { return mMainGlyph->getPosition(); }

glm::vec2 BadgedGlyphComponent::getBadgeGlyphPosition() const { return mBadgeGlyph->getPosition(); }
