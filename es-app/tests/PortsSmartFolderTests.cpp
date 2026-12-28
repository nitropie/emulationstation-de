//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  PortsSmartFolderTests.cpp
//
//  Tests for the virtual Ports smart folder (flat projection), carousel invariants, ports-only
//  device loading (0 top-level systems), CollectionSystemsManager auto-collections across hidden
//  port-only systems, refresh propagation, and the FileData::setPlayMetadata gamelist-view guard.
//

#include "TestEnvironment.h"
#include "TestHarness.h"

#include "CollectionSystemsManager.h"
#include "FileData.h"
#include "Settings.h"
#include "SystemData.h"
#include "profiles/PortsSmartFolder.h"
#include "views/ViewController.h"

#include "ProfileDatabaseTestSupport.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    void writeFile(const fs::path& path, const std::string& contents)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file {path, std::ios::binary | std::ios::trunc};
        file << contents;
    }

    struct ScopedPortsState {
        fs::path customSystemsFile {TestEnvironment::appDataDirectory() / "custom_systems" /
                                    "es_systems.xml"};
        std::string savedSaveMode;
        std::string savedAutoCollections;
        std::string savedCustomCollections;
        bool savedGroupPortsByEngine;
        bool savedParseGamelistOnly;
        bool savedIgnoreGamelist;
        bool savedShowHiddenGames;
        bool savedShowHiddenFiles;
        bool savedSplash;

        ScopedPortsState()
            : savedSaveMode {Settings::getInstance()->getString("SaveGamelistsMode")}
            , savedAutoCollections {Settings::getInstance()->getString("CollectionSystemsAuto")}
            , savedCustomCollections {Settings::getInstance()->getString("CollectionSystemsCustom")}
            , savedGroupPortsByEngine {Settings::getInstance()->getBool("GroupPortsByEngine")}
            , savedParseGamelistOnly {Settings::getInstance()->getBool("ParseGamelistOnly")}
            , savedIgnoreGamelist {Settings::getInstance()->getBool("IgnoreGamelist")}
            , savedShowHiddenGames {Settings::getInstance()->getBool("ShowHiddenGames")}
            , savedShowHiddenFiles {Settings::getInstance()->getBool("ShowHiddenFiles")}
            , savedSplash {Settings::getInstance()->getBool("SplashScreen")}
        {
            Settings::getInstance()->setString("SaveGamelistsMode", "never");
            Settings::getInstance()->setString("CollectionSystemsAuto", "");
            Settings::getInstance()->setString("CollectionSystemsCustom", "");
            Settings::getInstance()->setBool("GroupPortsByEngine", false);
            Settings::getInstance()->setBool("ParseGamelistOnly", false);
            Settings::getInstance()->setBool("IgnoreGamelist", true);
            Settings::getInstance()->setBool("ShowHiddenGames", true);
            Settings::getInstance()->setBool("ShowHiddenFiles", true);
            Settings::getInstance()->setBool("SplashScreen", false);
        }

        ~ScopedPortsState()
        {
            ViewController* viewController {ViewController::getInstance()};
            CollectionSystemsManager* csm {CollectionSystemsManager::getInstance()};
            for (SystemData* system : SystemData::sSystemVector)
                viewController->removeGamelistView(system);
            for (SystemData* system : SystemData::sHiddenGameSystems)
                viewController->removeGamelistView(system);
            for (const auto& entry : csm->getAutoCollectionSystems())
                viewController->removeGamelistView(entry.second.system);
            for (const auto& entry : csm->getCustomCollectionSystems())
                viewController->removeGamelistView(entry.second.system);
            csm->deinit(false);
            SystemData::deleteSystems();
            std::error_code ignored;
            fs::remove(customSystemsFile, ignored);
            Settings::getInstance()->setString("SaveGamelistsMode", savedSaveMode);
            Settings::getInstance()->setString("CollectionSystemsAuto", savedAutoCollections);
            Settings::getInstance()->setString("CollectionSystemsCustom", savedCustomCollections);
            Settings::getInstance()->setBool("GroupPortsByEngine", savedGroupPortsByEngine);
            Settings::getInstance()->setBool("ParseGamelistOnly", savedParseGamelistOnly);
            Settings::getInstance()->setBool("IgnoreGamelist", savedIgnoreGamelist);
            Settings::getInstance()->setBool("ShowHiddenGames", savedShowHiddenGames);
            Settings::getInstance()->setBool("ShowHiddenFiles", savedShowHiddenFiles);
            Settings::getInstance()->setBool("SplashScreen", savedSplash);
        }
    };

    void writeExclusiveSystemsXml(
        const fs::path& romsRoot,
        const std::vector<std::tuple<std::string, std::string, std::string>>& systems)
    {
        std::ostringstream xml;
        xml << "<systemList>\n";
        for (const auto& [name, fullName, ext] : systems) {
            xml << "  <system>\n"
                << "    <name>" << name << "</name>\n"
                << "    <fullname>" << fullName << "</fullname>\n"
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

    std::vector<std::string> systemNames(const std::vector<SystemData*>& systems)
    {
        std::vector<std::string> names;
        for (SystemData* sys : systems)
            names.emplace_back(sys->getName());
        return names;
    }

    std::vector<std::string> gameNames(FileData* root)
    {
        std::vector<std::string> names;
        if (root == nullptr)
            return names;
        for (FileData* entry : root->getChildren())
            names.emplace_back(entry->getName());
        std::sort(names.begin(), names.end());
        return names;
    }
} // namespace

TEST_CASE(noPortsDirectoryProducesNoPortsSystem)
{
    ScopedPortsState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-no-ports"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "snes" / "game.sfc", "rom");
    writeExclusiveSystemsXml(roms, {{"snes", "SNES", ".sfc"}});

    SystemData::loadConfig();

    EXPECT(SystemData::getPortsSystem() == nullptr);
    EXPECT(systemNames(SystemData::sSystemVector) == std::vector<std::string> {"snes"});
    EXPECT(SystemData::sHiddenGameSystems.empty());
    EXPECT(!SystemData::isHiddenGameSystem(nullptr));
    EXPECT(!SystemData::isHiddenGameSystem(SystemData::getSystemByName("snes")));
}

TEST_CASE(flatPortsProjectionPreservesSourceSystemAndCarouselInvariants)
{
    ScopedPortsState state;
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-flat-ports"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "doom" / "doom-top.wad", "top");
    writeFile(roms / "ports" / "doom" / "sigil.wad", "port");
    writeFile(roms / "ports" / "quake" / "q1.pak", "q1");
    writeExclusiveSystemsXml(
        roms, {{"doom", "Doom", ".wad"}, {"quake", "Quake", ".pak"}, {"ports", "Ports", ".sh"}});

    SystemData::loadConfig();

    SystemData* doom {SystemData::getSystemByName("doom")};
    SystemData* quake {SystemData::getSystemByName("quake")};
    SystemData* ports {SystemData::getPortsSystem()};
    EXPECT(doom != nullptr);
    EXPECT(quake != nullptr);
    EXPECT(ports != nullptr);

    // Carousel invariant: displayed sSystemVector has "doom" and "ports" ONLY, never "quake".
    const std::vector<std::string> displayed {systemNames(SystemData::sSystemVector)};
    EXPECT(std::find(displayed.cbegin(), displayed.cend(), "doom") != displayed.cend());
    EXPECT(std::find(displayed.cbegin(), displayed.cend(), "ports") != displayed.cend());
    EXPECT(std::find(displayed.cbegin(), displayed.cend(), "quake") == displayed.cend());
    EXPECT(SystemData::isHiddenGameSystem(quake));
    EXPECT(!SystemData::isHiddenGameSystem(doom));

    if (ports != nullptr) {
        EXPECT(ports->getName() == "ports");
        EXPECT(ports->getFullName() == "Ports");
        EXPECT(ports->getThemeFolder() == "ports");
        EXPECT(ports->isCollection());
        EXPECT(gameNames(ports->getRootFolder()) == (std::vector<std::string> {"q1", "sigil"}));
        // Assert raw child order (not re-sorted): "q1" precedes "sigil" even though doom is
        // scanned before quake.
        std::vector<std::string> rawOrder;
        for (FileData* entry : ports->getRootFolder()->getChildren())
            rawOrder.emplace_back(entry->getName());
        EXPECT(rawOrder == (std::vector<std::string> {"q1", "sigil"}));

        // Verify source SystemData* and ProfileRecordKey stay bound to the real engine systems.
        for (FileData* entry : ports->getRootFolder()->getChildren()) {
            EXPECT(entry->getType() == GAME);
            FileData* source {entry->getSourceFileData()};
            EXPECT(source != nullptr);
            EXPECT(entry->getSystem() == ports);
            if (entry->getName() == "sigil") {
                EXPECT(source->getSystem() == doom);
                const auto key {entry->profileRecordKey()};
                EXPECT(key.has_value() && key->system() == "doom" && key->path() == "sigil.wad");
            }
            else if (entry->getName() == "q1") {
                EXPECT(source->getSystem() == quake);
                const auto key {entry->profileRecordKey()};
                EXPECT(key.has_value() && key->system() == "quake" && key->path() == "q1.pak");
            }
        }
    }

    // collectPortEntries skips collections and systems named "ports".
    const std::vector<PortsSmartFolder::PortEntry> collected {
        PortsSmartFolder::collectPortEntries(SystemData::sSystemVector)};
    EXPECT(collected.size() == 1);
    if (collected.size() == 1)
        EXPECT(collected.front().engineSystem == doom);

    // findGameByRelativePath locates entries in both top-level and port roots.
    EXPECT(PortsSmartFolder::findGameByRelativePath(doom, "doom-top.wad") != nullptr);
    EXPECT(PortsSmartFolder::findGameByRelativePath(doom, "sigil.wad") != nullptr);
    EXPECT(PortsSmartFolder::findGameByRelativePath(quake, "q1.pak") != nullptr);
    EXPECT(PortsSmartFolder::findGameByRelativePath(doom, "missing.wad") == nullptr);
}

TEST_CASE(portsOnlyFixtureLoadsCleanlyWithAutoCollectionsAndSetPlayMetadataGuard)
{
    ScopedPortsState state;
    Settings::getInstance()->setString("CollectionSystemsAuto", "all,favorites,recent");
    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-ports-only-fixture"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "ports" / "doom" / "sigil.wad", "sigil");
    writeExclusiveSystemsXml(roms, {{"doom", "Doom", ".wad"}});

    SystemData::loadConfig();

    SystemData* doom {SystemData::getSystemByName("doom")};
    SystemData* ports {SystemData::getPortsSystem()};
    EXPECT(doom != nullptr);
    EXPECT(ports != nullptr);
    EXPECT(!SystemData::sSystemVector.empty());
    EXPECT(SystemData::sSystemVector.front() == ports);
    EXPECT(SystemData::sHiddenGameSystems == std::vector<SystemData*> {doom});

    // Collections stay populated and updateSystemsList() preserves Ports in sSystemVector.
    CollectionSystemsManager* csm {CollectionSystemsManager::getInstance()};
    const auto& autos {csm->getAutoCollectionSystems()};
    auto allIt {autos.find("all")};
    EXPECT(allIt != autos.cend());
    if (allIt != autos.cend()) {
        EXPECT(allIt->second.isEnabled);
        EXPECT(gameNames(allIt->second.system->getRootFolder()) ==
               std::vector<std::string> {"sigil"});
    }

    // Mark the hidden port game as favorite and played, refresh collections, and verify
    // setPlayMetadata does not construct an off-screen GamelistView for the hidden system.
    FileData* sigil {PortsSmartFolder::findGameByRelativePath(doom, "sigil.wad")};
    EXPECT(sigil != nullptr);
    if (sigil != nullptr && ports != nullptr) {
        sigil->metadata.set("favorite", "true");
        sigil->metadata.set("desc", "Updated Desc");
        sigil->setPlayMetadata(true);
        EXPECT(!ViewController::getInstance()->hasGamelistView(doom));
        auto recentIt {autos.find("recent")};
        EXPECT(recentIt != autos.cend());
        if (recentIt != autos.cend())
            EXPECT(!ViewController::getInstance()->hasGamelistView(recentIt->second.system));
        EXPECT(sigil->metadata.get("lastplayed") != "0");

        // Projected Ports entry refreshed its metadata from the source game.
        bool foundInPorts {false};
        for (FileData* entry : ports->getRootFolder()->getChildren()) {
            if (entry->getSourceFileData() == sigil) {
                foundInPorts = true;
                EXPECT(entry->metadata.get("desc") == "Updated Desc");
                EXPECT(entry->metadata.get("favorite") == "true");
            }
        }
        EXPECT(foundInPorts);

        auto favIt {autos.find("favorites")};
        EXPECT(favIt != autos.cend() && gameNames(favIt->second.system->getRootFolder()) ==
                                            std::vector<std::string> {"sigil"});
    }

    // Removing the port entries and calling refreshPortsSystem() removes and deletes Ports.
    if (doom != nullptr && doom->getPortsRootFolder() != nullptr) {
        const std::vector<FileData*> children {doom->getPortsRootFolder()->getChildren()};
        for (FileData* child : children) {
            doom->getPortsRootFolder()->removeChild(child);
            delete child;
        }
    }
    SystemData::refreshPortsSystem();
    EXPECT(SystemData::getPortsSystem() == nullptr);
    const std::vector<std::string> afterClear {systemNames(SystemData::sSystemVector)};
    EXPECT(std::find(afterClear.cbegin(), afterClear.cend(), "ports") == afterClear.cend());
}

TEST_CASE(groupedPortsProjectionUsesEngineFullNameAndTogglesWithoutRestart)
{
    ScopedPortsState state;
    // Default must be false.
    EXPECT(!Settings::getInstance()->getDefaultBool("GroupPortsByEngine"));

    ProfileDatabaseTestSupport::TempDirectory temp {"es-de-grouped-ports"};
    const fs::path roms {temp.path() / "roms"};
    writeFile(roms / "snes" / "smw.sfc", "rom");
    writeFile(roms / "doom" / "top.wad", "top");
    writeFile(roms / "ports" / "doom" / "sigil.wad", "sigil");
    writeFile(roms / "ports" / "quake" / "q1.pak", "q1");
    writeExclusiveSystemsXml(
        roms,
        {{"snes", "Super Nintendo", ".sfc"}, {"doom", "Doom", ".wad"}, {"quake", "Quake", ".pak"}});

    SystemData::loadConfig();
    SystemData* doom {SystemData::getSystemByName("doom")};
    SystemData* quake {SystemData::getSystemByName("quake")};
    SystemData* ports {SystemData::getPortsSystem()};
    EXPECT(doom != nullptr && quake != nullptr && ports != nullptr);
    if (ports == nullptr)
        return;

    // Flat default: raw order {"q1", "sigil"}.
    std::vector<std::string> flatRaw;
    for (FileData* entry : ports->getRootFolder()->getChildren()) {
        EXPECT(entry->getType() == GAME);
        flatRaw.emplace_back(entry->getName());
    }
    EXPECT(flatRaw == (std::vector<std::string> {"q1", "sigil"}));

    // Toggle GroupPortsByEngine=true and rebuild without restarting.
    Settings::getInstance()->setBool("GroupPortsByEngine", true);
    SystemData::refreshPortsSystem();
    EXPECT(SystemData::getPortsSystem() == ports);

    std::vector<std::string> folderNames;
    for (FileData* child : ports->getRootFolder()->getChildren()) {
        EXPECT(child->getType() == FOLDER);
        folderNames.emplace_back(child->getName());
        if (child->getName() == "Doom") {
            EXPECT(child->getChildren().size() == 1);
            FileData* game {child->getChildren().front()};
            EXPECT(game->getName() == "sigil");
            EXPECT(game->getSourceFileData()->getSystem() == doom);
            const auto key {game->profileRecordKey()};
            EXPECT(key.has_value() && key->system() == "doom" && key->path() == "sigil.wad");
        }
        else if (child->getName() == "Quake") {
            EXPECT(child->getChildren().size() == 1);
            FileData* game {child->getChildren().front()};
            EXPECT(game->getName() == "q1");
            EXPECT(game->getSourceFileData()->getSystem() == quake);
            const auto key {game->profileRecordKey()};
            EXPECT(key.has_value() && key->system() == "quake" && key->path() == "q1.pak");
        }
    }
    // Only non-empty engine systems appear (no "Super Nintendo" folder).
    EXPECT(folderNames == (std::vector<std::string> {"Doom", "Quake"}));

    // Refresh metadata on a grouped source game propagates into the grouped projection.
    FileData* sigil {PortsSmartFolder::findGameByRelativePath(doom, "sigil.wad")};
    EXPECT(sigil != nullptr);
    if (sigil != nullptr) {
        sigil->metadata.set("desc", "Grouped Desc");
        CollectionSystemsManager::getInstance()->refreshCollectionSystems(sigil);
        bool sawGroupedUpdate {false};
        for (FileData* entry : ports->getRootFolder()->getFilesRecursive(GAME)) {
            if (entry->getSourceFileData() == sigil) {
                sawGroupedUpdate = (entry->metadata.get("desc") == "Grouped Desc");
                break;
            }
        }
        EXPECT(sawGroupedUpdate);
    }

    // Toggle back to flat and rebuild without restarting.
    Settings::getInstance()->setBool("GroupPortsByEngine", false);
    SystemData::refreshPortsSystem();
    std::vector<std::string> backToFlat;
    for (FileData* entry : ports->getRootFolder()->getChildren()) {
        EXPECT(entry->getType() == GAME);
        backToFlat.emplace_back(entry->getName());
    }
    EXPECT(backToFlat == (std::vector<std::string> {"q1", "sigil"}));
}
