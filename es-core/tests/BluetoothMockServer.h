//  SPDX-License-Identifier: MIT

#ifndef ES_CORE_TESTS_BLUETOOTH_MOCK_SERVER_H
#define ES_CORE_TESTS_BLUETOOTH_MOCK_SERVER_H

#if defined(BLUETOOTH_MANAGER_NITROPIED)

#include "NitropiedMockServer.h"

#include <string>
#include <utility>

class BluetoothMockServer : public NitropiedMockServer
{
public:
    using Request = NitropiedMockServer::Request;

    explicit BluetoothMockServer(std::string initialSnapshot)
        : NitropiedMockServer("bluetooth", std::move(initialSnapshot))
    {
    }
};

#endif // BLUETOOTH_MANAGER_NITROPIED

#endif // ES_CORE_TESTS_BLUETOOTH_MOCK_SERVER_H
