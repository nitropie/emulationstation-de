//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileChooserModel.h
//
//  Data model for the boot chooser (design section 9). Pure logic: it reads the catalog, every
//  profile's metadata file M, the avatar manifest, the supervisor's last-profile file and an
//  optional session notice, and never writes, renames or creates anything.
//

#ifndef ES_APP_PROFILES_PROFILE_CHOOSER_MODEL_H
#define ES_APP_PROFILES_PROFILE_CHOOSER_MODEL_H

#include "profiles/ProfileSession.h"
#include "profiles/ProfileStateFile.h"

#include <functional>
#include <string>
#include <vector>

namespace ProfileChooser
{
    // Shown for a profile whose metadata file is missing, corrupt, too new or names another id.
    constexpr const char* PLACEHOLDER_NAME {"Unresolved profile"};

    // A permanent user, the ephemeral Guest session, or the self-signup wizard.
    // Guest and New Profile are rendered from the catalog's feature toggles and
    // submitted as select-guest / create-user; they are never catalog entries.
    enum class Kind {
        Profile,
        Guest,
        NewProfile
    };

    struct Entry {
        Kind kind {Kind::Profile};
        std::string id;
        // Read-only from M; the placeholder above when the file is unresolved.
        std::string displayName;
        // The stored avatar id, which may be unknown to the manifest.
        std::string avatarId;
        // The avatar to display: the stored id when known, otherwise the manifest default.
        std::string displayedAvatarId;
        // Resolved through the manifest; empty when the manifest cannot be read.
        std::string avatarImagePath;
        bool resolved {false};
        std::string problem;
        bool isDefault {false};
        bool isLast {false};
        // The supervisor's authoritative login facts, from the catalog.
        std::string role {"user"};
        bool passcodeRequired {false};
        bool mustSetPassword {false};
    };

    struct Notice {
        bool present {false};
        std::string kind;
        std::string profileId;
        std::string message;
        std::string at;
    };

    class Model
    {
    public:
        // The sink defaults to a LOG(LogWarning) line.
        static Model load(const ProfileSession::Catalog& catalog,
                          const std::string& sessionRoot,
                          const std::string& noticePath,
                          ProfileState::FileOperations& files,
                          std::function<void(const std::string&)> log = nullptr);

        // Reads NITROPIE_PROFILE_CATALOG, NITROPIE_SESSION_ROOT and NITROPIE_SESSION_NOTICE.
        static Model fromEnvironment(
            ProfileState::FileOperations& files = ProfileState::systemFileOperations());

        bool isUsable() const { return mUsable; }
        const std::string& error() const { return mError; }
        // Catalog order.
        const std::vector<Entry>& entries() const { return mEntries; }
        // Index of the highlighted entry, or -1 when the model is unusable.
        int highlight() const { return mHighlight; }
        const Notice& notice() const { return mNotice; }
        // Display names shared by more than one resolved entry, logged once each.
        const std::vector<std::string>& duplicateNames() const { return mDuplicateNames; }

    private:
        bool mUsable {false};
        std::string mError;
        std::vector<Entry> mEntries;
        int mHighlight {-1};
        Notice mNotice;
        std::vector<std::string> mDuplicateNames;
    };
} // namespace ProfileChooser

#endif // ES_APP_PROFILES_PROFILE_CHOOSER_MODEL_H
