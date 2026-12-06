//  SPDX-License-Identifier: MIT
//
//  Tests for the offline gamelist split: the fork's shared-only XML writer and its
//  ProfileState serializer, key derivation, wrong-typed values, duplicate keys
//  and reconstruction.
//

#include "TestHarness.h"

#include "MigrationSplit.h"
#include "profiles/RevisionStore.h"
#include "StagingIo.h"
#include "profiles/ProfileRecordKey.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
    std::string testData(const std::string& name)
    {
        std::ifstream file {std::string {MIGRATION_TEST_DATA_DIR} + "/" + name,
                            std::ios::binary};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    // The relative-path helpers treat an existing directory as the system root
    // and a missing one as its parent, so the fixture root must exist.
    const std::string& romRoot()
    {
        static const std::string root {[] {
            const std::filesystem::path path {
                std::filesystem::temp_directory_path() / "es-migration-split" / "roms" /
                "snes"};
            std::filesystem::create_directories(path);
            return path.string();
        }()};
        return root;
    }

    MigrationSplit::SystemRequest requestFor(const std::string& source = "appdata")
    {
        MigrationSplit::SystemRequest request;
        request.system = "snes";
        request.profileId = "bbb35f7a-a579-4721-8510-2f777c27225a";
        request.romRoot = romRoot();
        request.source = source;
        request.gamelist = "inputs/snes/gamelist.xml";
        request.shared = "library/gamelists/snes/gamelist.xml";
        request.state = "profiles/bbb35f7a-a579-4721-8510-2f777c27225a/home/ES-DE/"
                        "profile-state/snes.json";
        return request;
    }

    void reportMismatch(const std::string& what,
                        const std::string& actual,
                        const std::string& expected)
    {
        if (actual != expected) {
            std::printf("--- %s actual ---\n%s\n--- %s expected ---\n%s\n", what.c_str(),
                        actual.c_str(), what.c_str(), expected.c_str());
        }
    }

    bool has(const std::string& text, const std::string& needle)
    {
        return text.find(needle) != std::string::npos;
    }
} // namespace

