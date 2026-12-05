//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  CardDraw.h
//
//  Small shape helpers for the passcode card and the self-signup choice: filled and
//  hollow circles with a uniform stroke, and rounded rectangles with a clean border.
//  Everything is composed from opaque rectangles, so the shapes need no textures.
//

#ifndef ES_APP_GUIS_CARD_DRAW_H
#define ES_APP_GUIS_CARD_DRAW_H

#include "renderers/Renderer.h"

#include <algorithm>
#include <cmath>

namespace CardDraw
{
    // A filled circle, or a ring whose stroke has the same thickness all around. The caller sets
    // the renderer matrix first.
    inline void circle(Renderer* renderer,
                       const float centerX,
                       const float centerY,
                       const float radius,
                       const float thickness,
                       const bool filled,
                       const unsigned int color)
    {
        const int rows {static_cast<int>(std::ceil(radius * 2.0f))};
        const float inner {radius - thickness};
        for (int row {0}; row < rows; ++row) {
            const float offset {static_cast<float>(row) + 0.5f - radius};
            if (std::abs(offset) >= radius)
                continue;
            const float outerHalf {std::sqrt(radius * radius - offset * offset)};
            const float y {centerY - radius + static_cast<float>(row)};
            if (filled || inner <= 0.0f || std::abs(offset) >= inner) {
                renderer->drawRect(centerX - outerHalf, y, outerHalf * 2.0f, 1.0f, color, color);
                continue;
            }
            const float innerHalf {std::sqrt(inner * inner - offset * offset)};
            renderer->drawRect(centerX - outerHalf, y, outerHalf - innerHalf, 1.0f, color, color);
            renderer->drawRect(centerX + innerHalf, y, outerHalf - innerHalf, 1.0f, color, color);
        }
    }

    // A filled rounded rectangle.
    inline void roundedFill(Renderer* renderer,
                            const float x,
                            const float y,
                            const float width,
                            const float height,
                            const float radius,
                            const unsigned int color)
    {
        const float corner {std::max(0.0f, std::min({radius, width / 2.0f, height / 2.0f}))};
        renderer->drawRect(x + corner, y, width - corner * 2.0f, height, color, color);
        renderer->drawRect(x, y + corner, width, height - corner * 2.0f, color, color);
        if (corner <= 0.0f)
            return;
        circle(renderer, x + corner, y + corner, corner, 0.0f, true, color);
        circle(renderer, x + width - corner, y + corner, corner, 0.0f, true, color);
        circle(renderer, x + corner, y + height - corner, corner, 0.0f, true, color);
        circle(renderer, x + width - corner, y + height - corner, corner, 0.0f, true, color);
    }

    // A rounded rectangle with a border: the border colour fills the outline and the fill is
    // inset by the border width, so the stroke is even along the sides and around the corners.
    inline void rounded(Renderer* renderer,
                        const float x,
                        const float y,
                        const float width,
                        const float height,
                        const float radius,
                        const float borderWidth,
                        const unsigned int fill,
                        const unsigned int border)
    {
        roundedFill(renderer, x, y, width, height, radius, border);
        roundedFill(renderer, x + borderWidth, y + borderWidth, width - borderWidth * 2.0f,
                    height - borderWidth * 2.0f, radius - borderWidth, fill);
    }

    // The horizontal inset of a rounded rectangle's edge at the vertical offset `y` (pixel
    // centre) from its top, for a rectangle of height `height` and corner radius `radius`.
    inline float cornerInset(const float y, const float height, const float radius)
    {
        const float corner {std::max(0.0f, std::min(radius, height / 2.0f))};
        float distance {0.0f};
        if (y < corner)
            distance = corner - y;
        else if (y > height - corner)
            distance = y - (height - corner);
        else
            return 0.0f;
        if (distance >= corner)
            return corner;
        return corner - std::sqrt(corner * corner - distance * distance);
    }

    // Paints the four corner areas outside a rounded rectangle in `color`. Used over square
    // images on a solid background, where it rounds the image corners.
    inline void cornerMask(Renderer* renderer,
                           const float x,
                           const float y,
                           const float width,
                           const float height,
                           const float radius,
                           const unsigned int color)
    {
        const int rows {static_cast<int>(std::ceil(std::min(radius, height / 2.0f)))};
        for (int row {0}; row < rows; ++row) {
            const float inset {cornerInset(static_cast<float>(row) + 0.5f, height, radius)};
            if (inset <= 0.0f)
                continue;
            const float top {y + static_cast<float>(row)};
            const float bottom {y + height - static_cast<float>(row) - 1.0f};
            renderer->drawRect(x, top, inset, 1.0f, color, color);
            renderer->drawRect(x + width - inset, top, inset, 1.0f, color, color);
            renderer->drawRect(x, bottom, inset, 1.0f, color, color);
            renderer->drawRect(x + width - inset, bottom, inset, 1.0f, color, color);
        }
    }

    // Only the outline of a rounded rectangle, drawn over whatever is behind it (for example
    // an image). The stroke has the same thickness along the sides and around the corners.
    inline void roundedOutline(Renderer* renderer,
                               const float x,
                               const float y,
                               const float width,
                               const float height,
                               const float radius,
                               const float borderWidth,
                               const unsigned int color)
    {
        const int rows {static_cast<int>(std::ceil(height))};
        for (int row {0}; row < rows; ++row) {
            const float centre {static_cast<float>(row) + 0.5f};
            const float outer {cornerInset(centre, height, radius)};
            const float rowY {y + static_cast<float>(row)};
            if (centre < borderWidth || centre > height - borderWidth) {
                renderer->drawRect(x + outer, rowY, width - outer * 2.0f, 1.0f, color, color);
                continue;
            }
            const float inner {borderWidth + cornerInset(centre - borderWidth,
                                                         height - borderWidth * 2.0f,
                                                         radius - borderWidth)};
            renderer->drawRect(x + outer, rowY, std::max(1.0f, inner - outer), 1.0f, color, color);
            renderer->drawRect(x + width - inner, rowY, std::max(1.0f, inner - outer), 1.0f,
                               color, color);
        }
    }
} // namespace CardDraw

#endif // ES_APP_GUIS_CARD_DRAW_H
