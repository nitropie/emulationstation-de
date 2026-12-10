//  SPDX-License-Identifier: MIT

#ifndef ES_CORE_TESTS_WIFI_MOCK_SERVER_H
#define ES_CORE_TESTS_WIFI_MOCK_SERVER_H

#if defined(WIFI_MANAGER_NITROPIED)

#include "NitropiedMockServer.h"

#include <string>
#include <utility>

class WifiMockServer : public NitropiedMockServer
{
public:
    using Request = NitropiedMockServer::Request;

    explicit WifiMockServer(std::string initialSnapshot)
        : NitropiedMockServer("wifi", std::move(initialSnapshot))
    {
    }
};

#endif // WIFI_MANAGER_NITROPIED

#endif // ES_CORE_TESTS_WIFI_MOCK_SERVER_H
