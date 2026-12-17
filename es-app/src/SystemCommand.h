//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SystemCommand.h
//
//  One launch command entry from es_systems.xml. A naked entry keeps the opaque command text
//  launched through the shell as before. An integrated entry carries the configurator invocation
//  prefix and the system identifier; ES-DE never interprets the prefix, it only appends the
//  configurator protocol subcommand and its arguments.
//

#ifndef ES_APP_SYSTEM_COMMAND_H
#define ES_APP_SYSTEM_COMMAND_H

#include <string>
#include <vector>

struct LaunchCommand {
    std::string command {};
    std::string label {};
    bool integrated {false};
    std::string system {};
};

namespace SystemCommands
{
    // Finds an integrated command entry for `system`. A non-empty `preferredLabel` selects the
    // matching label when present; otherwise the first integrated entry for the system is
    // returned. Returns nullptr when the system has no integrated command entry.
    const LaunchCommand* findIntegratedCommand(const std::vector<LaunchCommand>& commands,
                                               const std::string& system,
                                               const std::string& preferredLabel = {});
} // namespace SystemCommands

#endif // ES_APP_SYSTEM_COMMAND_H
