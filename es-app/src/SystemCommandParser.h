//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SystemCommandParser.h
//
//  Parses the <command> children of one es_systems.xml system entry. The parsing rules for
//  labels are the existing ones; type="integrated" additionally records the configurator prefix
//  and its system attribute without inspecting the command text.
//

#ifndef ES_APP_SYSTEM_COMMAND_PARSER_H
#define ES_APP_SYSTEM_COMMAND_PARSER_H

#include "SystemCommand.h"

#include <pugixml.hpp>

#include <string>
#include <vector>

namespace SystemCommands
{
    std::vector<LaunchCommand> parseLaunchCommands(const pugi::xml_node& system,
                                                    const std::string& systemName);
} // namespace SystemCommands

#endif // ES_APP_SYSTEM_COMMAND_PARSER_H
