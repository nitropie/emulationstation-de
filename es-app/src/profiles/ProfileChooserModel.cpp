//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileChooserModel.cpp
//

#include "profiles/ProfileChooserModel.h"

#include "Log.h"
#include "profiles/AvatarManifest.h"
#include "profiles/ProfileJson.h"
#include "profiles/ProfileMetadata.h"

#include <algorithm>
#include <map>
#include <set>

namespace
{
    const char* sLastSchema {"nitropie.profile-last"};
    const char* sNoticeSchema {"nitropie.profile-session-notice"};
    const std::set<std::string> sNoticeKinds {
        "start-failed", "switch-aborted", "switch-interrupted", "session-recovered",
        "last-profile-unknown", "action-refused"};

    std::function<void(const std::string&)>& logSink(std::function<void(const std::string&)>& sink)
    {
        return sink;
    }

    bool readObject(ProfileState::FileOperations& files,
                    const std::string& path,
                    rapidjson::Document& document,
                    std::string& error)
    {
        std::string bytes;
        const ProfileState::ReadStatus status {files.readFile(path, bytes)};
        if (status == ProfileState::ReadStatus::missing) {
            error = "the file does not exist";
            return false;
        }
        if (status != ProfileState::ReadStatus::ok) {
            error = "the file cannot be read";
            return false;
        }
        if (!ProfileJson::parseObject(bytes, document, error))
            return false;
        std::string duplicate;
        if (ProfileJson::hasDuplicateKeys(document, duplicate)) {
            error = "duplicate key \"" + duplicate + "\"";
            return false;
        }
        return true;
    }

    bool exactKeys(const rapidjson::Value& object, const std::set<std::string>& expected)
    {
        if (!object.IsObject() || object.MemberCount() != expected.size())
            return false;
        for (const auto& member : object.GetObject()) {
            if (expected.count(member.name.GetString()) == 0)
                return false;
        }
        return true;
    }

    bool stringMember(const rapidjson::Value& object, const char* name, std::string& value)
    {
        const auto member {object.FindMember(name)};
        if (member == object.MemberEnd() || !member->value.IsString())
            return false;
        value = member->value.GetString();
        return true;
    }

    // Index of a declared profile, or -1 when the id is not in the catalog.
    int catalogIndex(const ProfileSession::Catalog& catalog, const std::string& id)
    {
        for (std::size_t index {0}; index < catalog.profiles.size(); ++index) {
            if (catalog.profiles[index].id == id)
                return static_cast<int>(index);
        }
        return -1;
    }

    // The strict shape of R/last-profile.json. A malformed file is ignored, never fatal.
    bool readLastProfile(ProfileState::FileOperations& files,
                         const std::string& path,
                         std::string& profileId,
                         std::string& error)
    {
        rapidjson::Document document;
        if (!readObject(files, path, document, error))
            return false;
        if (!exactKeys(document,
                       {"schema", "version", "profileId", "committedAt"})) {
            error = "unexpected keys";
            return false;
        }
        std::string schema;
        std::string committedAt;
        if (!stringMember(document, "schema", schema) || schema != sLastSchema) {
            error = "unexpected schema";
            return false;
        }
        const auto version {document.FindMember("version")};
        if (version == document.MemberEnd() || !version->value.IsInt() ||
            version->value.GetInt() != 1) {
            error = "unexpected version";
            return false;
        }
        if (!stringMember(document, "profileId", profileId) ||
            !ProfileSession::isUuidV4(profileId)) {
            error = "profileId is not a canonical UUIDv4";
            return false;
        }
        if (!stringMember(document, "committedAt", committedAt) || committedAt.empty()) {
            error = "committedAt is missing";
            return false;
        }
        return true;
    }

