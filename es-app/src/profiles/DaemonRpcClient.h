//  SPDX-License-Identifier: MIT

#ifndef ES_APP_PROFILES_DAEMON_RPC_CLIENT_H
#define ES_APP_PROFILES_DAEMON_RPC_CLIENT_H

#include <string>

namespace DaemonRpcClient
{
    bool send(const std::string& socketPath,
              const std::string& body,
              std::string& reply,
              std::string& error);
} // namespace DaemonRpcClient

#endif
