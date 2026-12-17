//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SystemCommandParserTests.cpp
//
//  Test cases for es_systems.xml command parsing: integrated entries keep their invocation
//  prefix verbatim and record the system attribute, while naked entries keep today's behavior.
//

#include "TestHarness.h"

#include "SystemCommandParser.h"

#include <pugixml.hpp>

#include <string>
#include <vector>

TEST_CASE(esSystemsLaunchCommandsRecogniseIntegratedAndPreserveNakedCommands)
{
    pugi::xml_document document;
    const char* xml =
        R"(<?xml version="1.0"?>
           <systemList>
             <system>
               <name>snes</name>
               <command>%EMULATOR% %ROM%</command>
             </system>
             <system>
               <name>nes</name>
               <command label="RetroArch" type="integrated" system="nes">/opt/configurator/bin/configurator --emulator retroarch --manifest "/opt/configurator/a b.json"</command>
               <command label="Legacy">%EMULATOR% %ROM%</command>
             </system>
           </systemList>)";
    EXPECT(document.load_string(xml));

    const pugi::xml_node snes {document.child("systemList").child("system")};
    const std::vector<LaunchCommand> naked {SystemCommands::parseLaunchCommands(snes, "snes")};
    EXPECT(naked.size() == 1);
    if (naked.size() == 1) {
        EXPECT(naked[0].command == "%EMULATOR% %ROM%");
        EXPECT(naked[0].label.empty());
        EXPECT(!naked[0].integrated);
        EXPECT(naked[0].system.empty());
    }

    const pugi::xml_node nes {snes.next_sibling("system")};
    const std::vector<LaunchCommand> mixed {SystemCommands::parseLaunchCommands(nes, "nes")};
    EXPECT(mixed.size() == 2);
    if (mixed.size() == 2) {
        EXPECT(mixed[0].label == "RetroArch");
        EXPECT(mixed[0].integrated);
        EXPECT(mixed[0].system == "nes");
        EXPECT(mixed[0].command ==
               "/opt/configurator/bin/configurator --emulator retroarch --manifest "
               "\"/opt/configurator/a b.json\"");

        EXPECT(mixed[1].label == "Legacy");
        EXPECT(!mixed[1].integrated);
        EXPECT(mixed[1].system.empty());
        EXPECT(mixed[1].command == "%EMULATOR% %ROM%");
    }
}

TEST_CASE(esSystemsLaunchCommandsKeepLabelRulesAndNakedShape)
{
    pugi::xml_document document;
    const char* xml =
        R"(<systemList>
             <system>
               <name>sms</name>
               <command>%EMULATOR% %ROM%</command>
               <command label="Ignored">other %ROM%</command>
             </system>
             <system>
               <name>md</name>
               <command label="RetroArch">first %ROM%</command>
               <command label="RetroArch">duplicate %ROM%</command>
             </system>
           </systemList>)";
    EXPECT(document.load_string(xml));
    const pugi::xml_node sms {document.child("systemList").child("system")};
    const std::vector<LaunchCommand> first {SystemCommands::parseLaunchCommands(sms, "sms")};
    EXPECT(first.size() == 1);
    if (first.size() == 1) {
        EXPECT(first[0].label.empty());
        EXPECT(!first[0].integrated);
        EXPECT(first[0].command == "%EMULATOR% %ROM%");
    }

    const pugi::xml_node md {sms.next_sibling("system")};
    const std::vector<LaunchCommand> deduplicated {SystemCommands::parseLaunchCommands(md, "md")};
    EXPECT(deduplicated.size() == 1);
    if (deduplicated.size() == 1) {
        EXPECT(deduplicated[0].label == "RetroArch");
        EXPECT(!deduplicated[0].integrated);
        EXPECT(deduplicated[0].command == "first %ROM%");
    }
}

TEST_CASE(esSystemsLaunchCommandsRejectMalformedIntegratedEntries)
{
    pugi::xml_document document;
    const char* xml =
        R"(<systemList>
             <system>
               <name>nes</name>
               <command label="Empty" type="integrated" system="nes">   </command>
               <command label="WrongSystem" type="integrated" system="snes">/bin/cfg</command>
               <command label="OddType" type="something">odd %ROM%</command>
               <command label="Valid" type="integrated">/bin/cfg-1</command>
               <command label="Valid" type="integrated">/bin/cfg-duplicate</command>
             </system>
           </systemList>)";
    EXPECT(document.load_string(xml));
    const pugi::xml_node nes {document.child("systemList").child("system")};
    const std::vector<LaunchCommand> commands {SystemCommands::parseLaunchCommands(nes, "nes")};
    EXPECT(commands.size() == 2);
    if (commands.size() == 2) {
        EXPECT(commands[0].label == "OddType");
        EXPECT(!commands[0].integrated);
        EXPECT(commands[0].system.empty());
        EXPECT(commands[0].command == "odd %ROM%");
        EXPECT(commands[1].label == "Valid");
        EXPECT(commands[1].integrated);
        EXPECT(commands[1].system.empty());
        EXPECT(commands[1].command == "/bin/cfg-1");
    }
}

TEST_CASE(esSystemsLaunchCommandsStopAfterMalformedLabelRules)
{
    pugi::xml_document document;
    const char* xml =
        R"(<systemList>
             <system>
               <name>first-labeled</name>
               <command label="RetroArch">first %ROM%</command>
               <command>missing-label %ROM%</command>
               <command label="Later">later %ROM%</command>
             </system>
             <system>
               <name>first-unlabeled</name>
               <command>bare %ROM%</command>
               <command label="Later">later %ROM%</command>
             </system>
           </systemList>)";
    EXPECT(document.load_string(xml));
    const pugi::xml_node first {document.child("systemList").child("system")};
    const std::vector<LaunchCommand> labeled {
        SystemCommands::parseLaunchCommands(first, "first-labeled")};
    EXPECT(labeled.size() == 1);
    if (labeled.size() == 1) {
        EXPECT(labeled[0].label == "RetroArch");
        EXPECT(labeled[0].command == "first %ROM%");
    }
    const pugi::xml_node second {first.next_sibling("system")};
    const std::vector<LaunchCommand> unlabeled {
        SystemCommands::parseLaunchCommands(second, "first-unlabeled")};
    EXPECT(unlabeled.size() == 1);
    if (unlabeled.size() == 1) {
        EXPECT(unlabeled[0].label.empty());
        EXPECT(unlabeled[0].command == "bare %ROM%");
    }
}
