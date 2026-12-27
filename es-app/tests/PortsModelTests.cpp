//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PortsModelTests.cpp
//
//  Tests for the two-root SystemData model (top-level + ports/<system>), hidden port-only
//  backing systems, unified ProfileRecordKey resolution across moves, and two-root gamelist
//  parsing and writing.
//

#include "TestEnvironment.h"
#include "TestHarness.h"

#include "FileData.h"
#include "GamelistFileParser.h"
#include "Settings.h"
#include "SystemData.h"
#include "profiles/ProfileMode.h"
#include "profiles/ProfileRecordKey.h"
#include "profiles/ProfileStateStore.h"

#include "ProfileDatabaseTestSupport.h"

#include <pugixml.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    constexpr const char* sProfileId {"1c8b6d3f-4e05-4a72-9b28-6d3e0f7c5a19"};

    std::string readFile(const fs::path& path)
    {
        std::ifstream file {path, std::ios::binary};
        std::stringstream buffer;
        buffer << file.rdbuf();
        return buffer.str();
    }

    void writeFile(const fs::path& path, const std::string& contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << contents;
    }

    struct ScopedState {
        fs::path customSystemsFile {TestEnvironment::appDataDirectory() / "custom_systems" /
                                    "es_systems.xml"};
        std::string savedSaveMode;
        std::string savedRomDir;
        bool savedParseGamelistOnly;
        bool savedIgnoreGamelist;
        bool savedShowHiddenGames;
        bool savedShowHiddenFiles;
        bool savedSplash;
        bool profileActive {false};

        ScopedState()
            : savedSaveMode {Settings::getInstance()->getString("SaveGamelistsMode")}
            , savedRomDir {Settings::getInstance()->getString("ROMDirectory")}
            , savedParseGamelistOnly {Settings::getInstance()->getBool("ParseGamelistOnly")}
            , savedIgnoreGamelist {Settings::getInstance()->getBool("IgnoreGamelist")}
            , savedShowHiddenGames {Settings::getInstance()->getBool("ShowHiddenGames")}
            , savedShowHiddenFiles {Settings::getInstance()->getBool("ShowHiddenFiles")}
            , savedSplash {Settings::getInstance()->getBool("SplashScreen")}
        {
            Settings::getInstance()->setString("SaveGamelistsMode", "never");
            Settings::getInstance()->setBool("ParseGamelistOnly", false);
            Settings::getInstance()->setBool("IgnoreGamelist", false);
            Settings::getInstance()->setBool("ShowHiddenGames", true);
            Settings::getInstance()->setBool("ShowHiddenFiles", true);
            Settings::getInstance()->setBool("SplashScreen", false);
        }

        void enterProfileMode(const fs::path& sessionRoot, const fs::path& appdata)
        {
            const fs::path session {sessionRoot / "session"};
            fs::create_directories(session);
            const fs::path metadata {session / "profile.json"};
            const fs::path avatars {session / "avatars.json"};
            const fs::path catalog {session / "catalog.json"};
            const fs::path settingsBundle {session / "profile-settings.json"};

            EXPECT(ProfileDatabaseTestSupport::seedProfileMetadata(
                session / "profile.db", sProfileId, "PortsTester", "dog"));
            writeFile(avatars, "{\"version\": 1, \"default\": \"dog\", \"avatars\": [{\"id\": "
                               "\"dog\", \"file\": \"dog.png\", \"label\": \"Dog\"}]}\n");
            const std::string home {(sessionRoot / "home").string()};
            writeFile(
                catalog,
                "{\"version\": 1, \"default\": \"" + std::string {sProfileId} +
                    "\", \"libraryRoot\": \"" + appdata.string() + "\", \"avatarManifest\": \"" +
                    avatars.string() + "\", \"profiles\": [{\"id\": \"" + std::string {sProfileId} +
                    "\", \"metadata\": \"" + metadata.string() + "\", \"home\": \"" + home +
                    "\", \"appdata\": \"" + appdata.string() + "\", \"saves\": \"" + home +
                    "/saves\", \"xdgConfigHome\": \"" + home + "/.config\"" +
                    ", \"xdgDataHome\": \"" + home + "/.local/share\"" + ", \"xdgStateHome\": \"" +
                    home + "/.local/state\"" + ", \"xdgCacheHome\": \"" + home + "/.cache\"}]}\n");
            writeFile(settingsBundle,
                      "{\"schema\": \"nitropie.profile-settings\", \"version\": 1, "
                      "\"policy\": [], \"profiles\": [{\"id\": \"" +
                          std::string {sProfileId} +
                          "\", \"settingsSeed\": [], \"metadataSeed\": "
                          "{\"displayName\": \"PortsTester\", \"avatar\": \"dog\"}}]}\n");

            setenv("NITROPIE_PROFILE_CATALOG", catalog.c_str(), 1);
            setenv("NITROPIE_PROFILE_ID", sProfileId, 1);
            setenv("NITROPIE_PROFILE_SETTINGS", settingsBundle.c_str(), 1);
            ProfileMode::initialize();
            Settings::getInstance()->setString("SaveGamelistsMode", "never");
            Settings::getInstance()->setBool("ParseGamelistOnly", false);
            Settings::getInstance()->setBool("IgnoreGamelist", false);
            Settings::getInstance()->setBool("ShowHiddenGames", false);
            Settings::getInstance()->setBool("ShowHiddenFiles", true);
            Settings::getInstance()->setBool("SplashScreen", false);
            profileActive = true;
        }

        ~ScopedState()
        {
            SystemData::deleteSystems();
            if (profileActive) {
                unsetenv("NITROPIE_PROFILE_CATALOG");
                unsetenv("NITROPIE_PROFILE_ID");
                unsetenv("NITROPIE_PROFILE_SETTINGS");
                ProfileMode::initialize();
            }
            std::error_code ignored;
            fs::remove(customSystemsFile, ignored);
            Settings::getInstance()->setString("SaveGamelistsMode", savedSaveMode);
            Settings::getInstance()->setString("ROMDirectory", savedRomDir);
            Settings::getInstance()->setBool("ParseGamelistOnly", savedParseGamelistOnly);
            Settings::getInstance()->setBool("IgnoreGamelist", savedIgnoreGamelist);
            Settings::getInstance()->setBool("ShowHiddenGames", savedShowHiddenGames);
            Settings::getInstance()->setBool("ShowHiddenFiles", savedShowHiddenFiles);
            Settings::getInstance()->setBool("SplashScreen", savedSplash);
        }
    };

    void writeExclusiveSystemsXml(const fs::path& romsRoot,
                                  const std::vector<std::pair<std::string, std::string>>& systems)
    {
        std::ostringstream xml;
        xml << "<systemList>\n";
        for (const auto& [name, ext] : systems) {
            xml << "  <system>\n"
                << "    <name>" << name << "</name>\n"
                << "    <fullname>" << name << "</fullname>\n"
                << "    <path>" << (romsRoot / name).string() << "</path>\n"
                << "    <extension>" << ext << "</extension>\n"
                << "    <command label=\"Default\">%EMULATOR% %ROM%</command>\n"
                << "    <platform>pc</platform>\n"
                << "    <theme>" << name << "</theme>\n"
                << "  </system>\n";
        }
        xml << "</systemList>\n<loadExclusive/>\n";
        writeFile(TestEnvironment::appDataDirectory() / "custom_systems" / "es_systems.xml",
                  xml.str());
    }

    SystemEnvironmentData* makeEnv(const fs::path& startPath, const std::string& ext)
    {
        SystemEnvironmentData* env {new SystemEnvironmentData};
        env->mStartPath = startPath.string();
        env->mSearchExtensions = {ext};
        env->mLaunchCommands = {{"%EMULATOR% %ROM%", "Default"}};
        return env;
    }

    FileData* findRelative(FileData* root, const std::string& startPath, const std::string& rel)
    {
        if (root == nullptr)
            return nullptr;
        for (FileData* node : root->getChildrenRecursive()) {
            bool contains {false};
            const std::string nodeRel {
                Utils::FileSystem::removeCommonPath(node->getPath(), startPath, contains)};
            if (contains && nodeRel == rel)
                return node;
        }
        return nullptr;
    }

    std::vector<std::string> gamelistPaths(const std::string& xml)
    {
        std::vector<std::string> paths;
        pugi::xml_document doc;
        if (!doc.load_buffer(xml.data(), xml.size()))
            return paths;
        const pugi::xml_node list {doc.child("gameList")};
        for (pugi::xml_node node {list.child("game")}; node; node = node.next_sibling("game"))
            paths.emplace_back(node.child("path").text().get());
        std::sort(paths.begin(), paths.end());
        return paths;
    }

    std::string gamelistDescFor(const std::string& xml, const std::string& path)
    {
        pugi::xml_document doc;
        if (!doc.load_buffer(xml.data(), xml.size()))
            return "<parse-error>";
        const pugi::xml_node list {doc.child("gameList")};
        for (pugi::xml_node node {list.child("game")}; node; node = node.next_sibling("game")) {
            if (std::string {node.child("path").text().get()} == path)
                return node.child("desc").text().get();
        }
        return "<missing>";
    }

    fs::path gamelistFile(const std::string& system)
    {
        return TestEnvironment::appDataDirectory() / "gamelists" / system / "gamelist.xml";
    }
} // namespace

