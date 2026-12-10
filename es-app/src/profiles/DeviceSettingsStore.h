//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DeviceSettingsStore.h
//

#ifndef ES_APP_PROFILES_DEVICE_SETTINGS_STORE_H
#define ES_APP_PROFILES_DEVICE_SETTINGS_STORE_H

#include <string>
#include <vector>

namespace DeviceSettings
{
    struct Setting {
        std::string name;
        std::string type;
        std::string value;
        bool enforced {false};
    };

    struct Revision {
        long long id {0};
        std::string scope;
        long long parentId {0};
        bool hasParent {false};
        std::string actorId;
        std::string summary;
        std::string createdAt;
    };

    void initialize();
    bool active();

    // Read-only scope rows, ordered by key. False with a reason on any error.
    bool readScope(const std::string& scope, std::vector<Setting>& settings, std::string& error);
    // Revisions of exactly this scope, newest first.
    bool readRevisions(const std::string& scope,
                       std::vector<Revision>& revisions,
                       std::string& error);
    bool readHead(const std::string& scope, Revision& revision, std::string& error);

    // Test seam.
    void resetForTesting();
} // namespace DeviceSettings

#endif // ES_APP_PROFILES_DEVICE_SETTINGS_STORE_H