    bool readNotice(ProfileState::FileOperations& files,
                    const std::string& path,
                    ProfileChooser::Notice& notice,
                    std::string& error)
    {
        rapidjson::Document document;
        if (!readObject(files, path, document, error))
            return false;
        if (!exactKeys(document, {"schema", "version", "kind", "profileId", "message", "at"})) {
            error = "unexpected keys";
            return false;
        }
        std::string schema;
        if (!stringMember(document, "schema", schema) || schema != sNoticeSchema) {
            error = "unexpected schema";
            return false;
        }
        const auto version {document.FindMember("version")};
        if (version == document.MemberEnd() || !version->value.IsInt() ||
            version->value.GetInt() != 1) {
            error = "unexpected version";
            return false;
        }
        std::string kind;
        if (!stringMember(document, "kind", kind) || sNoticeKinds.count(kind) == 0) {
            error = "unknown notice kind";
            return false;
        }
        const auto profileId {document.FindMember("profileId")};
        if (profileId != document.MemberEnd() && !profileId->value.IsNull()) {
            if (!profileId->value.IsString()) {
                error = "profileId is not a string or null";
                return false;
            }
            notice.profileId = profileId->value.GetString();
        }
        if (!stringMember(document, "message", notice.message) || notice.message.empty()) {
            error = "message is missing";
            return false;
        }
        if (!stringMember(document, "at", notice.at) || notice.at.empty()) {
            error = "at is missing";
            return false;
        }
        notice.present = true;
        notice.kind = kind;
        return true;
    }
} // namespace