TEST_CASE(portsDirectoryDerivationPositiveAndNegative)
{
    EXPECT(SystemData::portsDirectoryForSystem("/roms/doom", "doom") == "/roms/ports/doom");
    EXPECT(SystemData::portsDirectoryForSystem("/roms/doom/", "doom") == "/roms/ports/doom");
    EXPECT(SystemData::portsDirectoryForSystem("/roms/doom", "ports").empty());
    EXPECT(SystemData::portsDirectoryForSystem("/roms/ports/doom", "doom").empty());
    EXPECT(SystemData::portsDirectoryForSystem("/", "doom").empty());
    EXPECT(SystemData::portsDirectoryForSystem("", "doom").empty());
    EXPECT(SystemData::portsDirectoryForSystem("/roms/doom", "").empty());
}

TEST_CASE(portOnlySystemGoesToHiddenSystemsAndFreesOnDelete)
{
    ScopedState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-ports-only"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "ports" / "doom" / "doom.wad", "wad");
    writeExclusiveSystemsXml(roms, {{"doom", ".wad"}});

    SystemData::loadConfig();

    EXPECT(SystemData::sSystemVector.size() == 1);
    EXPECT(SystemData::sSystemVector.front() == SystemData::getPortsSystem());
    EXPECT(SystemData::sHiddenGameSystems.size() == 1);
    const std::vector<SystemData*> all {SystemData::allGameSystems()};
    EXPECT(all.size() == 1);
    SystemData* doom {SystemData::getSystemByName("doom")};
    EXPECT(doom != nullptr);
    if (doom != nullptr) {
        EXPECT(doom->getPortsRootFolder() != nullptr);
        EXPECT(doom->getPortsStartPath() == (roms / "ports" / "doom").string());
        FileData* game {
            findRelative(doom->getPortsRootFolder(), doom->getPortsStartPath(), "doom.wad")};
        EXPECT(game != nullptr);
        if (game != nullptr) {
            EXPECT(game->getSystemEnvData() == doom->getPortSystemEnvData());
            EXPECT(game->profileGameKey() == "doom.wad");
        }
    }

    SystemData::deleteSystems();
    EXPECT(SystemData::sSystemVector.empty());
    EXPECT(SystemData::sHiddenGameSystems.empty());
    EXPECT(SystemData::getSystemByName("doom") == nullptr);
}

