//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiManagerNitropied.h
//
//  The nitropied thin-client Wi-Fi backend. The factory is separate from the generic WifiManager
//  selection so the manager tests can run against a private mock daemon socket.
//

#ifndef ES_CORE_WIFI_MANAGER_NITROPIED_H
#define ES_CORE_WIFI_MANAGER_NITROPIED_H

#if defined(WIFI_MANAGER_NITROPIED) || defined(WIFI_MANAGER_WPASUPPLICANT)

#include "wifi/WifiManager.h"

#include <memory>

// Creates the thin client from the captured daemon session credentials. Returns null when no
// socket was captured; WifiManager.cpp owns the NullWifiManager fallback.
std::unique_ptr<WifiManager> createNitropiedWifiManager();

#endif // WIFI_MANAGER_NITROPIED || WIFI_MANAGER_WPASUPPLICANT

#endif // ES_CORE_WIFI_MANAGER_NITROPIED_H