namespace ProfileChooser
{
    Model Model::load(const ProfileSession::Catalog& catalog,
                      const std::string& sessionRoot,
                      const std::string& noticePath,
                      ProfileState::FileOperations& files,
                      std::function<void(const std::string&)> log)
    {
        Model model;
        std::function<void(const std::string&)> sink {
            log ? log : [](const std::string& message) {
                LOG(LogWarning) << "ProfileChooser: " << message;
            }};

        std::string error;
        std::optional<ProfileAvatars::Manifest> manifest {ProfileAvatars::Manifest::load(
            ProfileAvatars::resolveManifestPath(catalog.avatarManifest), files, error)};
        if (!manifest.has_value())
            sink("avatar manifest unusable: " + error);
        const std::string manifestDefault {manifest.has_value() ? manifest->defaultId() : ""};

        // Entries in catalog order. M is only ever read: no setter and no flush is called.
        for (const ProfileSession::CatalogEntry& entry : catalog.profiles) {
            Entry item;
            item.kind = Kind::Profile;
            item.id = entry.id;
            item.role = entry.role;
            item.passcodeRequired = entry.passcodeRequired;
            item.mustSetPassword = entry.mustSetPassword;
            item.isDefault = entry.id == catalog.defaultProfile;

            // The supervisor's catalog projection is authoritative: it is
            // committed from the users row before the bundle is regenerated, so
            // profile_meta can lag behind until the next startup reconcile. Only
            // a catalog without a displayName falls back to the metadata file,
            // which is the standalone fixture shape.
            if (!entry.displayName.empty()) {
                item.resolved = true;
                item.displayName = entry.displayName;
                item.avatarId = entry.avatar;
                if (manifest.has_value()) {
                    const ProfileAvatars::AvatarEntry& avatar {
                        manifest->displayFor(item.avatarId)};
                    item.displayedAvatarId = avatar.id;
                    item.avatarImagePath = manifest->pathFor(avatar);
                }
                else {
                    item.displayedAvatarId = item.avatarId;
                }
                model.mEntries.emplace_back(std::move(item));
                continue;
            }

            ProfileMetadata metadata {entry.metadata, entry.id, files};
            if (!metadata.isResolved()) {
                item.resolved = false;
                item.displayName = PLACEHOLDER_NAME;
                item.displayedAvatarId = manifestDefault;
                item.problem = metadata.loadErrors().empty() ? "the metadata is unresolved"
                                                             : metadata.loadErrors().front();
                model.mEntries.emplace_back(std::move(item));
                continue;
            }

            item.resolved = true;
            item.displayName = metadata.displayName();
            item.avatarId = metadata.avatarId();
            if (manifest.has_value()) {
                item.displayedAvatarId = metadata.displayedAvatar(manifest.value());
                const ProfileAvatars::AvatarEntry& avatar {
                    manifest->displayFor(item.avatarId)};
                item.avatarImagePath = manifest->pathFor(avatar);
            }
            else {
                item.displayedAvatarId = item.avatarId;
            }
            model.mEntries.emplace_back(std::move(item));
        }

        // The most recently used permanent profile leads the carousel: the
        // supervisor updates last-profile.json on a normal logout, while the
        // catalog default only follows a committed selection. Prefer the
        // last-profile entry, fall back to the catalog default, and keep the
        // remaining permanent profiles in catalog order. A future last_used_at
        // ordering in the catalog becomes the full LRU with no change here.
        std::string lastId;
        std::string lastError;
        const std::string lastPath {sessionRoot + "/last-profile.json"};
        const bool haveLast {!sessionRoot.empty() &&
                             readLastProfile(files, lastPath, lastId, lastError)};
        const bool lastInCatalog {
            haveLast &&
            std::any_of(model.mEntries.cbegin(), model.mEntries.cend(),
                        [&lastId](const Entry& entry) {
                            return entry.kind == Kind::Profile && entry.id == lastId;
                        })};
        if (haveLast && !lastInCatalog)
            sink("last-profile names a profile outside the catalog: ignored");
        else if (!sessionRoot.empty() && !haveLast && lastError != "the file does not exist")
            sink("last-profile ignored: " + lastError);

        const std::string leaderId {lastInCatalog ? lastId : catalog.defaultProfile};
        const auto leaderEntry {
            std::find_if(model.mEntries.begin(), model.mEntries.end(),
                         [&leaderId](const Entry& entry) {
                             return entry.kind == Kind::Profile && entry.id == leaderId;
                         })};
        if (leaderEntry != model.mEntries.end() && leaderEntry != model.mEntries.begin())
            std::rotate(model.mEntries.begin(), leaderEntry, std::next(leaderEntry));

        // The ephemeral Guest and the self-signup wizard are chooser entries only
        // when the supervisor's device settings allow them. They carry no
        // metadata file and no profile id.
        if (catalog.allowGuestProfile) {
            Entry guest;
            guest.kind = Kind::Guest;
            guest.resolved = true;
            guest.displayName = "Guest";
            guest.displayedAvatarId = manifestDefault;
            guest.avatarImagePath =
                manifest.has_value() ? manifest->pathFor(manifest->displayFor(manifestDefault))
                                     : "";
            model.mEntries.emplace_back(std::move(guest));
        }
        if (catalog.allowSelfSignup) {
            Entry signup;
            signup.kind = Kind::NewProfile;
            signup.resolved = true;
            signup.displayName = "New Profile";
            signup.displayedAvatarId = manifestDefault;
            signup.avatarImagePath =
                manifest.has_value() ? manifest->pathFor(manifest->displayFor(manifestDefault))
                                     : "";
            model.mEntries.emplace_back(std::move(signup));
        }

        // Duplicate display names among the resolved entries are allowed but reported once.
        std::map<std::string, std::vector<std::string>> byName;
        for (const Entry& entry : model.mEntries) {
            if (entry.resolved)
                byName[entry.displayName].push_back(entry.id);
        }
        for (const auto& [name, ids] : byName) {
            if (ids.size() < 2)
                continue;
            model.mDuplicateNames.push_back(name);
            std::string message {"duplicate display name \"" + name + "\":"};
            for (const std::string& id : ids)
                message += " " + id;
            sink(message);
        }

        // The carousel starts on the leading (most recently used) profile.
        model.mHighlight = model.mEntries.empty() ? -1 : 0;
        if (!model.mEntries.empty() && model.mEntries.front().kind == Kind::Profile)
            model.mEntries.front().isLast = true;

        if (!noticePath.empty()) {
            std::string noticeError;
            if (readNotice(files, noticePath, model.mNotice, noticeError))
                model.mEntries.shrink_to_fit();
            else
                sink("session notice ignored: " + noticeError);
        }

        model.mUsable = !model.mEntries.empty() &&
                        std::any_of(model.mEntries.cbegin(), model.mEntries.cend(),
                                    [](const Entry& entry) { return entry.resolved; });
        if (!model.mUsable)
            model.mHighlight = -1;
        return model;
    }

    Model Model::fromEnvironment(ProfileState::FileOperations& files)
    {
        Model model;
        const char* catalogPath {std::getenv("NITROPIE_PROFILE_CATALOG")};
        if (catalogPath == nullptr || *catalogPath == '\0') {
            model.mError = "NITROPIE_PROFILE_CATALOG is not set";
            return model;
        }
        std::string bytes;
        if (files.readFile(catalogPath, bytes) != ProfileState::ReadStatus::ok) {
            model.mError = "cannot read the profile catalog";
            return model;
        }
        ProfileSession::Catalog catalog;
        std::string error;
        if (!ProfileSession::readCatalog(bytes, catalog, error)) {
            model.mError = error;
            return model;
        }
        const char* root {std::getenv("NITROPIE_SESSION_ROOT")};
        const char* notice {std::getenv("NITROPIE_SESSION_NOTICE")};
        return load(catalog, root != nullptr ? root : "", notice != nullptr ? notice : "",
                    files);
    }
} // namespace ProfileChooser
