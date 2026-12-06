//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  ProfileChooserModelTests.cpp
//
//  Test cases for the chooser data model: catalog order, read-only metadata, avatar resolution,
//  highlight and notice rules, duplicate names, the write-refusing seam and FIFO safety.
//

#include "TestHarness.h"

#include "Log.h"
#include "profiles/ProfileChooserModel.h"
#include "profiles/ProfileSession.h"
#include "utils/FileSystemUtil.h"

#include "ProfileDatabaseTestSupport.h"
#include "profiles/ProfileStateFile.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sA {"11111111-1111-4111-8111-111111111111"};
    constexpr const char* sB {"22222222-2222-4222-8222-222222222222"};
    constexpr const char* sC {"33333333-3333-4333-8333-333333333333"};

    void writeFile(const fs::path& path, const std::string& contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << contents;
    }

    // A three-profile catalog: A resolved with a known avatar, B ("Dolly") resolved with an
    // unknown avatar id, C with a corrupt metadata file.
    struct Fixture {
        fs::path root;
        ProfileSession::Catalog catalog;

        explicit Fixture(const std::string& name, const std::string& defaultId = sA)
            : root {fs::temp_directory_path() / ("es-de-chooser-" + name)}
        {
            fs::remove_all(root);
            fs::create_directories(root);
            writeFile(root / "avatars.json",
                      "{\"version\":1,\"default\":\"dog\",\"avatars\":["
                      "{\"id\":\"dog\",\"file\":\"dog.png\",\"label\":\"Dog\"}]}\n");
            EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(root / "a.db", sA, "David",
                                                                   "dog"));
            EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(root / "b.db", sB, "Dolly",
                                                                   "ghost"));
            writeFile(root / "c.db", "{not json");
            writeFile(root / "catalog.json",
                      "{\"version\":1,\"default\":\"" + defaultId +
                          "\",\"libraryRoot\":\"" + root.string() +
                          "/library\",\"avatarManifest\":\"" + (root / "avatars.json").string() +
                          "\",\"profiles\":[" + entry(sA, "a.json") + "," + entry(sB, "b.json") +
                          "," + entry(sC, "c.json") + "]}\n");
            std::string bytes;
            ProfileState::systemFileOperations().readFile((root / "catalog.json").string(),
                                                          bytes);
            std::string error;
            EXPECT(ProfileSession::readCatalog(bytes, catalog, error));
        }

        std::string entry(const std::string& id, const std::string& metadataFile) const
        {
            const fs::path home {root / "home" / id};
            return "{\"id\":\"" + id + "\",\"metadata\":\"" + (root / metadataFile).string() +
                   "\",\"home\":\"" + home.string() + "\",\"appdata\":\"" +
                   (home / "ES-DE").string() + "\",\"saves\":\"" + (home / "saves").string() +
                   "\",\"xdgConfigHome\":\"" + (home / ".config").string() +
                   "\",\"xdgDataHome\":\"" + (home / ".local/share").string() +
                   "\",\"xdgStateHome\":\"" + (home / ".local/state").string() +
                   "\",\"xdgCacheHome\":\"" + (home / ".cache").string() + "\"}";
        }

        void writeLast(const std::string& id) const
        {
            writeFile(root / "session/last-profile.json",
                      "{\"schema\":\"nitropie.profile-last\",\"version\":1,\"profileId\":\"" +
                          id + "\",\"committedAt\":\"2026-01-01T00:00:00Z\"}\n");
        }

        void writeNotice(const std::string& kind, const std::string& profileId) const
        {
            writeFile(root / "session/session-notice.json",
                      "{\"schema\":\"nitropie.profile-session-notice\",\"version\":1,"
                      "\"kind\":\"" +
                          kind + "\",\"profileId\":" +
                          (profileId.empty() ? std::string {"null"} :
                                               "\"" + profileId + "\"") +
                          ",\"message\":\"failed\",\"at\":\"2026-01-01T00:00:00Z\"}\n");
        }

        fs::path session() const { return root / "session"; }
    };

    // The read-only proof: any write, rename, remove or sync fails the test.
    class WriteRefusingFiles final : public ProfileState::FileOperations
    {
    public:
        int writes {0};
        int renames {0};
        int removes {0};
        int syncs {0};

        ProfileState::ReadStatus readFile(const std::string& path,
                                          std::string& contents) override
        {
            return ProfileState::systemFileOperations().readFile(path, contents);
        }

        bool writeFile(const std::string&, const std::string&) override
        {
            ++writes;
            return false;
        }

        bool writeNewFile(const std::string&, const std::string&) override
        {
            ++writes;
            return false;
        }

        bool syncFile(const std::string&) override
        {
            ++syncs;
            return false;
        }

        bool renameFile(const std::string&, const std::string&) override
        {
            ++renames;
            return false;
        }

        bool syncDirectory(const std::string&) override
        {
            ++syncs;
            return false;
        }

        bool removeFile(const std::string&) override
        {
            ++removes;
            return false;
        }
    };
} // namespace

