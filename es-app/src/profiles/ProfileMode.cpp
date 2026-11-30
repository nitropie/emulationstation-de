//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileMode.cpp
//
//  Profile mode state for the current process.
//

#include "profiles/ProfileMode.h"

#include "Log.h"
#include "Settings.h"
#include "profiles/ProfileSettingsBundle.h"
#include "profiles/ProfileSettingsStore.h"
#include "utils/FileSystemUtil.h"

#include <cstdlib>
#include <map>
#include <optional>

namespace
{
    bool sMode {false};
    bool sResolved {false};
    std::string sError;
    ProfileSession::Context sSession;
    std::optional<ProfileAvatars::Manifest> sManifest;
    std::unique_ptr<ProfileDatabase> sDatabase;
    std::unique_ptr<RevisionStore> sRevisions;
    std::unique_ptr<ProfileMetadata> sMetadata;
    std::unique_ptr<ProfileSettings::Store> sSettings;
    // One log line when a save is refused while the profile settings are not installed yet.
    bool sProvisionalSaveLogged {false};
    // One store per system, in the order of the first request.
    std::map<std::string, std::unique_ptr<ProfileState::SqliteStore>> sStores;

    void logProblem(const std::string& problem)
    {
        LOG(LogError) << "Profile mode: " << problem;
    }

    // Until the profile resolves, a save must never fall through to es_settings.xml.
    bool failClosedSave()
    {
        if (!sProvisionalSaveLogged) {
            sProvisionalSaveLogged = true;
            LOG(LogWarning) << "Profile mode: the profile settings are not loaded, "
                               "refusing to save";
        }
        return false;
    }

    // Profile mode recomputes the debug switch once the profile settings are in memory: the
    // command line and the resolved profile both count, an XML-only DebugMode does not.
    void applyDebugSettings()
    {
        Settings* settings {Settings::getInstance()};
        const bool debug {settings->getBool("DebugFlag") || settings->getBool("DebugMode")};
        settings->setBool("Debug", debug);
        Log::setReportingLevel(debug ? LogDebug : LogInfo);
    }

    bool loadManifest()
    {
        sManifest.reset();

        std::string error;
        std::optional<ProfileAvatars::Manifest> manifest {ProfileAvatars::Manifest::load(
            sSession.avatarManifestPath(), ProfileState::systemFileOperations(), error)};
        if (!manifest.has_value()) {
            sError = error;
            logProblem(error);
            return false;
        }

        sManifest = std::move(manifest);
        return true;
    }

    // Rolls the WAL into profile.db and truncates it, so a clean shutdown leaves one complete
    // file. A failure is reported to the caller and never hides the already durable data.
    bool checkpoint(std::string& error)
    {
        if (!sDatabase || !sDatabase->isResolved()) {
            error = "the profile database is not open";
            return false;
        }
        return sDatabase->checkpointTruncate(error);
    }
} // namespace

bool ProfileMode::environmentPresent()
{
    const char* catalog {getenv("NITROPIE_PROFILE_CATALOG")};
    const char* id {getenv("NITROPIE_PROFILE_ID")};
    return (catalog != nullptr && *catalog != '\0') || (id != nullptr && *id != '\0');
}

