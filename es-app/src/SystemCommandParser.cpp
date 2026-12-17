//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SystemCommandParser.cpp
//

#include "SystemCommandParser.h"

#include "Log.h"
#include "utils/StringUtil.h"

#include <utility>

namespace SystemCommands
{
    const LaunchCommand* findIntegratedCommand(const std::vector<LaunchCommand>& commands,
                                               const std::string& system,
                                               const std::string& preferredLabel)
    {
        const auto matchesSystem = [&system](const LaunchCommand& command) {
            return command.integrated && (command.system.empty() || command.system == system);
        };
        if (!preferredLabel.empty()) {
            for (const LaunchCommand& command : commands) {
                if (matchesSystem(command) && command.label == preferredLabel)
                    return &command;
            }
        }
        for (const LaunchCommand& command : commands) {
            if (matchesSystem(command))
                return &command;
        }
        return nullptr;
    }

    std::vector<LaunchCommand> parseLaunchCommands(const pugi::xml_node& system,
                                                   const std::string& systemName)
    {
        std::vector<LaunchCommand> commands;

        for (pugi::xml_node entry {system.child("command")}; entry;
             entry = entry.next_sibling("command")) {
            if (!entry.attribute("label")) {
                if (commands.size() == 1) {
                    // The first command tag had a label but the second one doesn't.
                    LOG(LogError)
                        << "Missing mandatory label attribute for alternative emulator "
                           "entry, only the first command tag will be processed for system \""
                        << systemName << "\"";
                    break;
                }
                else if (commands.size() > 1) {
                    // At least two command tags had a label but this one doesn't.
                    LOG(LogError)
                        << "Missing mandatory label attribute for alternative emulator "
                           "entry, no additional command tags will be processed for system \""
                        << systemName << "\"";
                    break;
                }
            }
            else if (!commands.empty() && commands.back().label == "") {
                // There are more than one command tags and the first tag did not have a label.
                LOG(LogError) << "Missing mandatory label attribute for alternative emulator "
                                 "entry, only the first command tag will be processed for system \""
                              << systemName << "\"";
                break;
            }

            const std::string label {entry.attribute("label").as_string()};

            // Skip any duplicate entries (i.e. those with identical labels).
            bool duplicateLabel {false};
            for (const LaunchCommand& command : commands) {
                if (command.label == label) {
                    LOG(LogError) << "Duplicate command label \"" << label
                                  << "\" defined for system \"" << systemName
                                  << "\", ignoring entry";
                    duplicateLabel = true;
                    break;
                }
            }
            if (duplicateLabel)
                continue;

            LaunchCommand command;
            command.command = entry.text().get();
            command.label = label;
            const pugi::xml_attribute typeAttribute {entry.attribute("type")};
            const std::string type {typeAttribute.as_string()};
            if (typeAttribute && !type.empty() && type != "integrated") {
                LOG(LogWarning) << "Unrecognized command type \"" << type << "\" for label \""
                                << label << "\" in system \"" << systemName
                                << "\", treating it as a regular command";
            }
            command.integrated = type == "integrated";
            if (command.integrated) {
                if (Utils::String::trim(command.command).empty()) {
                    LOG(LogError) << "Empty integrated command for label \"" << label
                                  << "\" in system \"" << systemName << "\", ignoring entry";
                    continue;
                }
                command.system = entry.attribute("system").as_string();
                if (!command.system.empty() && command.system != systemName) {
                    LOG(LogError) << "Integrated command \"" << label << "\" for system \""
                                  << systemName << "\" names mismatched system \"" << command.system
                                  << "\", ignoring entry";
                    continue;
                }
            }
            commands.push_back(std::move(command));
        }

        return commands;
    }
} // namespace SystemCommands