TEST_CASE(chooserEntriesFollowTheCatalogOrder)
{
    Fixture fixture {"entries"};
    ProfileChooser::Model model {ProfileChooser::Model::load(
        fixture.catalog, fixture.session().string(), "", ProfileState::systemFileOperations())};

    EXPECT(model.isUsable());
    EXPECT(model.entries().size() == 3);
    EXPECT(model.highlight() == 0);

    const ProfileChooser::Entry& a {model.entries()[0]};
    EXPECT(a.id == sA);
    EXPECT(a.displayName == "David");
    EXPECT(a.avatarId == "dog");
    EXPECT(a.displayedAvatarId == "dog");
    EXPECT(a.avatarImagePath == (fixture.root / "dog.png").string());
    EXPECT(a.resolved && a.isDefault && a.isLast && a.problem.empty());

    const ProfileChooser::Entry& b {model.entries()[1]};
    EXPECT(b.id == sB);
    EXPECT(b.displayName == "Dolly");
    // The stored avatar id is unknown to the manifest: display the default, keep the value.
    EXPECT(b.avatarId == "ghost");
    EXPECT(b.displayedAvatarId == "dog");
    EXPECT(b.avatarImagePath == (fixture.root / "dog.png").string());
    EXPECT(b.resolved && !b.isDefault);

    const ProfileChooser::Entry& c {model.entries()[2]};
    EXPECT(c.id == sC);
    EXPECT(c.displayName == ProfileChooser::PLACEHOLDER_NAME);
    EXPECT(!c.resolved);
    EXPECT(!c.problem.empty());
    EXPECT(c.displayedAvatarId == "dog");

    EXPECT(model.duplicateNames().empty());
    EXPECT(!model.notice().present);
}

