//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileSettingsBundle.h
//
//  The Nix-owned runtime profile settings bundle (epic design section 3.1). One immutable JSON
//  file per appliance carries the policy entries and, per profile, the settings seed. ES-DE reads
//  it in profile mode only; an unset, unreadable or invalid bundle fails closed.
//

#ifndef ES_APP_PROFILES_PROFILE_SETTINGS_BUNDLE_H
#define ES_APP_PROFILES_PROFILE_SETTINGS_BUNDLE_H

#include "Settings.h"

#include <string>
#include <vector>

namespace ProfileSettings
{
    // One policy or seed setting, in ES-DE's text form.
    struct BundleEntry {
        std::string name;
        // "bool", "int", "float" or "string".
        std::string type;
        std::string value;
    };

    struct Bundle {
        std::vector<BundleEntry> adminPolicy;
        std::vector<BundleEntry> policy;
        // The selected profile's settings seed.
        std::vector<BundleEntry> seed;
        // The selected profile's metadata seed, validated for shape and otherwise ignored by
        // ES-DE. The migration tool uses it only when there is no Phase 1 profile at all.
        std::string seedDisplayName;
        std::string seedAvatar;
    };

    // The canonical text form shared by the bundle, ui_settings rows and payload members:
    // true/false, decimal int, shortest round-trip decimal float (std::to_chars), strings verbatim.
    bool typeFromName(const std::string& name, Settings::Type& type);
    const char* typeName(Settings::Type type);
    bool parseValueText(Settings::Type type,
                        const std::string& text,
                        Settings::Value& value,
                        std::string& error);
    std::string formatValueText(const Settings::Value& value);

    // Reads and validates the bundle named by NITROPIE_PROFILE_SETTINGS for `profileId`. Every
    // invalid shape is rejected with a reason and nothing is written. A missing or empty variable,
    // an unreadable file and a bundle without an entry for the profile are all invalid.
    bool loadFromEnvironment(const std::string& profileId, Bundle& bundle, std::string& error);

    // Reads one bundle file: a regular file, a FIFO/device/directory refused without blocking, at
    // most kMaxBundleBytes. Shared by ES-DE's environment loader, profile-db and validate-bundle.
    bool readFile(const std::string& path, std::string& bytes, std::string& error);

    // Parses bundle bytes. Exposed for tests; loadFromEnvironment wraps it with the file read.
    bool parse(const std::string& json, const std::string& profileId, Bundle& bundle,
               std::string& error);
} // namespace ProfileSettings

#endif // ES_APP_PROFILES_PROFILE_SETTINGS_BUNDLE_H
