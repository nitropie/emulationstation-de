//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiTestHooks.cpp
//
//  Test-only environment overrides for WifiManagerWpaSupplicant. Linked only
//  into es-core-tests and es-de-ui-test; never linked into the shipped es-de.
//

#include "wifi/WifiTestHooks.h"

#include <cstdlib>
#include <cstring>

namespace WifiTestHooks
{
    const char* ipv4AddressOverride()
    {
        const char* value {std::getenv("ES_DE_WIFI_IPV4_ADDRESS")};
        return (value != nullptr && value[0] != '\0') ? value : nullptr;
    }

    bool useSessionBus()
    {
        const char* busKind {std::getenv("ES_DE_WIFI_DBUS_BUS")};
        return busKind != nullptr && std::strcmp(busKind, "session") == 0;
    }

    const char* rfkillPathOverride()
    {
        return std::getenv("ES_DE_WIFI_RFKILL_PATH");
    }
} // namespace WifiTestHooks
