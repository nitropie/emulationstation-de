//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiActionGuard.cpp
//

#include "wifi/WifiActionGuard.h"

#include <algorithm>

namespace WifiActionGuard
{
    Actions resolve(const WifiSnapshot& snapshot, const WifiNetwork& network)
    {
        const bool anyBusy {
            std::any_of(snapshot.networks.cbegin(), snapshot.networks.cend(),
                        [](const WifiNetwork& candidate) {
                            return candidate.pending != WifiOp::none;
                        })};
        const bool busy {network.pending != WifiOp::none};

        Actions actions;
        actions.connect = !anyBusy && !network.connected && network.visible &&
                          network.security != WifiSecurity::enterprise;
        actions.enterPassword =
            !anyBusy && network.visible && network.security == WifiSecurity::personal;
        actions.disconnect = !busy && network.connected;
        actions.forget = !anyBusy && (network.saved || network.connected);
        return actions;
    }
} // namespace WifiActionGuard