TEST_CASE(mixedSystemStaysDisplayedWithBothRoots)
{
    ScopedState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-ports-mixed"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "doom" / "top.wad", "top");
    writeFile(roms / "ports" / "doom" / "port.wad", "port");
    writeExclusiveSystemsXml(roms, {{"doom", ".wad"}});

    SystemData::loadConfig();

    EXPECT(SystemData::sSystemVector.size() == 2);
    EXPECT(SystemData::getPortsSystem() != nullptr);
    EXPECT(SystemData::sHiddenGameSystems.empty());
    EXPECT(SystemData::allGameSystems().size() == 1);
    SystemData* doom {SystemData::getSystemByName("doom")};
    EXPECT(doom != nullptr);
    if (doom != nullptr) {
        EXPECT(findRelative(doom->getRootFolder(), doom->getStartPath(), "top.wad") != nullptr);
        EXPECT(findRelative(doom->getPortsRootFolder(), doom->getPortsStartPath(), "port.wad") !=
               nullptr);
    }
}

TEST_CASE(emptyAndAllHiddenRootsPlacement)
{
    ScopedState state;
    Settings::getInstance()->setBool("ShowHiddenGames", false);
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-ports-hidden"};
    const fs::path roms {temp.path() / "roms"};

    // empty-sys: neither root has games -> deleted.
    fs::create_directories(roms / "empty-sys");
    // port-hidden: port-only with hidden game -> deleted.
    writeFile(roms / "ports" / "port-hidden" / "secret.wad", "wad");
    writeFile(gamelistFile("port-hidden"),
              "<gameList><game><path>./secret.wad</path><hidden>true</hidden></game></gameList>");
    // top-hidden-port-visible: top-level hidden, port visible -> hidden game system.
    writeFile(roms / "mixed-vis" / "hide.wad", "wad");
    writeFile(roms / "ports" / "mixed-vis" / "show.wad", "wad");
    writeFile(gamelistFile("mixed-vis"),
              "<gameList>"
              "<game><path>./hide.wad</path><hidden>true</hidden></game>"
              "<game><path>./show.wad</path><hidden>false</hidden></game>"
              "</gameList>");

    writeExclusiveSystemsXml(
        roms, {{"empty-sys", ".wad"}, {"port-hidden", ".wad"}, {"mixed-vis", ".wad"}});
    SystemData::loadConfig();

    EXPECT(SystemData::sSystemVector.size() == 1);
    EXPECT(SystemData::sSystemVector.front() == SystemData::getPortsSystem());
    EXPECT(SystemData::getSystemByName("empty-sys") == nullptr);
    EXPECT(SystemData::getSystemByName("port-hidden") == nullptr);
    EXPECT(SystemData::sHiddenGameSystems.size() == 1);
    EXPECT(SystemData::getSystemByName("mixed-vis") != nullptr);

    std::error_code ignored;
    fs::remove(gamelistFile("port-hidden"), ignored);
    fs::remove(gamelistFile("mixed-vis"), ignored);
}

