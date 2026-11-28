//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileChooserController.h
//
//  Focus and activation rules for the boot chooser, independent of any GUI so the rules can be
//  tested in the plain es-app harness.
//
//  Tiles are laid out left to right, top to bottom, four per row and the last row may be
//  shorter. Left and right move inside the current row and stop at its edges. Up and down move
//  to the neighbouring row and keep the column, clamped to the shorter row's last tile. On the
//  first or last row the vertical move does nothing. Nothing wraps.
//

#ifndef ES_APP_PROFILES_PROFILE_CHOOSER_CONTROLLER_H
#define ES_APP_PROFILES_PROFILE_CHOOSER_CONTROLLER_H

namespace ProfileChooser
{
    class Model;

    class Controller
    {
    public:
        static constexpr int COLUMNS {4};

        enum class Action {
            Left,
            Right,
            Up,
            Down,
            Accept,
            // Deliberately inert: the chooser has no way out, no menu and no second selection
            // path, and these actions must not become one by accident.
            Cancel,
            Start,
            Select
        };

        struct Result {
            // True when the action changed the focus or activated an entry.
            bool handled {false};
            // The activated entry index, or -1 when this action activated nothing.
            int activated {-1};
        };

        // `initialIndex` is clamped into the list; an empty list has no focus.
        Controller(int count, int initialIndex);
        // An unusable model offers no tiles, so the controller is inert.
        static Controller fromModel(const Model& model);

        int count() const { return mCount; }
        int focus() const { return mFocus; }
        bool activated() const { return mActivated; }

        Result handle(Action action);
        // The focused index the first time; -1 while an activation is in flight or afterwards.
        int activate();
        // Releases the in-flight guard after a refused selection, so the user can retry.
        void releaseAfterFailure();

    private:
        static int rowWidth(int count, int row);
        void moveHorizontally(int step);
        void moveVertically(int step);

        int mCount {0};
        int mFocus {-1};
        bool mActivated {false};
    };
} // namespace ProfileChooser

#endif // ES_APP_PROFILES_PROFILE_CHOOSER_CONTROLLER_H
