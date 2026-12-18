//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  BadgedGlyphComponent.h
//
//  Main glyph with a smaller badge glyph raised at its upper right, aligned to
//  the row font and baseline for use next to menu row labels.
//

#ifndef ES_CORE_COMPONENTS_BADGED_GLYPH_COMPONENT_H
#define ES_CORE_COMPONENTS_BADGED_GLYPH_COMPONENT_H

#include "GuiComponent.h"
#include "resources/Font.h"

#include <memory>
#include <string>

class TextComponent;

class BadgedGlyphComponent : public GuiComponent
{
public:
    BadgedGlyphComponent(const std::string& mainGlyph,
                         const std::string& badgeGlyph,
                         const std::shared_ptr<Font>& rowFont,
                         unsigned int color = 0x000000FF);

    void setColor(unsigned int color) override;

    std::string getMainGlyph() const;
    std::string getBadgeGlyph() const;
    glm::vec2 getMainGlyphPosition() const;
    glm::vec2 getBadgeGlyphPosition() const;

private:
    std::shared_ptr<TextComponent> mMainGlyph;
    std::shared_ptr<TextComponent> mBadgeGlyph;
};

#endif // ES_CORE_COMPONENTS_BADGED_GLYPH_COMPONENT_H
