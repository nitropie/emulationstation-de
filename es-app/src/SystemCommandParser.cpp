//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SystemCommandParser.cpp
//

#include "SystemCommandParser.h"

#include "Log.h"

#include <utility>

namespace SystemCommands
{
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
                LOG(LogError)
                    << "Missing mandatory label attribute for alternative emulator "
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
            const std::string type {entry.attribute("type").as_string()};
            command.integrated = type == "integrated";
            if (command.integrated)
                command.system = entry.attribute("system").as_string();
            commands.push_back(std::move(command));
        }

        return commands;
    }
} // namespace SystemCommands
