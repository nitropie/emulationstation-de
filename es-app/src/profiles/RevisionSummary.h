//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  RevisionSummary.h
//
//  Pure summary generator for configuration history. Used by menu commits,
//  rollback, and resetToSeed.
//

#ifndef ES_APP_PROFILES_REVISION_SUMMARY_H
#define ES_APP_PROFILES_REVISION_SUMMARY_H

#include <map>
#include <string>

namespace RevisionSummary
{
    // "Restored <scope summary> from <createdAt>".
    std::string rollback(const std::string& scopeSummary, const std::string& createdAt);
    // "Reset to Nix seed defaults".
    std::string resetToSeed();

    // Changed ui_settings keys, up to three then ", and N more". A diff that only moves
    // ThemeColorScheme/ThemeFontSize/ThemeVariant from their compiled defaults is "Theme options
    // resolved by the theme".
    std::string uiSettings(const std::string& headPayload,
                           const std::string& newPayload,
                           const std::map<std::string, std::string>& compiledDefaults);

    // The existing display summary plus the changed field keys.
    std::string scoped(const std::string& displaySummary,
                       const std::string& headPayload,
                       const std::string& newPayload);
} // namespace RevisionSummary

#endif // ES_APP_PROFILES_REVISION_SUMMARY_H