void ProfileMode::initialize()
{
    // A previous session in this process may have installed a store handler; it must never see a
    // new profile's database.
    Settings::getInstance()->clearProfileSaveHandler();
    sSettings.reset();
    sProvisionalSaveLogged = false;

    sMode = false;
    sResolved = false;
    sError.clear();
    sManifest.reset();
    sMetadata.reset();
    sStores.clear();
    sRevisions.reset();
    sDatabase.reset();

    const char* catalog {getenv("NITROPIE_PROFILE_CATALOG")};
    const char* id {getenv("NITROPIE_PROFILE_ID")};
    const bool hasCatalog {catalog != nullptr && *catalog != '\0'};
    const bool hasId {id != nullptr && *id != '\0'};
    if (!hasCatalog && !hasId)
        return;

    sMode = true;

    // Fail closed from the first moment profile mode is known: saveFile() must not write the
    // settings file while the bundle, the database or the settings rows are unresolved.
    Settings::getInstance()->setProfileSaveHandler(failClosedSave);

    sSession = ProfileSession::fromEnvironment(ProfileState::systemFileOperations());
    if (!sSession.active()) {
        sError = sSession.error().empty() ? "the profile session is unresolved"
                                          : sSession.error();
        logProblem(sError);
        return;
    }

    // The bundle is validated before the database is opened, so an invalid bundle cannot write a
    // byte to profile.db.
    ProfileSettings::Bundle bundle;
    if (!ProfileSettings::loadFromEnvironment(sSession.profileId(), bundle, sError)) {
        logProblem(sError);
        return;
    }

    if (!loadManifest())
        return;

    // The catalog names the Phase 1 metadata file next to profile.db. The shared database is the
    // authority: it is created with the v1 schema when absent, but a missing profile_meta row
    // keeps the profile unresolved. Nothing is seeded.
    const std::optional<std::string> databasePath {
        ProfileMetadata::databasePathForMetadataPath(sSession.metadataPath())};
    if (!databasePath) {
        sError = "the profile metadata path \"" + sSession.metadataPath() +
                 "\" does not map to a profile database";
        logProblem(sError);
        return;
    }

    sDatabase = std::make_unique<ProfileDatabase>(*databasePath);
    sRevisions = std::make_unique<RevisionStore>(*sDatabase);
    if (!sDatabase->isResolved()) {
        sError = sDatabase->error().empty() ? "the profile database is unresolved"
                                            : sDatabase->error();
        logProblem(sError);
        return;
    }

    sMetadata = std::make_unique<ProfileMetadata>(sSession.profileId(), *sDatabase, *sRevisions);
    if (!sMetadata->isResolved()) {
        sError = sMetadata->loadErrors().empty() ? "the profile metadata is unresolved"
                                                 : sMetadata->loadErrors().front();
        logProblem(sError);
        return;
    }

    // Step 2: discard every value the Settings constructor loaded from es_settings.xml.
    Settings::getInstance()->resetPersistableToDefaults();

    // Steps 3-5: apply the active ui_settings rows or seed the empty scope, then overlay policy.
    sSettings = std::make_unique<ProfileSettings::Store>(*sDatabase, *sRevisions);
    if (!sSettings->initialize(bundle, sError)) {
        logProblem(sError);
        return;
    }

    // Step 6: replace the fail-closed handler with the real commit handler.
    sSettings->installSaveHandler();

    // Only now is DebugMode the resolved profile's value; an XML-only value was reset above.
    applyDebugSettings();

    sResolved = true;
}

bool ProfileMode::isMode()
{
    return sMode;
}

bool ProfileMode::isResolved()
{
    return sResolved;
}

const std::string& ProfileMode::error()
{
    return sError;
}

const ProfileSession::Context& ProfileMode::session()
{
    return sSession;
}

ProfileMetadata* ProfileMode::metadata()
{
    return sMetadata.get();
}

ProfileAvatars::Manifest* ProfileMode::manifest()
{
    return sManifest.has_value() ? &*sManifest : nullptr;
}

ProfileSettings::Store* ProfileMode::settingsStore()
{
    return sSettings.get();
}

RevisionStore* ProfileMode::revisions()
{
    return sRevisions.get();
}

ProfileState::SqliteStore* ProfileMode::sqliteStoreForSystem(const std::string& system,
                                                             const bool collectionSystem)
{
    // SqliteStore is the only ProfileState::Store implementation in profile mode, so the cast is
    // the same object storeForSystem() hands out.
    return static_cast<ProfileState::SqliteStore*>(storeForSystem(system, collectionSystem));
}

ProfileState::Store* ProfileMode::storeForSystem(const std::string& system,
                                                 const bool collectionSystem)
{
    if (!sMode || !sSession.active() || collectionSystem || system.empty())
        return nullptr;

    if (!sDatabase || !sRevisions || !sDatabase->isResolved())
        return nullptr;

    const std::map<std::string, std::unique_ptr<ProfileState::SqliteStore>>::iterator existing {
        sStores.find(system)};
    if (existing != sStores.end())
        return existing->second.get();

    ProfileState::Session storeSession;
    storeSession.profileId = sSession.profileId();
    // The catalog carries H, E and S but not P. P is the parent of H in the layout the launcher
    // generates; the store itself only uses the system.
    storeSession.profileRoot = Utils::FileSystem::getParent(sSession.entry().home);
    storeSession.stateDirectory = sSession.entry().appdata + "/profile-state";
    storeSession.system = system;

    std::unique_ptr<ProfileState::SqliteStore> store {
        std::make_unique<ProfileState::SqliteStore>(storeSession, *sDatabase, *sRevisions)};
    ProfileState::SqliteStore* result {store.get()};
    sStores.emplace(system, std::move(store));
    return result;
}

bool ProfileMode::storesResolved()
{
    if (!sMode)
        return true;

    if (!sSession.active() || !sResolved)
        return false;

    for (const std::pair<const std::string, std::unique_ptr<ProfileState::SqliteStore>>& entry :
         sStores) {
        if (!entry.second->isResolved())
            return false;
    }

    return true;
}

