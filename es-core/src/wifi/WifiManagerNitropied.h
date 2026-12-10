//  SPDX-License-Identifier: MIT

#ifndef ES_CORE_WIFI_MANAGER_NITROPIED_H
#define ES_CORE_WIFI_MANAGER_NITROPIED_H

#if defined(WIFI_MANAGER_NITROPIED)

#include "wifi/WifiManager.h"

#include <memory>

std::unique_ptr<WifiManager> createNitropiedWifiManager();

#endif // WIFI_MANAGER_NITROPIED

#endif // ES_CORE_WIFI_MANAGER_NITROPIED_H
