//  SPDX-License-Identifier: MIT

#ifndef ES_APP_PROFILES_DAEMON_RPC_CLIENT_H
#define ES_APP_PROFILES_DAEMON_RPC_CLIENT_H

#include <chrono>
#include <string>

namespace DaemonRpcClient
{
    bool send(const std::string& socketPath,
              const std::string& body,
              std::string& reply,
              std::string& error,
              std::chrono::milliseconds timeout = std::chrono::seconds {3});
} // namespace DaemonRpcClient

#endif
