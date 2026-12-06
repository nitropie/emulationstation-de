//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileLayout.h
//
//  Pure geometry for the PROFILE screen: the avatar grid and the rows below it. The
//  configuration history row and the labels depend on the number of avatar rows, so they must
//  be placed after the manifest is known; a position computed before the tiles exist lands
//  inside the grid and hides the row behind the avatars. No GUI comes from this file, so the
//  rules can be tested in the plain es-app harness.
//

#ifndef ES_APP_PROFILES_PROFILE_LAYOUT_H
#define ES_APP_PROFILES_PROFILE_LAYOUT_H

namespace ProfileLayout
{
    // 720p reference metrics. Every caller scales these by its own factor.
    constexpr float sAvatarLabelGap {10.0f};
    constexpr float sAvatarLabelHeight {32.0f};
    constexpr float sHistoryGap {10.0f};
    constexpr float sHistoryHeight {42.0f};
    constexpr float sMessageGap {10.0f};
    constexpr float sMessageHeight {32.0f};
    constexpr float sHintTop {636.0f};
    constexpr float sHintHeight {28.0f};

    // Number of tile rows for `avatarCount` avatars laid out `columns` per row. Zero avatars
    // take no rows.
    int gridRows(int avatarCount, int columns);

    // The y coordinate of the last tile's bottom edge: the grid starts at `gridTop` and leaves
    // `gap` between rows. Zero avatars leave the grid at `gridTop`.
    float gridBottom(int avatarCount, int columns, float gridTop, float tileSize, float gap);

    struct Rows {
        float avatarLabelTop;
        float avatarLabelHeight;
        float historyTop;
        float historyHeight;
        float messageTop;
        float messageHeight;
        float hintTop;
        float hintHeight;
    };

    // The vertical stack below the avatar grid at `scale`. The history row is skipped when it
    // is not visible; the message then follows the avatar label directly.
    Rows rows(int avatarCount,
              int columns,
              float gridTop,
              float tileSize,
              float gap,
              float scale,
              bool hasHistory);
} // namespace ProfileLayout

#endif // ES_APP_PROFILES_PROFILE_LAYOUT_H