TEST_CASE(splitMatchesTheForkGoldenBytes)
{
    const std::string bytes {testData("gamelist-personal.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));

    const std::string expectedShared {testData("gamelist-personal-shared.xml")};
    const std::string expectedState {testData("gamelist-personal-state.json")};
    reportMismatch("shared", shared, expectedShared);
    reportMismatch("state", state, expectedState);
    EXPECT(shared == expectedShared);
    EXPECT(state == expectedState);

    EXPECT(result.records == 4);
    EXPECT(result.personalEntries == 4);
    EXPECT(result.source == "appdata");
    EXPECT(result.items.empty());
}

TEST_CASE(sharedDocumentCarriesNoPersonalFieldOrPreference)
{
    const std::string bytes {testData("gamelist-personal.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));

    for (const std::string key : {"<favorite>", "<completed>", "<hidden>", "<hidemetadata>",
                                  "<playcount>", "<playtime>", "<lastplayed>", "<altemulator>",
                                  "<controller>", "<screen>", "<alternativeEmulator>",
                                  "<launchOnOtherScreen>"}) {
        if (has(shared, key))
            std::printf("personal or preference element in the shared output: %s\n", key.c_str());
        EXPECT(!has(shared, key));
    }
    EXPECT(has(shared, "<mysteryTag>keep me</mysteryTag>"));
    EXPECT(has(shared, "<mysteryFolderTag>keep</mysteryFolderTag>"));
    EXPECT(has(shared, "<scraperNotes>"));
    EXPECT(has(shared, "<note>unknown child element</note>"));
}

TEST_CASE(preferencesMoveToTheStateFile)
{
    const std::string bytes {testData("gamelist-personal.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));
    EXPECT(has(state, "\"alternativeEmulator\": \"Snes9x - Current\""));
    EXPECT(has(state, "\"launchOnOtherScreen\": false"));
}

TEST_CASE(wrongTypedValuesAreKeptVerbatim)
{
    const std::string bytes {testData("gamelist-wrongtypes.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));
    EXPECT(has(state, "\"favorite\": \"yes\""));
    EXPECT(has(state, "\"playcount\": \"many\""));
    EXPECT(has(state, "\"lastplayed\": \"2024-01-02\""));
    EXPECT(result.items.size() == 3);
    for (const MigrationSplit::Item& item : result.items)
        EXPECT(!item.blocking);
}

TEST_CASE(duplicateKeysAreRefused)
{
    const std::string bytes {testData("gamelist-duplicate.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(!MigrationSplit::splitSystem(request, bytes, shared, state, result, error));
    EXPECT(has(error, "duplicate record key"));
}

TEST_CASE(invalidUtf8PathCannotBeKeyed)
{
    std::string path {"bad"};
    path.push_back(static_cast<char>(0xff));
    path += ".sfc";
    EXPECT(!ProfileRecordKey::fromPath("snes", ProfileRecordType::game, path).has_value());
}

TEST_CASE(reconstructionDetectsTampering)
{
    const std::string bytes {testData("gamelist-personal.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));

    std::string tampered {shared};
    const std::string from {"<name>First Game</name>"};
    const std::string to {"<name>Renamed Game</name>"};
    const std::size_t position {tampered.find(from)};
    EXPECT(position != std::string::npos);
    if (position != std::string::npos)
        tampered.replace(position, from.size(), to);

    MigrationSplit::SystemResult checked;
    EXPECT(!MigrationSplit::verifySystem(request, bytes, tampered, state, checked, error));
    EXPECT(has(error, "shared field \"name\" differs"));
}

TEST_CASE(reconstructionDetectsUnknownChildTampering)
{
    const std::string bytes {testData("gamelist-personal.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));

    std::string tampered {shared};
    const std::string from {"<mysteryTag>keep me</mysteryTag>"};
    const std::string to {"<mysteryTag>changed</mysteryTag>"};
    const std::size_t position {tampered.find(from)};
    EXPECT(position != std::string::npos);
    if (position != std::string::npos)
        tampered.replace(position, from.size(), to);

    MigrationSplit::SystemResult checked;
    EXPECT(!MigrationSplit::verifySystem(request, bytes, tampered, state, checked, error));
    EXPECT(has(error, "unknown children differ"));
}


TEST_CASE(sha256MatchesStandardVectors)
{
    const std::pair<std::string, std::string> vectors[] {
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
        {std::string(55, 'a'), "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318"},
        {std::string(56, 'a'), "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a"},
        {std::string(63, 'a'), "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34"},
        {std::string(64, 'a'), "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb"},
        {std::string(65, 'a'), "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0"},
        {std::string(119, 'a'), "31eba51c313a5c08226adf18d4a359cfdfd8d2e816b13f4af952f7ea6584dcfb"},
        {std::string(1000000, 'a'),
         "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"},
    };
    for (const auto& vector : vectors) {
        ProfileRevision::Sha256 hash;
        hash.update(vector.first);
        const std::string actual {hash.hex()};
        if (actual != vector.second)
            std::printf("sha256(%zu bytes) = %s, expected %s\n", vector.first.size(),
                        actual.c_str(), vector.second.c_str());
        EXPECT(actual == vector.second);
    }
}

TEST_CASE(sha256HandlesUnevenChunks)
{
    ProfileRevision::Sha256 hash;
    hash.update("a");
    hash.update("b");
    hash.update("c");
    EXPECT(hash.hex() ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    const std::string message(1000000, 'a');
    ProfileRevision::Sha256 chunked;
    std::size_t offset {0};
    const std::size_t sizes[] {1, 3, 7, 61, 63, 64, 65, 1000, 4096};
    std::size_t index {0};
    while (offset < message.size()) {
        const std::size_t size {std::min(sizes[index % 9], message.size() - offset)};
        chunked.update(reinterpret_cast<const unsigned char*>(message.data()) + offset, size);
        offset += size;
        ++index;
    }
    EXPECT(chunked.hex() ==
           "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST_CASE(stagingExistingIdenticalFileIsIdempotent)
{
    const std::filesystem::path directory {
        std::filesystem::temp_directory_path() / "es-migration-staging-idempotent"};
    std::filesystem::create_directories(directory);
    const int root {::open(directory.c_str(), O_RDONLY | O_DIRECTORY)};
    EXPECT(root >= 0);
    std::string error;
    EXPECT(MigrationSplit::writeNoClobber(root, "a/b.txt", "same", error));
    EXPECT(MigrationSplit::writeNoClobber(root, "a/b.txt", "same", error));
    EXPECT(error.empty());
    ::close(root);
}

TEST_CASE(stagingExistingDifferentFileIsRefusedUntouched)
{
    const std::filesystem::path directory {
        std::filesystem::temp_directory_path() / "es-migration-staging-different"};
    std::filesystem::create_directories(directory);
    const int root {::open(directory.c_str(), O_RDONLY | O_DIRECTORY)};
    EXPECT(root >= 0);
    std::string error;
    EXPECT(MigrationSplit::writeNoClobber(root, "a/b.txt", "short", error));
    EXPECT(!MigrationSplit::writeNoClobber(root, "a/b.txt", "longer", error));
    EXPECT(error.find("different bytes") != std::string::npos);
    std::string stored;
    std::string readError;
    EXPECT(MigrationSplit::readStagingFile(root, "a/b.txt", 1024, stored, readError));
    EXPECT(stored == "short");
    ::close(root);
}

TEST_CASE(stagingNamesRejectTraversal)
{
    EXPECT(MigrationSplit::validRelative("a/b.txt"));
    EXPECT(!MigrationSplit::validRelative("../escape"));
    EXPECT(!MigrationSplit::validRelative("a/../b"));
    EXPECT(!MigrationSplit::validRelative("/absolute"));
    EXPECT(!MigrationSplit::validRelative("a//b"));
    EXPECT(!MigrationSplit::validRelative(""));
}

TEST_CASE(nestedPortKeysStayRelative)
{
    const std::string bytes {testData("gamelist-ports.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));

    const std::string expectedShared {testData("gamelist-ports-shared.xml")};
    const std::string expectedState {testData("gamelist-ports-state.json")};
    reportMismatch("ports shared", shared, expectedShared);
    reportMismatch("ports state", state, expectedState);
    EXPECT(shared == expectedShared);
    EXPECT(state == expectedState);

    EXPECT(has(state, "\"path\": \"ports/quake2/baseq2/pak0.pak\""));
    EXPECT(has(state, "\"path\": \"ports/tyrquake/id1/pak0.pak\""));
    EXPECT(has(state, "\"path\": \"ports/quake2\""));
    EXPECT(!has(state, "\"path\": \"./"));
    EXPECT(!has(state, "\"path\": \"/"));
    EXPECT(has(state, "\"type\": \"folder\",\n      \"path\": \"ports/quake2\""));
    EXPECT(has(state, "\"type\": \"game\",\n      \"path\": \"ports/quake2/baseq2/pak0.pak\""));
}

TEST_CASE(legacySourceDoesNotChangeBytes)
{
    const std::string bytes {testData("gamelist-personal.xml")};
    std::string appdataShared;
    std::string appdataState;
    std::string legacyShared;
    std::string legacyState;
    std::string error;
    MigrationSplit::SystemResult appdataResult;
    MigrationSplit::SystemResult legacyResult;
    EXPECT(MigrationSplit::splitSystem(requestFor("appdata"), bytes, appdataShared, appdataState,
                                       appdataResult, error));
    EXPECT(MigrationSplit::splitSystem(requestFor("legacy"), bytes, legacyShared, legacyState,
                                       legacyResult, error));
    EXPECT(appdataShared == legacyShared);
    EXPECT(appdataState == legacyState);
    EXPECT(appdataResult.source == "appdata");
    EXPECT(legacyResult.source == "legacy");
}

TEST_CASE(pathOutsideTheSystemRootIsRefused)
{
    const std::string bytes {testData("gamelist-outside.xml")};
    MigrationSplit::SystemRequest request {requestFor()};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(!MigrationSplit::splitSystem(request, bytes, shared, state, result, error));
    EXPECT(has(error, "outside the system root"));
}

TEST_CASE(legacySourceIsRecorded)
{
    const std::string bytes {testData("gamelist-personal.xml")};
    MigrationSplit::SystemRequest request {requestFor("legacy")};
    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    EXPECT(MigrationSplit::splitSystem(request, bytes, shared, state, result, error));
    EXPECT(result.source == "legacy");
}

namespace
{
    MigrationSplit::MergeRequest mergeRequestFor()
    {
        MigrationSplit::MergeRequest request;
        request.system = "snes";
        request.profileId = "bbb35f7a-a579-4721-8510-2f777c27225a";
        request.romRoot = romRoot();
        request.source = "legacy";
        request.shared = "library/gamelists/snes/gamelist.xml";
        request.state =
            "profiles/bbb35f7a-a579-4721-8510-2f777c27225a/home/ES-DE/profile-state/snes.json";
        request.legacy = "legacy/gamelists/snes/gamelist.xml";
        return request;
    }

    std::string stateWith(const std::string& preferences, const std::string& entries)
    {
        return "{\"schema\":\"nitropie.profile-state\",\"version\":1,\"system\":\"snes\"," +
               std::string {"\"systemPreferences\":{"} + preferences + "},\"entries\":[" + entries +
               "]}";
    }

    std::string splitOf(const std::string& gamelist, std::string& shared, std::string& state)
    {
        MigrationSplit::SystemRequest request {requestFor()};
        MigrationSplit::SystemResult result;
        std::string error;
        if (!MigrationSplit::splitSystem(request, gamelist, shared, state, result, error))
            return error;
        return {};
    }
} // namespace

TEST_CASE(mergeReconstructsThePersonalFixture)
{
    std::string shared;
    std::string state;
    EXPECT(splitOf(testData("gamelist-personal.xml"), shared, state).empty());

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(MigrationSplit::mergeSystem(request, shared, state, legacy, merged, error));
    if (!error.empty())
        std::printf("--- merge error: %s\n", error.c_str());
    EXPECT(error.empty());
    EXPECT(merged.records == 4);
    EXPECT(merged.personalEntries == 4);
    EXPECT(merged.items.empty());

    EXPECT(has(legacy, "<path>./First Game (USA).sfc</path>"));
    EXPECT(has(legacy, "<favorite>true</favorite>"));
    EXPECT(has(legacy, "<playcount>7</playcount>"));
    EXPECT(has(legacy, "<altemulator>Snes9x - Old</altemulator>"));
    EXPECT(has(legacy, "<lastplayed>20240102T030405</lastplayed>"));
    EXPECT(has(legacy, "<completed>true</completed>"));
    EXPECT(has(legacy, "<playtime>1800</playtime>"));
    EXPECT(has(legacy, "<label>Snes9x - Current</label>"));
    EXPECT(has(legacy, "<launchOnOtherScreen>false</launchOnOtherScreen>"));
    EXPECT(has(legacy, "<mysteryTag>keep me</mysteryTag>"));
    EXPECT(has(legacy, "<mysteryFolderTag>keep</mysteryFolderTag>"));
    EXPECT(has(legacy, "<scraperNotes>"));
    // A default personal value is never written.
    EXPECT(!has(legacy, "<favorite>false</favorite>"));
}

TEST_CASE(mergeAppendsProfileOnlyRecords)
{
    const std::string shared {testData("gamelist-personal-shared.xml")};
    const std::string state {stateWith(
        "",
        "{\"type\":\"game\",\"path\":\"Only In Profile.sfc\",\"fields\":"
        "{\"favorite\":true,\"playcount\":2}},"
        "{\"type\":\"folder\",\"path\":\"Only Folder\",\"fields\":{\"favorite\":true}}")};

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(MigrationSplit::mergeSystem(request, shared, state, legacy, merged, error));
    if (!error.empty())
        std::printf("--- merge error: %s\n", error.c_str());
    EXPECT(error.empty());
    EXPECT(merged.records == 6);
    EXPECT(has(legacy, "<path>./Only In Profile.sfc</path>"));
    EXPECT(has(legacy, "<playcount>2</playcount>"));
    EXPECT(has(legacy, "<path>./Only Folder</path>"));
    EXPECT(has(legacy, "<folder>"));
}

TEST_CASE(mergeReportsStaleSharedPersonalStateAndResetsIt)
{
    const std::string shared {"<?xml version=\"1.0\"?>\n<gameList>\n\t<game>\n"
                              "\t\t<path>./Stale.sfc</path>\n\t\t<name>Stale</name>\n"
                              "\t\t<favorite>true</favorite>\n\t</game>\n</gameList>\n"};
    const std::string state {stateWith("", "")};

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(MigrationSplit::mergeSystem(request, shared, state, legacy, merged, error));
    if (!error.empty())
        std::printf("--- merge error: %s\n", error.c_str());
    EXPECT(error.empty());
    bool warned {false};
    for (const MigrationSplit::Item& item : merged.items) {
        EXPECT(!item.blocking);
        if (item.field == "favorite")
            warned = true;
    }
    EXPECT(warned);
    // The stale value is reset, so the produced gamelist carries no favourite.
    EXPECT(has(legacy, "<name>Stale</name>"));
    EXPECT(!has(legacy, "<favorite>"));
}

TEST_CASE(mergeReportsUnknownAndWrongTypedData)
{
    const std::string shared {testData("gamelist-personal-shared.xml")};
    const std::string unknown {stateWith(
        "", "{\"type\":\"game\",\"path\":\"First Game (USA).sfc\",\"fields\":{\"nonsense\":1}}")};
    const std::string wrongType {stateWith(
        "", "{\"type\":\"game\",\"path\":\"First Game (USA).sfc\",\"fields\":{\"favorite\":\"yes\"}}")};

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(MigrationSplit::mergeSystem(request, shared, unknown, legacy, merged, error));
    EXPECT(error.empty());
    EXPECT(!merged.items.empty());
    bool blocking {false};
    for (const MigrationSplit::Item& item : merged.items)
        blocking = blocking || item.blocking;
    EXPECT(blocking);

    MigrationSplit::SystemResult second;
    EXPECT(MigrationSplit::mergeSystem(request, shared, wrongType, legacy, second, error));
    blocking = false;
    for (const MigrationSplit::Item& item : second.items)
        blocking = blocking || item.blocking;
    EXPECT(blocking);
}

TEST_CASE(mergeRefusesTooNewState)
{
    const std::string shared {testData("gamelist-personal-shared.xml")};
    const std::string state {"{\"schema\":\"nitropie.profile-state\",\"version\":2,"
                             "\"system\":\"snes\",\"systemPreferences\":{},\"entries\":[]}"};

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(!MigrationSplit::mergeSystem(request, shared, state, legacy, merged, error));
    EXPECT(has(error, "too new"));
    EXPECT(legacy.empty());
}

TEST_CASE(verifyMergeDetectsATamperedPersonalValue)
{
    std::string shared;
    std::string state;
    EXPECT(splitOf(testData("gamelist-personal.xml"), shared, state).empty());

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(MigrationSplit::mergeSystem(request, shared, state, legacy, merged, error));
    EXPECT(error.empty());

    std::string tampered {legacy};
    const std::string from {"<playcount>7</playcount>"};
    const std::string to {"<playcount>8</playcount>"};
    const std::size_t position {tampered.find(from)};
    EXPECT(position != std::string::npos);
    if (position != std::string::npos)
        tampered.replace(position, from.size(), to);

    MigrationSplit::SystemResult checked;
    EXPECT(!MigrationSplit::verifyMergedSystem(request, shared, state, tampered, checked, error));
    EXPECT(has(error, "playcount"));
}

TEST_CASE(verifyMergeDetectsAnExtraRecord)
{
    std::string shared;
    std::string state;
    EXPECT(splitOf(testData("gamelist-personal.xml"), shared, state).empty());

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(MigrationSplit::mergeSystem(request, shared, state, legacy, merged, error));
    EXPECT(error.empty());

    std::string tampered {legacy};
    const std::string closing {"</gameList>"};
    const std::size_t position {tampered.find(closing)};
    EXPECT(position != std::string::npos);
    if (position != std::string::npos) {
        tampered.insert(position, "\t<game>\n\t\t<path>./Extra.sfc</path>\n"
                                  "\t\t<favorite>true</favorite>\n\t</game>\n");
    }

    MigrationSplit::SystemResult checked;
    EXPECT(!MigrationSplit::verifyMergedSystem(request, shared, state, tampered, checked, error));
    EXPECT(has(error, "record count"));
}

TEST_CASE(verifyMergeDetectsAPreferenceChange)
{
    std::string shared;
    std::string state;
    EXPECT(splitOf(testData("gamelist-personal.xml"), shared, state).empty());

    MigrationSplit::MergeRequest request {mergeRequestFor()};
    std::string legacy;
    std::string error;
    MigrationSplit::SystemResult merged;
    EXPECT(MigrationSplit::mergeSystem(request, shared, state, legacy, merged, error));
    EXPECT(error.empty());

    std::string tampered {legacy};
    const std::string from {"<label>Snes9x - Current</label>"};
    const std::string to {"<label>Snes9x - Modern</label>"};
    const std::size_t position {tampered.find(from)};
    EXPECT(position != std::string::npos);
    if (position != std::string::npos)
        tampered.replace(position, from.size(), to);

    MigrationSplit::SystemResult checked;
    EXPECT(!MigrationSplit::verifyMergedSystem(request, shared, state, tampered, checked, error));
    EXPECT(has(error, "alternative emulator"));
}

TEST_CASE(splitWorksWhenTheRomRootIsAbsentOnDisk)
{
    // A system whose ROM directory is not present must still resolve <path> against the
    // declared start path. Resolving against its parent leaves the original nodes in
    // place and appends duplicates, which doubles the verified record count.
    const std::string bytes {"<?xml version=\"1.0\"?>\n"
                             "<gameList>\n"
                             "\t<folder>\n"
                             "\t\t<path>./Folder</path>\n"
                             "\t\t<name>Folder</name>\n"
                             "\t</folder>\n"
                             "\t<game>\n"
                             "\t\t<path>./Folder/Game.sfc</path>\n"
                             "\t\t<name>Game</name>\n"
                             "\t</game>\n"
                             "\t<game>\n"
                             "\t\t<path>Bare.sfc</path>\n"
                             "\t\t<name>Bare</name>\n"
                             "\t</game>\n"
                             "</gameList>\n"};

    MigrationSplit::SystemRequest request {requestFor()};
    request.romRoot = "/nonexistent/cart0/roms/snes";

    std::string shared;
    std::string state;
    std::string error;
    MigrationSplit::SystemResult result;
    const bool split {
        MigrationSplit::splitSystem(request, bytes, shared, state, result, error)};
    if (!split)
        std::printf("--- split refused: %s ---\n", error.c_str());
    EXPECT(split);
    EXPECT(result.records == 3);

    size_t paths {0};
    for (size_t pos = shared.find("<path>"); pos != std::string::npos;
         pos = shared.find("<path>", pos + 1)) {
        ++paths;
    }
    EXPECT(paths == 3);
    EXPECT(has(shared, "<path>./Folder</path>"));
    EXPECT(has(shared, "<path>./Folder/Game.sfc</path>"));
    EXPECT(has(shared, "<path>./Bare.sfc</path>"));
    EXPECT(!has(shared, "<path>./snes/"));
}