TEST_CASE(chooserPrefersTheCatalogMetadataProjection)
{
    const fs::path root {fs::temp_directory_path() / "es-de-chooser-authoritative"};
    fs::remove_all(root);
    fs::create_directories(root);
    writeFile(root / "avatars.json",
              "{\"version\":1,\"default\":\"dog\",\"avatars\":["
              "{\"id\":\"dog\",\"file\":\"dog.png\",\"label\":\"Dog\"},"
              "{\"id\":\"cat\",\"file\":\"cat.png\",\"label\":\"Cat\"}]}\n");

    ProfileSession::Catalog catalog;
    catalog.defaultProfile = sA;
    catalog.libraryRoot = (root / "library").string();
    catalog.avatarManifest = (root / "avatars.json").string();
    ProfileSession::CatalogEntry entry;
    entry.id = sA;
    // The metadata file deliberately does not exist: the catalog projection is
    // authoritative in a supervised session and must not be replaced by the
    // profile_meta fallback.
    entry.metadata = (root / "missing.json").string();
    entry.home = (root / "home").string();
    entry.appdata = (root / "appdata").string();
    entry.saves = (root / "saves").string();
    entry.xdgConfigHome = (root / "config").string();
    entry.xdgDataHome = (root / "data").string();
    entry.xdgStateHome = (root / "state").string();
    entry.xdgCacheHome = (root / "cache").string();
    entry.displayName = "Renamed";
    entry.avatar = "cat";
    catalog.profiles.push_back(entry);

    const ProfileChooser::Model model {ProfileChooser::Model::load(
        catalog, "", "", ProfileState::systemFileOperations())};
    EXPECT(model.isUsable());
    EXPECT(model.entries().size() == 1);
    const ProfileChooser::Entry& a {model.entries()[0]};
    EXPECT(a.resolved);
    EXPECT(a.displayName == "Renamed");
    EXPECT(a.avatarId == "cat");
    EXPECT(a.displayedAvatarId == "cat");
    EXPECT(a.avatarImagePath == (root / "cat.png").string());
    EXPECT(a.problem.empty());

    // Without a catalog projection the profile_meta file remains the standalone
    // fallback.
    ProfileSession::Catalog fallback {catalog};
    fallback.profiles[0].displayName.clear();
    fallback.profiles[0].avatar.clear();
    const ProfileChooser::Model legacy {ProfileChooser::Model::load(
        fallback, "", "", ProfileState::systemFileOperations())};
    EXPECT(!legacy.entries()[0].resolved);
    EXPECT(legacy.entries()[0].displayName == ProfileChooser::PLACEHOLDER_NAME);
    fs::remove_all(root);
}

TEST_CASE(chooserFallsBackToTheBakedInAvatarsWithoutACatalogManifest)
{
    Fixture fixture {"baked-in-avatars"};
    fixture.catalog.avatarManifest.clear();
    fixture.catalog.allowGuestProfile = true;
    fixture.catalog.allowSelfSignup = true;
    Utils::FileSystem::setExePath("");

    const ProfileChooser::Model model {ProfileChooser::Model::load(
        fixture.catalog, "", "", ProfileState::systemFileOperations())};
    EXPECT(model.isUsable());
    EXPECT(model.entries().size() == 5);
    // A is seeded with the real "dog" avatar; the catalog names no manifest, so
    // the chooser must resolve it from the baked-in resources.
    const std::string bakedIn {fs::path {ES_APP_RESOURCES_DIR} / "avatars" / "dog.png"};
    EXPECT(fs::exists(bakedIn));
    EXPECT(!model.entries()[0].avatarImagePath.empty());
    if (fs::exists(bakedIn) && !model.entries()[0].avatarImagePath.empty())
        EXPECT(fs::equivalent(model.entries()[0].avatarImagePath, bakedIn));

    // Guest uses the trenchcoat icon; New Profile carries no avatar image over its plus sign.
    const ProfileChooser::Entry& guest {model.entries()[3]};
    const std::string trenchcoat {fs::path {ES_APP_RESOURCES_DIR} / "avatars" / "trenchcoat.png"};
    EXPECT(guest.kind == ProfileChooser::Kind::Guest);
    EXPECT(guest.displayedAvatarId == "trenchcoat");
    EXPECT(fs::exists(trenchcoat) && !guest.avatarImagePath.empty());
    if (fs::exists(trenchcoat) && !guest.avatarImagePath.empty())
        EXPECT(fs::equivalent(guest.avatarImagePath, trenchcoat));

    const ProfileChooser::Entry& signup {model.entries()[4]};
    EXPECT(signup.kind == ProfileChooser::Kind::NewProfile);
    EXPECT(signup.displayedAvatarId.empty());
    EXPECT(signup.avatarImagePath.empty());
}

