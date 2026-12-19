//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfilePresetStore.h
//
//  Profile-local launch presets, defaults and ad-hoc configurations (design decision 5). The
//  option-set JSON is opaque text: the store never parses, normalizes or rewrites it. Guest keeps
//  these rows in its ephemeral profile database, which the session supervisor wipes with the rest
//  of the Guest tree.
//

#ifndef ES_APP_PROFILES_PROFILE_PRESET_STORE_H
#define ES_APP_PROFILES_PROFILE_PRESET_STORE_H

#include "profiles/ProfileDatabase.h"

#include <string>
#include <vector>

namespace ProfilePresets
{
    // The first profile schema version that contains the launch-preset tables. Feature
    // compatibility is checked against this minimum, not the current plan version.
    inline constexpr int kMinimumSchemaVersion {2};

    struct UserPreset {
        std::string uuid;
        std::string name;
        std::string system;
        std::string launcherLabel;
        std::string optionSetJson;
    };

    enum class UserGameDefaultKind {
        preset,
        adHoc
    };

    struct UserGameDefault {
        UserGameDefaultKind kind {UserGameDefaultKind::preset};
        // Empty for an ad-hoc default; the ad-hoc configuration is stored in ad_hoc_configs.
        std::string presetUuid;
    };

    struct AdHocConfiguration {
        std::string system;
        std::string gameKey;
        std::string optionSetJson;
        std::string sourcePresetUuid;
    };

    struct AdHocGameDefault {
        std::string system;
        std::string gameKey;
    };

    class Store
    {
    public:
        explicit Store(ProfileDatabase& database);

        bool createUserPreset(const UserPreset& preset, std::string& error);
        bool updateUserPreset(const UserPreset& preset, std::string& error);
        bool updateUserPreset(const UserPreset& preset,
                              const UserPreset& expected,
                              std::string& error);
        bool deleteUserPreset(const std::string& uuid, std::string& error);
        // `found` is false and the remaining outputs are untouched when the row is absent.
        bool getUserPreset(const std::string& uuid,
                           UserPreset& preset,
                           bool& found,
                           std::string& error) const;
        // Every preset of `system`, ordered by name and uuid.
        bool listUserPresets(const std::string& system,
                             std::vector<UserPreset>& presets,
                             std::string& error) const;

        bool setUserGameDefault(const std::string& system,
                                const std::string& gameKey,
                                const UserGameDefault& value,
                                std::string& error);
        bool getUserGameDefault(const std::string& system,
                                const std::string& gameKey,
                                UserGameDefault& value,
                                bool& found,
                                std::string& error) const;
        bool clearUserGameDefault(const std::string& system,
                                  const std::string& gameKey,
                                  std::string& error);

        bool setUserSystemDefault(const std::string& system,
                                  const std::string& presetUuid,
                                  std::string& error);
        bool getUserSystemDefault(const std::string& system,
                                  std::string& presetUuid,
                                  bool& found,
                                  std::string& error) const;
        bool clearUserSystemDefault(const std::string& system, std::string& error);

        bool setAdHocConfiguration(const AdHocConfiguration& configuration, std::string& error);
        // Atomically stores the ad-hoc configuration and makes it the game's default.
        bool setAdHocConfigurationWithGameDefault(const AdHocConfiguration& configuration,
                                                  std::string& error);
        bool getAdHocConfiguration(const std::string& system,
                                   const std::string& gameKey,
                                   AdHocConfiguration& configuration,
                                   bool& found,
                                   std::string& error) const;
        // Removes the configuration and any game default that points at it.
        bool clearAdHocConfiguration(const std::string& system,
                                     const std::string& gameKey,
                                     std::string& error);
        // Every game whose stored default is an ad-hoc configuration.
        bool listAdHocGameDefaults(std::vector<AdHocGameDefault>& defaults,
                                   std::string& error) const;

    private:
        bool ensureDatabase(bool mutating, std::string& error) const;
        bool updateUserPresetWithExpected(const UserPreset& preset,
                                          const UserPreset* expected,
                                          std::string& error);

        ProfileDatabase& mDatabase;
    };
} // namespace ProfilePresets

#endif // ES_APP_PROFILES_PROFILE_PRESET_STORE_H