TEST_CASE(portOnlyProfileStatePersistsAndSurvivesMove)
{
    ScopedState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-ports-profile"};
    const fs::path roms {temp.path() / "roms"};
    state.enterProfileMode(temp.path() / "profile", TestEnvironment::appDataDirectory());

    writeFile(roms / "ports" / "doom-mv" / "episode" / "doom.wad", "wad");
    writeExclusiveSystemsXml(roms, {{"doom-mv", ".wad"}});

    SystemData::loadConfig();
    EXPECT(SystemData::sSystemVector.size() == 1);
    EXPECT(SystemData::sSystemVector.front() == SystemData::getPortsSystem());
    EXPECT(SystemData::sHiddenGameSystems.size() == 1);
    SystemData* portSys {SystemData::getSystemByName("doom-mv")};
    EXPECT(portSys != nullptr);
    if (portSys == nullptr)
        return;

    FileData* portGame {findRelative(portSys->getPortsRootFolder(), portSys->getPortsStartPath(),
                                     "episode/doom.wad")};
    EXPECT(portGame != nullptr);
    if (portGame == nullptr)
        return;

    const auto portKey {portGame->profileRecordKey()};
    EXPECT(portKey.has_value());
    if (portKey.has_value()) {
        EXPECT(portKey->system() == "doom-mv");
        EXPECT(portKey->path() == "episode/doom.wad");
    }

    portGame->metadata.set("favorite", "true");
    EXPECT(portGame->metadata.wasChanged());
    SystemData::captureAllPersonalStates();
    EXPECT(!portGame->metadata.wasChanged());
    EXPECT(portSys->personalStore() != nullptr && portSys->personalStore()->hasPendingWrites());
    const ProfileState::FlushResult flush {portSys->flushPersonalState()};
    EXPECT(flush.status != ProfileState::FlushStatus::failure);

    // Move the folder from ports/doom-mv to top-level doom-mv.
    fs::create_directories(roms / "doom-mv");
    fs::rename(roms / "ports" / "doom-mv" / "episode", roms / "doom-mv" / "episode");
    fs::remove(roms / "ports" / "doom-mv");

    SystemData::loadConfig();
    EXPECT(SystemData::sSystemVector.size() == 1);
    EXPECT(SystemData::sHiddenGameSystems.empty());
    SystemData* movedSys {SystemData::getSystemByName("doom-mv")};
    EXPECT(movedSys != nullptr);
    if (movedSys == nullptr)
        return;

    FileData* movedGame {
        findRelative(movedSys->getRootFolder(), movedSys->getStartPath(), "episode/doom.wad")};
    EXPECT(movedGame != nullptr);
    if (movedGame != nullptr) {
        const auto movedKey {movedGame->profileRecordKey()};
        EXPECT(movedKey.has_value());
        EXPECT(movedKey == portKey);
        EXPECT(movedGame->metadata.get("favorite") == "true");
    }
}

