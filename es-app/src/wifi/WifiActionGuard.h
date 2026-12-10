//  SPDX-License-Identifier: MIT

#ifndef ES_APP_WIFI_WIFI_ACTION_GUARD_H
#define ES_APP_WIFI_WIFI_ACTION_GUARD_H

#include "wifi/WifiManager.h"

namespace WifiActionGuard
{
    struct Actions {
        bool connect {false};
        bool enterPassword {false};
        bool disconnect {false};
        bool forget {false};
    };

    Actions resolve(const WifiSnapshot& snapshot, const WifiNetwork& network);
} // namespace WifiActionGuard

#endif // ES_APP_WIFI_WIFI_ACTION_GUARD_H
