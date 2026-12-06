//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  GuiHistory.h
//
//  The configuration history screens (zp2.5b): SETTINGS HISTORY for the ui_settings scope and
//  CONFIGURATION HISTORY across every scope. Both are GuiSettings subclasses, so a committed
//  restore or reset hands its needs-flags to the existing close handler; the direct calls are
//  applied through ProfileHistory::applyDirectEffects exactly as HistoryRefresh.h documents.
//
//  Visible only in profile mode with a resolved profile and the full UI mode. Rows are appended at
//  the end of the menus that open them, so existing navigation does not shift.
//

#ifndef ES_APP_GUIS_GUI_HISTORY_H
#define ES_APP_GUIS_GUI_HISTORY_H

#include "GuiSettings.h"
#include "profiles/HistoryRefresh.h"
#include "profiles/RevisionStore.h"

#include <functional>
#include <string>
#include <vector>

class SystemData;

namespace GuiHistory
{
    // The pure visibility rule behind visible(): the history screens exist only in profile mode
    // with a resolved profile and the full UI mode. Kept separate so the five modes the brief
    // names (legacy, chooser, kid, kiosk, unresolved) are testable without a live profile or
    // window: legacy and chooser have no profile mode, kid and kiosk are not the full UI mode,
    // and an unresolved profile is not usable.
    inline bool visibleFor(const bool profileMode, const bool resolved, const bool fullUiMode)
    {
        return profileMode && resolved && fullUiMode;
    }

    // The history screens exist only in a resolved profile with the full UI mode.
    bool visible();

    // RESTORE is offered only for a revision that is neither the active head nor a payload the
    // head already holds; a no-op restore is not an action. Pure so the rule is testable.
    inline bool restoreOffered(const bool isHead, const bool payloadEqualsHead)
    {
        return !isHead && !payloadEqualsHead;
    }

    // "YYYY-MM-DD HH:MM" from the stored "YYYY-MM-DDTHH:MM:SSZ" form. Every displayed row is a
    // seeded timestamp; a revision created during the session shows the current time.
    std::string formatTime(const std::string& createdAt);
    // Nix defaults / Migrated / Changed / Restored.
    std::string sourceLabel(RevisionSource source);
} // namespace GuiHistory

class GuiSettingsHistory : public GuiSettings
{
public:
    GuiSettingsHistory();

    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    void buildRows();
    void reopen();
    void reopenWithMessage(const ProfileHistory::Effects& effects, const std::string& text,
                           bool isError);
    void discardParentSaves();
    void openActions(sqlite3_int64 revId, bool isHead);
    void restore(sqlite3_int64 revId);
    void label(sqlite3_int64 revId);
    void pin(sqlite3_int64 revId, bool pinned);
    void resetToSeed();
    void applyEffects(const ProfileHistory::Effects& effects);
    void showMessage(const std::string& text, bool isError);
    void pushRow(const std::string& text, std::function<void()> action);

    std::vector<HelpPrompt> mHelpPrompts;
    // The menu this screen was pushed from, when that menu is a GuiSettings (UI SETTINGS). Its
    // pending saves are dropped after a committed restore or reset.
    GuiSettings* mParentSettings {nullptr};
};

class GuiConfigurationHistory : public GuiSettings
{
public:
    enum class Filter { all, ui, profile, systems, games };
    explicit GuiConfigurationHistory(Filter filter = Filter::all, int pages = 1);

    bool input(InputConfig* config, Input input) override;
    std::vector<HelpPrompt> getHelpPrompts() override;

private:
    void buildRows();
    void reopen(Filter filter, int pages);
    void reopenWithMessage(Filter filter, int pages, const ProfileHistory::Effects* effects,
                           const std::string& text, bool isError);
    void discardParentSaves();
    void openActions(const RevisionRecord& record);
    void restore(const RevisionRecord& record);
    void label(const RevisionRecord& record);
    void pin(const RevisionRecord& record, bool pinned);
    void applyEffects(const ProfileHistory::Effects& effects,
                      const RevisionRecord& record);
    void applyFlagsAndDirect(const ProfileHistory::Effects& effects);
    void showMessage(const std::string& text, bool isError);
    void pushRow(const std::string& text, std::function<void()> action);
    std::string scopeLabel(const RevisionRecord& record) const;
    std::set<RevisionScopeType> scopeFilter() const;

    std::vector<HelpPrompt> mHelpPrompts;
    Filter mFilter {Filter::all};
    int mPages {1};
    bool mHasOlder {false};
    // A filter change reopens the screen, but never from inside the option list's callback: the
    // callback runs on the list's own stack. It is applied on the next key release instead.
    bool mFilterPending {false};
    Filter mPendingFilter {Filter::all};
    GuiSettings* mParentSettings {nullptr};
};

#endif // ES_APP_GUIS_GUI_HISTORY_H
