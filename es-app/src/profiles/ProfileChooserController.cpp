//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileChooserController.cpp
//

#include "profiles/ProfileChooserController.h"

#include "profiles/ProfileChooserModel.h"

#include <algorithm>
#include <cstddef>

namespace ProfileChooser
{
    Controller::Controller(const int count, const int initialIndex)
        : mCount {std::max(0, count)}
    {
        if (mCount == 0)
            return;
        mFocus = std::clamp(initialIndex, 0, mCount - 1);
    }

    Controller Controller::fromModel(const Model& model)
    {
        if (!model.isUsable())
            return Controller(0, -1);
        return Controller(static_cast<int>(model.entries().size()), model.highlight());
    }

    int Controller::rowWidth(const int count, const int row)
    {
        return std::min(COLUMNS, count - row * COLUMNS);
    }

    void Controller::moveHorizontally(const int step)
    {
        if (mFocus < 0)
            return;
        const int row {mFocus / COLUMNS};
        const int column {mFocus % COLUMNS};
        const int nextColumn {std::clamp(column + step, 0, rowWidth(mCount, row) - 1)};
        if (nextColumn != column)
            mFocus = row * COLUMNS + nextColumn;
    }

    void Controller::moveVertically(const int step)
    {
        if (mFocus < 0)
            return;
        const int row {mFocus / COLUMNS};
        const int nextRow {row + step};
        if (nextRow < 0 || nextRow * COLUMNS >= mCount)
            return;
        const int column {mFocus % COLUMNS};
        const int nextColumn {std::min(column, rowWidth(mCount, nextRow) - 1)};
        mFocus = nextRow * COLUMNS + nextColumn;
    }

    Controller::Result Controller::handle(const Action action)
    {
        Result result;
        // An activation is in flight: every later action is ignored until the caller either
        // completes the selection or releases the guard after a refusal.
        if (mActivated || mFocus < 0)
            return result;

        const int previous {mFocus};
        switch (action) {
            case Action::Left:
                moveHorizontally(-1);
                break;
            case Action::Right:
                moveHorizontally(1);
                break;
            case Action::Up:
                moveVertically(-1);
                break;
            case Action::Down:
                moveVertically(1);
                break;
            case Action::Accept: {
                const int index {activate()};
                if (index >= 0) {
                    result.handled = true;
                    result.activated = index;
                }
                return result;
            }
            case Action::Cancel:
            case Action::Start:
            case Action::Select:
                return result;
        }

        result.handled = mFocus != previous;
        return result;
    }

    int Controller::activate()
    {
        if (mCount == 0 || mFocus < 0 || mActivated)
            return -1;
        mActivated = true;
        return mFocus;
    }

    void Controller::releaseAfterFailure()
    {
        mActivated = false;
    }
} // namespace ProfileChooser