namespace
{
    std::string rawGameBlock(const std::string& xml, const std::string& path)
    {
        pugi::xml_document doc;
        if (!doc.load_buffer(xml.data(), xml.size()))
            return "<parse-error>";
        const pugi::xml_node list {doc.child("gameList")};
        for (pugi::xml_node node {list.child("game")}; node; node = node.next_sibling("game")) {
            if (std::string {node.child("path").text().get()} == path) {
                std::ostringstream out;
                node.print(out, "\t");
                return out.str();
            }
        }
        return "<missing>";
    }

    std::string gamelistImageFor(const std::string& xml, const std::string& path)
    {
        pugi::xml_document doc;
        if (!doc.load_buffer(xml.data(), xml.size()))
            return "<parse-error>";
        const pugi::xml_node list {doc.child("gameList")};
        for (pugi::xml_node node {list.child("game")}; node; node = node.next_sibling("game")) {
            if (std::string {node.child("path").text().get()} == path)
                return node.child("image").text().get();
        }
        return "<missing>";
    }
} // namespace

TEST_CASE(profileGameKeyTopPortAndFallback)
{
    ScopedState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-profile-game-key"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "doom-key" / "sub" / "top.game", "top");
    writeFile(roms / "ports" / "doom-key" / "sub" / "port.game", "port");

    SystemData sys {"doom-key", "doom-key", "doom-key", makeEnv(roms / "doom-key", ".game"),
                    "doom-key"};
    FileData* top {findRelative(sys.getRootFolder(), sys.getStartPath(), "sub/top.game")};
    FileData* port {
        findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "sub/port.game")};
    EXPECT(top != nullptr && top->profileGameKey() == "sub/top.game");
    EXPECT(port != nullptr && port->profileGameKey() == "sub/port.game");

    // Non-normalized path: strict profileRecordKey() rejects it while profileGameKey() keeps the
    // prefix-stripping fallback behavior.
    const std::string unnormalized {sys.getStartPath() + "/sub/../x.game"};
    FileData odd {GAME, unnormalized, sys.getSystemEnvData(), &sys};
    EXPECT(!odd.profileRecordKey().has_value());
    EXPECT(odd.profileGameKey() == "sub/../x.game");
}