std::string ProfileMode::unresolvedReason()
{
    std::string reason;

    if (sMode && !sSession.active())
        return sSession.error().empty() ? "the profile session is unresolved" : sSession.error();

    if (sMode && !sResolved && !sError.empty())
        reason = sError;

    for (const std::pair<const std::string, std::unique_ptr<ProfileState::SqliteStore>>& entry :
         sStores) {
        if (entry.second->isResolved())
            continue;

        if (!reason.empty())
            reason += "\n";
        reason += entry.first + ": ";
        const std::vector<std::string>& errors {entry.second->loadErrors()};
        reason += errors.empty() ? "the personal state is unresolved" : errors.front();
    }

    return reason;
}

bool ProfileMode::hasRecoverableStore()
{
    return false;
}

bool ProfileMode::recoverStores()
{
    return storesResolved();
}

bool ProfileMode::reloadMetadata()
{
    if (!sSession.active() || !sDatabase || !sRevisions)
        return false;

    sMetadata = std::make_unique<ProfileMetadata>(sSession.profileId(), *sDatabase, *sRevisions);
    sResolved = sMetadata->isResolved() && sManifest.has_value();
    if (!sMetadata->isResolved()) {
        sError = sMetadata->loadErrors().empty() ? "the profile metadata is unresolved"
                                                 : sMetadata->loadErrors().front();
    }

    return sMetadata->isResolved();
}

bool ProfileMode::save(std::string& error)
{
    if (!sMetadata) {
        error = "the profile metadata is not loaded";
        return false;
    }

    const ProfileState::FlushResult result {sMetadata->flush()};
    if (result.status == ProfileState::FlushStatus::failure) {
        error = result.reason;
        return false;
    }

    if (!checkpoint(error))
        return false;

    error.clear();
    return true;
}

bool ProfileMode::hasPendingWrites()
{
    if (!sSession.active())
        return false;

    if (sMetadata != nullptr && sMetadata->hasPendingWrites())
        return true;

    for (const auto& entry : sStores) {
        if (entry.second != nullptr && entry.second->hasPendingWrites())
            return true;
    }

    return false;
}

bool ProfileMode::flushForHistory(std::string& error)
{
    if (!Settings::getInstance()->saveFile()) {
        error = "settings: the file could not be written";
        return false;
    }
    // The metadata row is a store of its own; ProfileMetadata::rollback refuses a staged change,
    // so a history entry point has to flush it before it rolls anything back.
    if (sMetadata && sMetadata->hasPendingWrites()) {
        const ProfileState::FlushResult result {sMetadata->flush()};
        if (result.status == ProfileState::FlushStatus::failure) {
            error = result.reason;
            return false;
        }
    }
    const std::vector<std::pair<std::string, std::string>> failures {flushStores()};
    if (!failures.empty()) {
        error.clear();
        for (const auto& failure : failures)
            error += failure.first + ": " + failure.second + "; ";
        if (!error.empty())
            error.pop_back(), error.pop_back();
        return false;
    }
    error.clear();
    return true;
}

std::vector<std::pair<std::string, std::string>> ProfileMode::flushStores()
{
    // Legacy mode owns no profile database. main.cpp calls this unconditionally at shutdown, and
    // a session that never entered profile mode must not report a save failure for a database it
    // never opened.
    if (!sMode)
        return {};

    std::vector<std::pair<std::string, std::string>> failures;

    // The persistence gate is process-wide. While any store is unresolved, nothing is written,
    // including stores that have just recovered from a backup: their dirty state stays staged in
    // memory until the whole profile resolves. Report every skipped store so a shutdown cannot
    // look like a successful flush.
    if (!storesResolved()) {
        if (sMode) {
            LOG(LogWarning) << "Profile mode: not flushing personal state while the profile is "
                               "unresolved";
            for (const std::pair<const std::string, std::unique_ptr<ProfileState::SqliteStore>>&
                     entry : sStores) {
                failures.emplace_back(entry.first,
                                      "the profile state is unresolved; nothing was written");
            }
        }

        if (failures.empty())
            failures.emplace_back("profile",
                                  "the profile state is unresolved; nothing was written");
        return failures;
    }

    for (std::pair<const std::string, std::unique_ptr<ProfileState::SqliteStore>>& entry : sStores) {
        const ProfileState::FlushResult result {entry.second->flush()};
        if (result.status == ProfileState::FlushStatus::failure)
            failures.emplace_back(entry.first, result.reason);
    }

    if (!failures.empty())
        return failures;

    // A clean flush is followed by a WAL checkpoint, so a stopped session leaves one complete
    // profile.db. A checkpoint failure is reported, never hidden.
    if (sDatabase != nullptr) {
        std::string error;
        if (!checkpoint(error))
            failures.emplace_back("profile", "could not checkpoint the profile database: " + error);
    }

    return failures;
}