TEST_CASE(chooserReplaysTheCatalogProjectionOverAStaleMetadataRow)
{
    Fixture fixture {"stale-projection"};
    fixture.catalog.profiles[0].displayName = "Renamed";
    fixture.catalog.profiles[0].avatar = "dog";
    const ProfileChooser::Model model {ProfileChooser::Model::load(
        fixture.catalog, "", "", ProfileState::systemFileOperations())};
    EXPECT(model.isUsable());
    // profile_meta still says "David"; the committed catalog projection wins.
    EXPECT(model.entries()[0].displayName == "Renamed");
    EXPECT(model.entries()[0].avatarId == "dog");
    EXPECT(model.entries()[0].resolved);
}

TEST_CASE(chooserOrdersDefaultThenCatalogThenGuestAndNewProfile)
{
    Fixture fixture {"order", sB};
    fixture.catalog.allowGuestProfile = true;
    fixture.catalog.allowSelfSignup = true;
    ProfileChooser::Model model {ProfileChooser::Model::load(
        fixture.catalog, fixture.session().string(), "", ProfileState::systemFileOperations())};
    EXPECT(model.entries().size() == 5);
    // Default first, then the remaining catalog order.
    EXPECT(model.entries()[0].id == sB);
    EXPECT(model.entries()[0].isDefault);
    EXPECT(model.entries()[1].id == sA);
    EXPECT(model.entries()[2].id == sC);
    EXPECT(model.entries()[3].kind == ProfileChooser::Kind::Guest);
    EXPECT(model.entries()[4].kind == ProfileChooser::Kind::NewProfile);
    // The carousel starts on the default profile.
    EXPECT(model.highlight() == 0);

    // Disabled toggles leave no Guest or New Profile entries.
    fixture.catalog.allowGuestProfile = false;
    fixture.catalog.allowSelfSignup = false;
    ProfileChooser::Model plain {ProfileChooser::Model::load(
        fixture.catalog, fixture.session().string(), "", ProfileState::systemFileOperations())};
    EXPECT(plain.entries().size() == 3);
    EXPECT(plain.entries()[0].id == sB);
    EXPECT(plain.entries()[1].id == sA);
    EXPECT(plain.entries()[2].id == sC);
    EXPECT(plain.highlight() == 0);
}

TEST_CASE(chooserLastProfilePromotesTheProfileToTheFront)
{
    // The supervisor writes last-profile.json on a normal logout; the chooser must
    // lead with that profile even when the catalog default is still another one.
    Fixture fixture {"highlight"};
    fixture.writeLast(sB);
    ProfileChooser::Model model {ProfileChooser::Model::load(
        fixture.catalog, fixture.session().string(), "", ProfileState::systemFileOperations())};
    EXPECT(model.highlight() == 0);
    EXPECT(model.entries().size() == 3);
    EXPECT(model.entries()[0].id == sB);
    EXPECT(model.entries()[0].isLast);
    EXPECT(!model.entries()[0].isDefault);
    EXPECT(model.entries()[1].id == sA);
    EXPECT(model.entries()[1].isDefault);
    EXPECT(model.entries()[2].id == sC);

    // An unknown last-profile id falls back to the catalog default.
    fixture.writeLast("44444444-4444-4444-8444-444444444444");
    ProfileChooser::Model unknown {ProfileChooser::Model::load(
        fixture.catalog, fixture.session().string(), "", ProfileState::systemFileOperations())};
    EXPECT(unknown.entries()[0].id == sA);
    EXPECT(unknown.entries()[0].isDefault);
    EXPECT(unknown.highlight() == 0);

    // Guest is not a permanent entry, so naming it cannot lead the catalog order.
    fixture.catalog.allowGuestProfile = true;
    fixture.writeLast("00000000-0000-4000-8000-000000000000");
    ProfileChooser::Model guest {ProfileChooser::Model::load(
        fixture.catalog, fixture.session().string(), "", ProfileState::systemFileOperations())};
    EXPECT(guest.entries()[0].id == sA);
    EXPECT(guest.entries().back().kind == ProfileChooser::Kind::Guest);
}

