//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiTestHooksStub.cpp
//
//  No-op WifiTestHooks linked into the shipped frontend binary so no Wi-Fi
//  test environment variable strings or overrides exist in production.
//

#include "wifi/WifiTestHooks.h"

namespace WifiTestHooks
{
    const char* ipv4AddressOverride()
    {
        return nullptr;
    }

    bool useSessionBus()
    {
        return false;
    }

    const char* rfkillPathOverride()
    {
        return nullptr;
    }
} // namespace WifiTestHooks
