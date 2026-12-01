//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileLayoutTests.cpp
//
//  Test cases for the PROFILE screen geometry: the avatar grid and the vertical stack below it
//  (avatar label, configuration history row, message, hint). The regression these guard is the
//  history row being placed before the manifest was known, which put it inside the first tile
//  row and behind the avatars, and the fixed rows colliding once a 16-avatar manifest fills four
//  tile rows.
//

#include "TestHarness.h"

#include "profiles/ProfileLayout.h"

namespace
{
    constexpr int sColumns {4};
    constexpr float sGridTop {144.0f};
    constexpr float sTileSize {76.0f};
    constexpr float sGap {14.0f};

    float tileTop(const int index)
    {
        const int row {index / sColumns};
        return sGridTop + row * (sTileSize + sGap);
    }
} // namespace

TEST_CASE(profileLayoutGridRows)
{
    EXPECT(ProfileLayout::gridRows(0, sColumns) == 0);
    EXPECT(ProfileLayout::gridRows(-1, sColumns) == 0);
    for (int count {1}; count <= sColumns; ++count)
        EXPECT(ProfileLayout::gridRows(count, sColumns) == 1);
    EXPECT(ProfileLayout::gridRows(5, sColumns) == 2);
    EXPECT(ProfileLayout::gridRows(8, sColumns) == 2);
    EXPECT(ProfileLayout::gridRows(9, sColumns) == 3);
    EXPECT(ProfileLayout::gridRows(16, sColumns) == 4);

    // A degenerate column count never divides by zero.
    EXPECT(ProfileLayout::gridRows(3, 0) == 0);
}

TEST_CASE(profileLayoutGridBottom)
{
    // Zero avatars leave the grid at its origin.
    EXPECT(ProfileLayout::gridBottom(0, sColumns, sGridTop, sTileSize, sGap) == sGridTop);

    // The bottom is the last tile's bottom edge, not the next row's top.
    EXPECT(ProfileLayout::gridBottom(1, sColumns, sGridTop, sTileSize, sGap) ==
           sGridTop + sTileSize);
    EXPECT(ProfileLayout::gridBottom(4, sColumns, sGridTop, sTileSize, sGap) ==
           sGridTop + sTileSize);
    EXPECT(ProfileLayout::gridBottom(5, sColumns, sGridTop, sTileSize, sGap) ==
           sGridTop + 2.0f * sTileSize + sGap);
    EXPECT(ProfileLayout::gridBottom(16, sColumns, sGridTop, sTileSize, sGap) ==
           sGridTop + 4.0f * sTileSize + 3.0f * sGap);

    // Every tile clears the grid bottom.
    for (int count {1}; count <= 16; ++count) {
        const float bottom {
            ProfileLayout::gridBottom(count, sColumns, sGridTop, sTileSize, sGap)};
        for (int index {0}; index < count; ++index)
            EXPECT(bottom >= tileTop(index) + sTileSize);
    }
}

TEST_CASE(profileLayoutRowsAreOrderedAndDoNotOverlap)
{
    // Both supported reference resolutions scale the same 720p metrics.
    for (const float scale : {1.0f, 1.5f}) {
        const float gridTop {sGridTop * scale};
        const float tileSize {sTileSize * scale};
        const float gap {sGap * scale};

        for (int count {0}; count <= 16; ++count) {
            for (const bool history : {false, true}) {
                const ProfileLayout::Rows rows {ProfileLayout::rows(
                    count, sColumns, gridTop, tileSize, gap, scale, history)};
                const float bottom {
                    ProfileLayout::gridBottom(count, sColumns, gridTop, tileSize, gap)};

                // The avatar label starts below the last tile row.
                EXPECT(rows.avatarLabelTop >= bottom);
                EXPECT(rows.avatarLabelHeight > 0.0f);

                // The history row follows the label; the message follows whichever is last.
                EXPECT(rows.historyTop >= rows.avatarLabelTop + rows.avatarLabelHeight);
                const float lastTop {history ? rows.historyTop : rows.avatarLabelTop};
                const float lastHeight {history ? rows.historyHeight : rows.avatarLabelHeight};
                EXPECT(rows.messageTop >= lastTop + lastHeight);

                // The hint clears the message even with a full four-row manifest.
                EXPECT(rows.hintTop >= rows.messageTop + rows.messageHeight);
            }
        }
    }

    // The 720p reference numbers for the 16-avatar (4x4) manifest from the design.
    const ProfileLayout::Rows full {
        ProfileLayout::rows(16, sColumns, sGridTop, sTileSize, sGap, 1.0f, true)};
    EXPECT(full.avatarLabelTop == 500.0f);
    EXPECT(full.historyTop == 542.0f);
    EXPECT(full.messageTop == 594.0f);
    EXPECT(full.hintTop == 636.0f);
}

TEST_CASE(profileLayoutRowsFollowEachTileRow)
{
    // Each new tile row pushes the whole stack down by exactly one tile plus one gap.
    for (int rows {1}; rows < 4; ++rows) {
        const int firstOfRow {(rows - 1) * sColumns + 1};
        const ProfileLayout::Rows first {ProfileLayout::rows(
            firstOfRow, sColumns, sGridTop, sTileSize, sGap, 1.0f, true)};
        const ProfileLayout::Rows next {ProfileLayout::rows(
            firstOfRow + sColumns, sColumns, sGridTop, sTileSize, sGap, 1.0f, true)};
        EXPECT(first.historyTop ==
               sGridTop + rows * sTileSize + (rows - 1) * sGap + 52.0f);
        EXPECT(next.historyTop == first.historyTop + sTileSize + sGap);
    }
}