TEST_CASE(chooserHighlightFallsBackToTheDefault)
{
    std::vector<std::string> logs;
    const auto sink {[&logs](const std::string& message) { logs.push_back(message); }};

    // Last profile names an id outside the catalog.
    // Default is B, so a mutant that accepts an unknown last id highlights A instead.
    Fixture unknown {"highlight-unknown", sB};
    unknown.writeLast("44444444-4444-4444-8444-444444444444");
    ProfileChooser::Model first {ProfileChooser::Model::load(
        unknown.catalog, unknown.session().string(), "", ProfileState::systemFileOperations(),
        sink)};
    EXPECT(first.highlight() == 0);
    EXPECT(first.entries()[0].isDefault);
    EXPECT(logs.size() == 1 && logs[0].find("outside the catalog") != std::string::npos);

    // Malformed file.
    logs.clear();
    Fixture malformed {"highlight-malformed"};
    writeFile(malformed.session() / "last-profile.json", "{not json");
    ProfileChooser::Model second {ProfileChooser::Model::load(
        malformed.catalog, malformed.session().string(), "",
        ProfileState::systemFileOperations(), sink)};
    EXPECT(second.highlight() == 0);
    EXPECT(logs.size() == 1);

    // Wrong schema.
    logs.clear();
    Fixture wrongSchema {"highlight-schema"};
    writeFile(wrongSchema.session() / "last-profile.json",
              "{\"schema\":\"nitropie.profile\",\"version\":1,\"profileId\":\"" +
                  std::string {sB} + "\",\"committedAt\":\"2026-01-01T00:00:00Z\"}\n");
    ProfileChooser::Model third {ProfileChooser::Model::load(
        wrongSchema.catalog, wrongSchema.session().string(), "",
        ProfileState::systemFileOperations(), sink)};
    EXPECT(third.highlight() == 0);

    // Absent file is silent.
    logs.clear();
    Fixture absent {"highlight-absent"};
    ProfileChooser::Model fourth {ProfileChooser::Model::load(
        absent.catalog, absent.session().string(), "", ProfileState::systemFileOperations(),
        sink)};
    EXPECT(fourth.highlight() == 0);
    EXPECT(logs.empty());
}

TEST_CASE(chooserNoticeParsing)
{
    for (const char* kind : {"start-failed", "switch-aborted", "switch-interrupted",
                             "session-recovered", "last-profile-unknown"}) {
        Fixture fixture {std::string {"notice-"} + kind};
        fixture.writeNotice(kind, sA);
        ProfileChooser::Model model {ProfileChooser::Model::load(
            fixture.catalog, fixture.session().string(),
            (fixture.session() / "session-notice.json").string(),
            ProfileState::systemFileOperations())};
        EXPECT(model.notice().present);
        EXPECT(model.notice().kind == kind);
        EXPECT(model.notice().profileId == sA);
        EXPECT(model.notice().message == "failed");
    }

    std::vector<std::string> logs;
    const auto sink {[&logs](const std::string& message) { logs.push_back(message); }};

    Fixture unknown {"notice-unknown"};
    unknown.writeNotice("bogus-kind", "");
    ProfileChooser::Model ignored {ProfileChooser::Model::load(
        unknown.catalog, unknown.session().string(),
        (unknown.session() / "session-notice.json").string(), ProfileState::systemFileOperations(),
        sink)};
    EXPECT(!ignored.notice().present);
    EXPECT(logs.size() == 1 && logs[0].find("unknown notice kind") != std::string::npos);

    logs.clear();
    Fixture wrongSchema {"notice-schema"};
    writeFile(wrongSchema.session() / "session-notice.json",
              "{\"schema\":\"nitropie.profile-last\",\"version\":1,\"kind\":\"start-failed\","
              "\"profileId\":null,\"message\":\"x\",\"at\":\"2026-01-01T00:00:00Z\"}\n");
    ProfileChooser::Model rejected {ProfileChooser::Model::load(
        wrongSchema.catalog, wrongSchema.session().string(),
        (wrongSchema.session() / "session-notice.json").string(),
        ProfileState::systemFileOperations(), sink)};
    EXPECT(!rejected.notice().present);
    EXPECT(logs.size() == 1);
}

