//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiActionGuard.h
//
//  Pure rules for the per-network action screen: which actions are offered while a network is
//  being worked on. No GUI comes from this file, so the rules can be tested in the plain es-app
//  harness.
//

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

    // The daemon owns the saved blocks and the configuration while an operation is in flight, so
    // a second operation for any network would race it. CONNECT, ENTER PASSWORD and FORGET are
    // therefore disabled for every network while any listed network has a pending operation.
    // DISCONNECT only depends on the selected network: it keeps its per-network guard.
    Actions resolve(const WifiSnapshot& snapshot, const WifiNetwork& network);
} // namespace WifiActionGuard

#endif // ES_APP_WIFI_WIFI_ACTION_GUARD_H
