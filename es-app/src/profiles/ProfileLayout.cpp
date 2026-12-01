//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileLayout.cpp
//

#include "profiles/ProfileLayout.h"

namespace ProfileLayout
{
    int gridRows(const int avatarCount, const int columns)
    {
        if (avatarCount <= 0 || columns <= 0)
            return 0;
        return (avatarCount - 1) / columns + 1;
    }

    float gridBottom(const int avatarCount,
                     const int columns,
                     const float gridTop,
                     const float tileSize,
                     const float gap)
    {
        const int rows {gridRows(avatarCount, columns)};
        if (rows == 0)
            return gridTop;
        return gridTop + rows * tileSize + (rows - 1) * gap;
    }

    Rows rows(const int avatarCount,
              const int columns,
              const float gridTop,
              const float tileSize,
              const float gap,
              const float scale,
              const bool hasHistory)
    {
        const float bottom {gridBottom(avatarCount, columns, gridTop, tileSize, gap)};
        Rows layout;
        layout.avatarLabelTop = bottom + sAvatarLabelGap * scale;
        layout.avatarLabelHeight = sAvatarLabelHeight * scale;
        layout.historyTop = layout.avatarLabelTop +
                            (sAvatarLabelHeight + sHistoryGap) * scale;
        layout.historyHeight = sHistoryHeight * scale;
        layout.messageTop =
            (hasHistory ? layout.historyTop + (sHistoryHeight + sMessageGap) * scale
                        : layout.avatarLabelTop + (sAvatarLabelHeight + sMessageGap) * scale);
        layout.messageHeight = sMessageHeight * scale;
        layout.hintTop = sHintTop * scale;
        layout.hintHeight = sHintHeight * scale;
        return layout;
    }
} // namespace ProfileLayout