TEST_CASE(chooserLogsDuplicateDisplayNames)
{
    Fixture fixture {"duplicates"};
    EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(fixture.root / "d.db", sC, "David",
                                                           "dog"));
    writeFile(fixture.root / "catalog.json",
              "{\"version\":1,\"default\":\"" + std::string {sA} +
                  "\",\"libraryRoot\":\"" + fixture.root.string() +
                  "/library\",\"avatarManifest\":\"" + (fixture.root / "avatars.json").string() +
                  "\",\"profiles\":[" + fixture.entry(sA, "a.json") + "," +
                  fixture.entry(sC, "d.json") + "]}\n");
    std::string bytes;
    ProfileState::systemFileOperations().readFile((fixture.root / "catalog.json").string(), bytes);
    ProfileSession::Catalog catalog;
    std::string error;
    EXPECT(ProfileSession::readCatalog(bytes, catalog, error));

    std::vector<std::string> logs;
    ProfileChooser::Model model {ProfileChooser::Model::load(
        catalog, fixture.session().string(), "", ProfileState::systemFileOperations(),
        [&logs](const std::string& message) { logs.push_back(message); })};
    EXPECT(model.duplicateNames().size() == 1 && model.duplicateNames()[0] == "David");
    EXPECT(logs.size() == 1);
    EXPECT(!logs.empty() && logs[0].find("duplicate display name") != std::string::npos);
    EXPECT(!logs.empty() && logs[0].find(sA) != std::string::npos);
    EXPECT(!logs.empty() && logs[0].find(sC) != std::string::npos);
}

TEST_CASE(chooserNeverWritesAndSurvivesAFifo)
{
    Fixture fixture {"read-only"};
    fixture.writeLast(sB);
    fixture.writeNotice("switch-aborted", sB);
    WriteRefusingFiles files;
    ProfileChooser::Model model {ProfileChooser::Model::load(
        fixture.catalog, fixture.session().string(),
        (fixture.session() / "session-notice.json").string(), files)};
    EXPECT(model.entries().size() == 3);
    EXPECT(model.highlight() == 0);
    EXPECT(model.notice().present);
    EXPECT(files.writes == 0 && files.renames == 0 && files.removes == 0 && files.syncs == 0);

    // A FIFO planted at the last-profile path must not block; the file is ignored.
    Fixture fifo {"fifo"};
    fs::create_directories(fifo.session());
    EXPECT(mkfifo((fifo.session() / "last-profile.json").c_str(), 0600) == 0);
    std::vector<std::string> logs;
    ProfileChooser::Model survived {ProfileChooser::Model::load(
        fifo.catalog, fifo.session().string(), "", ProfileState::systemFileOperations(),
        [&logs](const std::string& message) { logs.push_back(message); })};
    EXPECT(survived.isUsable());
    EXPECT(survived.highlight() == 0);
    EXPECT(logs.size() == 1);
}

namespace
{
    std::string withLoginFacts(const std::string& entry,
                               const std::string& role,
                               const bool passcodeRequired,
                               const bool mustSetPassword)
    {
        return entry.substr(0, entry.size() - 1) + ",\"role\":\"" + role +
               "\",\"passcodeRequired\":" + (passcodeRequired ? "true" : "false") +
               ",\"mustSetPassword\":" + (mustSetPassword ? "true" : "false") + "}";
    }
} // namespace

