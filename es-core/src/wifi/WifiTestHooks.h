//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiTestHooks.h
//
//  Test-only environment overrides for WifiManagerWpaSupplicant. The shipped
//  frontend links WifiTestHooksStub.cpp so no test environment hooks exist in
//  production; only es-core-tests and es-de-ui-test link WifiTestHooks.cpp.
//

#ifndef ES_CORE_WIFI_WIFI_TEST_HOOKS_H
#define ES_CORE_WIFI_WIFI_TEST_HOOKS_H

namespace WifiTestHooks
{
    const char* ipv4AddressOverride();
    bool useSessionBus();
    const char* rfkillPathOverride();
} // namespace WifiTestHooks

#endif // ES_CORE_WIFI_WIFI_TEST_HOOKS_H