TEST_CASE(twoRootGamelistRoundTripSameRelativePathNoLoadAndNegatives)
{
    ScopedState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-ports-gamelist"};
    const fs::path roms {temp.path() / "roms"};
    const std::string sysName {"doom-gl"};
    const fs::path glPath {gamelistFile(sysName)};
    std::error_code ignored;
    fs::remove(glPath, ignored);

    // (a) Port-only system reads and writes "./SIGIL.game" through both updateGamelist and
    // writeSharedDocument with zero "../ports/" anywhere.
    writeFile(roms / "ports" / sysName / "SIGIL.game", "sigil");
    writeFile(glPath, "<gameList><game><path>./SIGIL.game</path><desc>Original Port</desc>"
                      "<developer>id Software</developer>"
                      "<image>./media/sigil.png</image></game></gameList>");
    {
        SystemData sys {sysName, sysName, sysName, makeEnv(roms / sysName, ".game"), sysName};
        FileData* portGame {
            findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "SIGIL.game")};
        EXPECT(portGame != nullptr);
        if (portGame != nullptr) {
            EXPECT(portGame->metadata.get("desc") == "Original Port");
            EXPECT(portGame->metadata.get("developer") == "id Software");
            portGame->metadata.set("desc", "Updated Port");

            const std::string shared {
                GamelistFileParser::writeSharedDocument(readFile(glPath), sys, {portGame})};
            EXPECT(shared.find("../ports/") == std::string::npos);
            EXPECT(gamelistPaths(shared) == std::vector<std::string> {"./SIGIL.game"});
            EXPECT(gamelistDescFor(shared, "./SIGIL.game") == "Updated Port");
            EXPECT(gamelistImageFor(shared, "./SIGIL.game") == "./media/sigil.png");
        }
        GamelistFileParser::updateGamelist(&sys);
        const std::string written {readFile(glPath)};
        EXPECT(written.find("../ports/") == std::string::npos);
        EXPECT(gamelistPaths(written) == std::vector<std::string> {"./SIGIL.game"});
        EXPECT(gamelistDescFor(written, "./SIGIL.game") == "Updated Port");
        EXPECT(written.find("<developer>id Software</developer>") != std::string::npos);
    }

    // (b) Dual-root system with distinct files: changing only one entry leaves the other entry's
    // XML block (path, metadata, media path) byte-identical in both updateGamelist and
    // writeSharedDocument, with zero "../ports/" anywhere.
    writeFile(roms / sysName / "top.game", "top");
    const std::string dualXml {"<gameList>\n"
                               "\t<game>\n"
                               "\t\t<path>./top.game</path>\n"
                               "\t\t<desc>Top Keep</desc>\n"
                               "\t\t<image>./media/top.png</image>\n"
                               "\t</game>\n"
                               "\t<game>\n"
                               "\t\t<path>./SIGIL.game</path>\n"
                               "\t\t<desc>Port Keep</desc>\n"
                               "\t\t<developer>John Romero</developer>\n"
                               "\t\t<image>./media/sigil.png</image>\n"
                               "\t</game>\n"
                               "</gameList>\n"};
    writeFile(glPath, dualXml);
    const std::string origTopBlock {rawGameBlock(dualXml, "./top.game")};
    {
        SystemData sys {sysName, sysName, sysName, makeEnv(roms / sysName, ".game"), sysName};
        FileData* topGame {findRelative(sys.getRootFolder(), sys.getStartPath(), "top.game")};
        FileData* portGame {
            findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "SIGIL.game")};
        EXPECT(topGame != nullptr);
        EXPECT(portGame != nullptr);
        if (topGame != nullptr && portGame != nullptr) {
            EXPECT(topGame->metadata.get("desc") == "Top Keep");
            EXPECT(portGame->metadata.get("desc") == "Port Keep");
            portGame->metadata.set("desc", "Port Changed");

            const std::string shared {
                GamelistFileParser::writeSharedDocument(dualXml, sys, {portGame})};
            EXPECT(shared.find("../ports/") == std::string::npos);
            EXPECT(rawGameBlock(shared, "./top.game") == origTopBlock);
            EXPECT(gamelistDescFor(shared, "./SIGIL.game") == "Port Changed");
            EXPECT(gamelistImageFor(shared, "./SIGIL.game") == "./media/sigil.png");
        }
        GamelistFileParser::updateGamelist(&sys);
        const std::string updated {readFile(glPath)};
        EXPECT(updated.find("../ports/") == std::string::npos);
        EXPECT(rawGameBlock(updated, "./top.game") == origTopBlock);
        EXPECT(gamelistDescFor(updated, "./SIGIL.game") == "Port Changed");
        EXPECT(updated.find("<developer>John Romero</developer>") != std::string::npos);
    }

    // (c) Out-of-root, "..", "../ports/<sys>/...", empty and malformed paths are rejected on both
    // roots with nothing inserted into either tree.
    writeFile(glPath, "<gameList>"
                      "<game><path>/etc/passwd</path><desc>Escape Abs</desc></game>"
                      "<game><path>../other/evil.game</path><desc>Escape Rel</desc></game>"
                      "<game><path>../ports/" +
                          sysName +
                          "/SIGIL.game</path><desc>Forbidden Port Prefix</desc></game>"
                          "<game><path>./sub/../evil.game</path><desc>DotDot</desc></game>"
                          "<game><path></path><desc>Empty</desc></game>"
                          "</gameList>");
    {
        SystemData sys {sysName, sysName, sysName, makeEnv(roms / sysName, ".game"), sysName};
        EXPECT(sys.getRootFolder()->getChildrenRecursive().size() == 1);
        EXPECT(sys.getPortsRootFolder()->getChildrenRecursive().size() == 1);
        FileData* portGame {
            findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "SIGIL.game")};
        EXPECT(portGame != nullptr && portGame->metadata.get("desc").empty());
    }

    // (d) Same relative path present in both roots: top-level wins "./same.game" on read and
    // write; shadowed port-root record is recorded in getShadowedPortPaths(), receives no gamelist
    // metadata, and editing BOTH records leaves exactly one "./same.game" entry carrying only the
    // top-level record's values (never clobbers top-level and never emits "../ports/").
    writeFile(roms / sysName / "same.game", "top-same");
    writeFile(roms / "ports" / sysName / "same.game", "port-same");
    writeFile(glPath, "<gameList><game><path>./same.game</path><desc>Top Same</desc>"
                      "</game></gameList>");
    {
        SystemData sys {sysName, sysName, sysName, makeEnv(roms / sysName, ".game"), sysName};
        FileData* topSame {findRelative(sys.getRootFolder(), sys.getStartPath(), "same.game")};
        FileData* portSame {
            findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "same.game")};
        EXPECT(topSame != nullptr && topSame->metadata.get("desc") == "Top Same");
        EXPECT(portSame != nullptr && portSame->metadata.get("desc").empty());
        EXPECT(sys.getShadowedPortPaths() == std::vector<std::string> {"same.game"});
        if (topSame != nullptr && portSame != nullptr) {
            topSame->metadata.set("desc", "Top Edited");
            portSame->metadata.set("desc", "Shadowed Port Edit");
            const std::string shared {GamelistFileParser::writeSharedDocument(readFile(glPath), sys,
                                                                              {topSame, portSame})};
            EXPECT(shared.find("../ports/") == std::string::npos);
            EXPECT(gamelistPaths(shared) == std::vector<std::string> {"./same.game"});
            EXPECT(gamelistDescFor(shared, "./same.game") == "Top Edited");
            const std::string sharedReversed {GamelistFileParser::writeSharedDocument(
                readFile(glPath), sys, {portSame, topSame})};
            EXPECT(sharedReversed.find("../ports/") == std::string::npos);
            EXPECT(gamelistPaths(sharedReversed) == std::vector<std::string> {"./same.game"});
            EXPECT(gamelistDescFor(sharedReversed, "./same.game") == "Top Edited");
        }
        GamelistFileParser::updateGamelist(&sys);
        const std::string written {readFile(glPath)};
        EXPECT(written.find("../ports/") == std::string::npos);
        EXPECT(gamelistPaths(written) == std::vector<std::string> {"./same.game"});
        EXPECT(gamelistDescFor(written, "./same.game") == "Top Edited");
    }

    // (e) Orphaned noload.txt folders are pruned across BOTH top-level and port roots (both when
    // gamelist.xml is absent and when it is present), while non-orphaned folders are kept.
    writeFile(roms / sysName / "skip-top" / "noload.txt", "");
    writeFile(roms / "ports" / sysName / "skip-port" / "noload.txt", "");
    writeFile(roms / sysName / "keep-top" / "kept.game", "k");
    writeFile(roms / "ports" / sysName / "keep-port" / "kept.game", "k");
    fs::remove(glPath, ignored);
    {
        SystemData sys {sysName, sysName, sysName, makeEnv(roms / sysName, ".game"), sysName};
        EXPECT(findRelative(sys.getRootFolder(), sys.getStartPath(), "skip-top") == nullptr);
        EXPECT(findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "skip-port") ==
               nullptr);
        EXPECT(findRelative(sys.getRootFolder(), sys.getStartPath(), "keep-top") != nullptr);
        EXPECT(findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "keep-port") !=
               nullptr);
    }
    writeFile(glPath, "<gameList><game><path>./top.game</path><desc>Top Keep</desc></game>"
                      "</gameList>");
    {
        SystemData sys {sysName, sysName, sysName, makeEnv(roms / sysName, ".game"), sysName};
        EXPECT(findRelative(sys.getRootFolder(), sys.getStartPath(), "skip-top") == nullptr);
        EXPECT(findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "skip-port") ==
               nullptr);
        EXPECT(findRelative(sys.getRootFolder(), sys.getStartPath(), "keep-top") != nullptr);
        EXPECT(findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "keep-port") !=
               nullptr);
    }

    // (f) Under ParseGamelistOnly=true, a port-only file on disk binds to mPortsRootFolder rather
    // than creating a phantom entry in mRootFolder.
    {
        const bool prevParseOnly {Settings::getInstance()->getBool("ParseGamelistOnly")};
        Settings::getInstance()->setBool("ParseGamelistOnly", true);
        fs::remove_all(roms / sysName, ignored);
        fs::remove_all(roms / "ports" / sysName, ignored);
        writeFile(roms / "ports" / sysName / "only-port.game", "p");
        writeFile(glPath, "<gameList><game><path>./only-port.game</path><desc>Only Port</desc>"
                          "</game></gameList>");
        SystemData sys {sysName, sysName, sysName, makeEnv(roms / sysName, ".game"), sysName};
        EXPECT(findRelative(sys.getRootFolder(), sys.getStartPath(), "only-port.game") == nullptr);
        FileData* onlyPort {
            findRelative(sys.getPortsRootFolder(), sys.getPortsStartPath(), "only-port.game")};
        EXPECT(onlyPort != nullptr && onlyPort->metadata.get("desc") == "Only Port");
        EXPECT(sys.getShadowedPortPaths().empty());
        Settings::getInstance()->setBool("ParseGamelistOnly", prevParseOnly);
    }

    fs::remove(glPath, ignored);
}
