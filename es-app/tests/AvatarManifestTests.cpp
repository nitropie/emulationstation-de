//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  AvatarManifestTests.cpp
//
//  Test cases for the avatar manifest reader.
//

#include "TestHarness.h"

#include "profiles/AvatarManifest.h"
#include "utils/FileSystemUtil.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace
{
    namespace fs = std::filesystem;

    std::string testData(const std::string& name)
    {
        std::ifstream file {fs::path {ES_APP_TEST_DATA_DIR} / "profile" / name};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    fs::path writeTemp(const std::string& name, const std::string& contents)
    {
        const fs::path path {fs::temp_directory_path() / name};
        std::ofstream file {path};
        file << contents;
        return path;
    }
} // namespace

TEST_CASE(validManifestListsAvatars)
{
    const fs::path path {writeTemp("es-de-avatars-valid.json", testData("avatars.json"))};
    std::string error;

    const std::optional<ProfileAvatars::Manifest> manifest {
        ProfileAvatars::Manifest::load(path.string(), ProfileState::systemFileOperations(), error)};
    EXPECT(manifest.has_value());
    EXPECT(error.empty());
    EXPECT(manifest->defaultId() == "fox");
    EXPECT(manifest->avatars().size() == 3);
    EXPECT(manifest->avatars()[0].id == "cat");
    EXPECT(manifest->avatars()[0].file == "cat.png");
    EXPECT(manifest->avatars()[0].label == "Cat");
    EXPECT(manifest->pathFor(*manifest->find("owl")) == path.parent_path().string() + "/owl.png");
    EXPECT(manifest->displayFor("owl").id == "owl");
    EXPECT(manifest->displayFor("future-avatar").id == "fox");
    EXPECT(manifest->find("future-avatar") == nullptr);
    fs::remove(path);
}

TEST_CASE(duplicateAvatarIdIsRejected)
{
    const fs::path path {writeTemp("es-de-avatars-duplicate.json",
                                   R"({"version":1,"default":"fox","avatars":[)"
                                   R"({"id":"fox","file":"a.png","label":"A"},)"
                                   R"({"id":"fox","file":"b.png","label":"B"}]})")};
    std::string error;
    const auto manifest {
        ProfileAvatars::Manifest::load(path.string(), ProfileState::systemFileOperations(), error)};
    EXPECT(!manifest.has_value());
    EXPECT(error.find("duplicate avatar id") != std::string::npos);
    fs::remove(path);
}

TEST_CASE(missingDefaultIsRejected)
{
    const fs::path path {writeTemp("es-de-avatars-default.json",
                                   R"({"version":1,"default":"fox","avatars":[)"
                                   R"({"id":"cat","file":"cat.png","label":"Cat"}]})")};
    std::string error;
    const auto manifest {
        ProfileAvatars::Manifest::load(path.string(), ProfileState::systemFileOperations(), error)};
    EXPECT(!manifest.has_value());
    EXPECT(error.find("not in the list") != std::string::npos);
    fs::remove(path);
}

TEST_CASE(malformedAvatarIdIsRejected)
{
    const fs::path path {writeTemp("es-de-avatars-id.json",
                                   R"({"version":1,"default":"fox","avatars":[)"
                                   R"({"id":"fox","file":"fox.png","label":"Fox"},)"
                                   R"({"id":"Fox","file":"other.png","label":"Other"}]})")};
    std::string error;
    const auto manifest {
        ProfileAvatars::Manifest::load(path.string(), ProfileState::systemFileOperations(), error)};
    EXPECT(!manifest.has_value());
    EXPECT(error.find("malformed") != std::string::npos);
    fs::remove(path);
}

TEST_CASE(duplicateAvatarFileIsRejected)
{
    const fs::path path {writeTemp("es-de-avatars-file.json",
                                   R"({"version":1,"default":"fox","avatars":[)"
                                   R"({"id":"fox","file":"same.png","label":"Fox"},)"
                                   R"({"id":"cat","file":"same.png","label":"Cat"}]})")};
    std::string error;
    const auto manifest {
        ProfileAvatars::Manifest::load(path.string(), ProfileState::systemFileOperations(), error)};
    EXPECT(!manifest.has_value());
    EXPECT(error.find("twice") != std::string::npos);
    fs::remove(path);
}

TEST_CASE(bakedInAvatarResourcesResolveThroughResourceManager)
{
    // The test binary is linked into the source root beside resources/. Point
    // ResourceManager at it through /proc/self/exe, exactly as the frontend does.
    Utils::FileSystem::setExePath("");

    const std::string manifestPath {ProfileAvatars::defaultManifestPath()};
    const fs::path bakedIn {fs::path {ES_APP_RESOURCES_DIR} / "avatars" / "avatars.json"};
    EXPECT(!manifestPath.empty());
    EXPECT(fs::exists(manifestPath));
    if (!fs::exists(manifestPath) || !fs::exists(bakedIn))
        return;
    EXPECT(fs::equivalent(manifestPath, bakedIn));

    std::string error;
    const std::optional<ProfileAvatars::Manifest> manifest {
        ProfileAvatars::Manifest::load(manifestPath, ProfileState::systemFileOperations(), error)};
    EXPECT(manifest.has_value());
    EXPECT(error.empty());
    if (!manifest.has_value())
        return;

    EXPECT(manifest->defaultId() == "dog");
    // The ids and their order are part of the shipped contract: device.db rows
    // store them, so regenerating the set must not reorder existing avatars.
    const std::vector<std::string> expectedIds {
        "dog",          "dynamite",     "chattering-teeth", "witch-moon",
        "roller-skates", "trenchcoat",  "campfire",         "sandcastle",
        "hockey-stick", "flytrap",      "wave",             "banana-split",
        "robot",        "star-medal",   "shield-swords",    "diving-helmet"};
    EXPECT(manifest->avatars().size() == expectedIds.size());
    const char pngSignature[8] {'\x89', 'P', 'N', 'G', '\r', '\n', '\x1a', '\n'};
    for (std::size_t index {0}; index < manifest->avatars().size(); ++index) {
        const ProfileAvatars::AvatarEntry& avatar {manifest->avatars()[index]};
        if (index < expectedIds.size())
            EXPECT(avatar.id == expectedIds[index]);
        const std::string path {manifest->pathFor(avatar)};
        const bool regular {fs::is_regular_file(path)};
        EXPECT(regular);
        if (!regular)
            continue;
        std::ifstream file {path, std::ios::binary};
        char signature[8] {};
        file.read(signature, 8);
        EXPECT(file.gcount() == 8);
        EXPECT(std::memcmp(signature, pngSignature, 8) == 0);
        EXPECT(fs::file_size(path) > 8);
    }

    // An explicit override still wins for fixtures, and an empty one resolves
    // the baked-in manifest again.
    const std::string explicitPath {"/fixture/avatars/avatars.json"};
    EXPECT(ProfileAvatars::resolveManifestPath(explicitPath) == explicitPath);
    EXPECT(ProfileAvatars::resolveManifestPath("") == manifestPath);
    EXPECT(ProfileAvatars::resolveManifestPath(manifestPath) == manifestPath);
}