TEST_CASE(chooserRendersGuestAndSignupFromTheCatalogToggles)
{
    Fixture fixture {"toggles"};
    const std::string catalog {
        "{\"version\":1,\"allowGuestProfile\":true,\"allowSelfSignup\":true,\"default\":\"" +
        std::string {sA} + "\",\"libraryRoot\":\"" + fixture.root.string() +
        "/library\",\"avatarManifest\":\"" + (fixture.root / "avatars.json").string() +
        "\",\"profiles\":[" + withLoginFacts(fixture.entry(sA, "a.json"), "admin", false, true) +
        "," + withLoginFacts(fixture.entry(sB, "b.json"), "user", true, false) + "]}\n"};
    writeFile(fixture.root / "catalog-flags.json", catalog);
    std::string bytes;
    ProfileState::systemFileOperations().readFile((fixture.root / "catalog-flags.json").string(),
                                                  bytes);
    ProfileSession::Catalog parsed;
    std::string error;
    EXPECT(ProfileSession::readCatalog(bytes, parsed, error));
    EXPECT(error.empty());
    EXPECT(parsed.allowGuestProfile && parsed.allowSelfSignup);
    EXPECT(parsed.profiles[0].role == "admin");
    EXPECT(!parsed.profiles[0].passcodeRequired);
    EXPECT(parsed.profiles[0].mustSetPassword);
    EXPECT(parsed.profiles[1].passcodeRequired);

    ProfileChooser::Model model {ProfileChooser::Model::load(
        parsed, fixture.session().string(), "", ProfileState::systemFileOperations())};
    EXPECT(model.isUsable());
    EXPECT(model.entries().size() == 4);
    EXPECT(model.entries()[0].kind == ProfileChooser::Kind::Profile);
    EXPECT(model.entries()[0].mustSetPassword);
    EXPECT(model.entries()[1].kind == ProfileChooser::Kind::Profile);
    EXPECT(model.entries()[1].passcodeRequired);

    const ProfileChooser::Entry& guest {model.entries()[2]};
    EXPECT(guest.kind == ProfileChooser::Kind::Guest);
    EXPECT(guest.displayName == "Guest");
    EXPECT(guest.resolved && guest.id.empty());

    const ProfileChooser::Entry& signup {model.entries()[3]};
    EXPECT(signup.kind == ProfileChooser::Kind::NewProfile);
    EXPECT(signup.displayName == "New Profile");
    EXPECT(signup.resolved && signup.id.empty());
}

TEST_CASE(chooserCatalogRejectsInvalidLoginFacts)
{
    Fixture fixture {"invalid-facts"};
    const std::string profile {fixture.entry(sA, "a.json")};
    const auto catalog = [&](const std::string& facts, const std::string& flags) {
        return "{\"version\":1," + flags + "\"default\":\"" + std::string {sA} +
               "\",\"libraryRoot\":\"" + fixture.root.string() +
               "/library\",\"avatarManifest\":\"" + (fixture.root / "avatars.json").string() +
               "\",\"profiles\":[" + facts + "]}\n";
    };
    const auto rejects = [&](const std::string& facts, const std::string& flags) {
        std::string bytes {catalog(facts, flags)};
        ProfileSession::Catalog parsed;
        std::string error;
        return !ProfileSession::readCatalog(bytes, parsed, error) && !error.empty();
    };

    // A first-login profile is launched, not gated; both facts at once is a
    // contradiction the chooser refuses to guess about.
    EXPECT(rejects(withLoginFacts(profile, "user", true, true), ""));
    // Guest is never a catalog entry.
    EXPECT(rejects(withLoginFacts(profile, "guest", false, false), ""));
    // A malformed field is an error, never a silent default.
    EXPECT(rejects(profile + "", "\"allowSelfSignup\":\"yes\","));
    EXPECT(rejects(withLoginFacts(profile, "user", false, false) + "",
                   "\"allowGuestProfile\":1,"));
}
