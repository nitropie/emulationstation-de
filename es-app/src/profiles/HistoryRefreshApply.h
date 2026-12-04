//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  HistoryRefreshApply.h
//
//  Copies a restore's needs-flags onto the GuiSettings screen that survives the reopen. A
//  GuiSettings applies its needs-flags only from the instance it closes, so every screen that
//  commits a restore has to carry them on itself.
//

#ifndef ES_APP_PROFILES_HISTORY_REFRESH_APPLY_H
#define ES_APP_PROFILES_HISTORY_REFRESH_APPLY_H

#include "Log.h"
#include "SystemData.h"
#include "guis/GuiSettings.h"
#include "profiles/HistoryRefresh.h"
#include "views/ViewController.h"

namespace ProfileHistory
{
    inline void applyScreenFlags(GuiSettings& screen, const Effects& effects)
    {
        ScreenFlags flags;
        applyFlags(effects.flags, flags);
        if (flags.reloading)
            screen.setNeedsReloading();
        if (flags.sorting)
            screen.setNeedsSorting();
        if (flags.sortingCollections)
            screen.setNeedsSortingCollections();
        if (flags.collectionsUpdate)
            screen.setNeedsCollectionsUpdate();
        if (flags.resetFilters)
            screen.setNeedsResetFilters();
        if (flags.goToStart)
            screen.setNeedsGoToStart();
        if (flags.rescanROMDirectory)
            screen.setNeedsRescanROMDirectory();
        if (flags.updateStatusComponents)
            screen.setNeedsUpdateStatusComponents();
        if (flags.clearHelpPromptsImageCache)
            screen.setNeedsClearHelpPromptsImageCache();
        if (flags.goToSystem || flags.goToGroupedCollections) {
            // Both flags read mGoToSystem on close; a null target is not safe.
            SystemData* current {ViewController::getInstance()->getState().getSystem()};
            SystemData* target {
                ProfileHistory::goToSystemTarget(current, SystemData::sSystemVector)};
            if (target != nullptr) {
                screen.setNeedsGoToSystem(target);
                if (flags.goToGroupedCollections)
                    screen.setNeedsGoToGroupedCollections();
            }
            else {
                LOG(LogWarning) << "ProfileHistory: no system for the go-to-system flag; dropped";
            }
        }
    }
} // namespace ProfileHistory

#endif // ES_APP_PROFILES_HISTORY_REFRESH_APPLY_H
