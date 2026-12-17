//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileMode.h
//
//  Profile mode state for the current process: the session resolved from the launcher
//  environment, the profile's SQLite database and revision store, the profile metadata row, the
//  avatar manifest and the per-system personal state stores. Without the environment the
//  frontend runs exactly as before.
//

#ifndef ES_APP_PROFILES_PROFILE_MODE_H
#define ES_APP_PROFILES_PROFILE_MODE_H

#include "profiles/AvatarManifest.h"
#include "profiles/ProfileDatabase.h"
#include "profiles/ProfileMetadata.h"
#include "profiles/ProfileSession.h"
#include "profiles/ProfileSettingsStore.h"
#include "profiles/ProfileStateSqliteStore.h"
#include "profiles/ProfileStateStore.h"
#include "profiles/RevisionStore.h"

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ProfilePresets
{
    class Store;
}

namespace ProfileMode
{
    // True when NITROPIE_PROFILE_CATALOG or NITROPIE_PROFILE_ID is set. Pure environment check, so
    // main.cpp can keep the upstream ordering for legacy and chooser mode while moving the profile
    // mode evaluation after initialize().
    bool environmentPresent();

    // Reads the environment once at startup. Logs why a profile is unresolved.
    void initialize();

    // True when the profile environment was supplied, whether or not it resolved. The PROFILE
    // screen exists in this case.
    bool isMode();
    bool isResolved();
    const std::string& error();

    const ProfileSession::Context& session();
    ProfileMetadata* metadata();
    ProfileAvatars::Manifest* manifest();

    // The profile-local launch preset store, backed by the shared profile database. Returns
    // nullptr in legacy mode or while the profile is unresolved.
    ProfilePresets::Store* presetStore();

    // The personal state store for one system. The session owns one store per real system, created
    // on first use and kept for the whole process, so a rescan or a system reload never loses
    // staged changes. Returns nullptr in legacy mode and for collection systems; the caller passes
    // the collection flag because a system is not yet registered while its constructor runs.
    // System loading runs on the main thread (startup and ROM rescans), so no locking is needed.
    ProfileState::Store* storeForSystem(const std::string& system, const bool collectionSystem);

    // configuration history screens. The settings store, the revision store and the concrete SQLite
    // store of one system are needed for listing, restoring, labelling and pinning. They are the
    // same objects the runtime uses; no new persistence logic lives here.
    ProfileSettings::Store* settingsStore();
    RevisionStore* revisions();
    // Re-reads the authorization bundle after an accepted device-defaults RPC and re-applies the
    // changed defaults to every inherited key in the live Settings object.
    bool refreshDeviceDefaults(std::set<std::string>& changed);
    // Re-reads the session catalog from NITROPIE_PROFILE_CATALOG after an accepted live RPC
    // that mutates the user list or roles (update-user-role, delete-user).
    bool refreshCatalog();
    ProfileState::SqliteStore* sqliteStoreForSystem(const std::string& system,
                                                    const bool collectionSystem);

    // True when the session is usable and every store that was opened is resolved. When false the
    // profile's library must not be shown.
    bool storesResolved();

    // A user-facing description of what is unresolved: the session, the database, the metadata row,
    // the avatar manifest and every unresolved store. Empty when everything is resolved.
    std::string unresolvedReason();

    // SQLite profiles keep one private profile.db.pre-upgrade sibling for manual recovery. The
    // frontend never restores it automatically; these keep the recovery surface and offer none.
    bool hasRecoverableStore();
    bool recoverStores();

    // Re-reads the profile metadata row from the shared database, for example after a failed write.
    bool reloadMetadata();
    // Flushes the metadata row and checkpoints the WAL. Returns false and sets `error` when the
    // write or the checkpoint failed.
    bool save(std::string& error);

    // True when any open store or the profile metadata row has staged changes that a switch would
    // have to flush first.
    bool hasPendingWrites();

    // Flush-before-history: saves the settings through the profile handler, then flushes every
    // open personal-state store. False with the existing save-failure text on any failure; a
    // rollback must call this before it relies on the no-staged-change precondition.
    bool flushForHistory(std::string& error);

    // Flushes every open personal-state store, in system order, then checkpoints the WAL. Returns
    // one entry per failed store: the system name and the reason. Empty when every store is clean.
    // This covers stores whose SystemData was torn down earlier, for example by a rescan that
    // removed a system.
    std::vector<std::pair<std::string, std::string>> flushStores();
} // namespace ProfileMode

#endif // ES_APP_PROFILES_PROFILE_MODE_H
