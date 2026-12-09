//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  WifiActionGuardTests.cpp
//
//  Test cases for the per-network action screen rules: a pending operation anywhere in the list
//  disables the actions that would race it for every network, while DISCONNECT keeps its
//  per-network guard.
//

#include "TestHarness.h"

#include "wifi/WifiActionGuard.h"

namespace
{
    WifiNetwork network(const std::string& ssid,
                        const WifiSecurity security,
                        const bool visible,
                        const bool saved,
                        const bool connected,
                        const WifiOp pending = WifiOp::none)
    {
        WifiNetwork value;
        value.ssid = ssid;
        value.security = security;
        value.visible = visible;
        value.saved = saved;
        value.connected = connected;
        value.pending = pending;
        return value;
    }
} // namespace

TEST_CASE(wifiActionGuardAnyPendingNetworkDisablesTheRacingActions)
{
    WifiSnapshot snapshot;
    snapshot.available = true;
    snapshot.powered = true;
    snapshot.networks = {
        network("Cafe", WifiSecurity::personal, true, true, false, WifiOp::connecting),
        network("Home", WifiSecurity::open, true, false, false),
        network("Office", WifiSecurity::personal, true, true, true),
    };

    // The idle open network would otherwise offer CONNECT; the global busy state disables it.
    const WifiActionGuard::Actions home {
        WifiActionGuard::resolve(snapshot, snapshot.networks[1])};
    EXPECT(!home.connect);
    EXPECT(!home.enterPassword);
    EXPECT(!home.disconnect);
    EXPECT(!home.forget);

    // Every action that changes the saved networks is off for an idle network too, but the
    // per-network DISCONNECT is not about the saved state and stays available.
    const WifiActionGuard::Actions office {
        WifiActionGuard::resolve(snapshot, snapshot.networks[2])};
    EXPECT(!office.connect);
    EXPECT(!office.enterPassword);
    EXPECT(office.disconnect);
    EXPECT(!office.forget);

    // DISCONNECT is the one exception: it is only about the selected network, so a connected
    // network keeps offering it while another one connects.
    snapshot.networks[1].connected = true;
    const WifiActionGuard::Actions connectedHome {
        WifiActionGuard::resolve(snapshot, snapshot.networks[1])};
    EXPECT(!connectedHome.connect);
    EXPECT(!connectedHome.forget);
    EXPECT(connectedHome.disconnect);
}

TEST_CASE(wifiActionGuardWithoutAnyPendingOperationKeepsThePerNetworkRules)
{
    WifiSnapshot snapshot;
    snapshot.available = true;
    snapshot.powered = true;
    snapshot.networks = {
        network("Cafe", WifiSecurity::personal, true, true, true),
        network("Home", WifiSecurity::open, true, false, false),
        network("Office", WifiSecurity::enterprise, true, false, false),
        network("Saved", WifiSecurity::personal, false, true, false),
    };

    const WifiActionGuard::Actions cafe {WifiActionGuard::resolve(snapshot, snapshot.networks[0])};
    EXPECT(!cafe.connect);
    EXPECT(cafe.enterPassword);
    EXPECT(cafe.disconnect);
    EXPECT(cafe.forget);

    const WifiActionGuard::Actions home {WifiActionGuard::resolve(snapshot, snapshot.networks[1])};
    EXPECT(home.connect);
    EXPECT(!home.enterPassword);
    EXPECT(!home.disconnect);
    EXPECT(!home.forget);

    const WifiActionGuard::Actions office {
        WifiActionGuard::resolve(snapshot, snapshot.networks[2])};
    EXPECT(!office.connect);
    EXPECT(!office.enterPassword);
    EXPECT(!office.disconnect);
    EXPECT(!office.forget);

    const WifiActionGuard::Actions saved {
        WifiActionGuard::resolve(snapshot, snapshot.networks[3])};
    EXPECT(!saved.connect);
    EXPECT(!saved.enterPassword);
    EXPECT(!saved.disconnect);
    EXPECT(saved.forget);
}

TEST_CASE(wifiActionGuardOwnPendingNetworkKeepsOnlyDisconnectAvailable)
{
    WifiSnapshot snapshot;
    snapshot.available = true;
    snapshot.powered = true;
    snapshot.networks = {
        network("Cafe", WifiSecurity::personal, true, true, false, WifiOp::forgetting),
    };

    const WifiActionGuard::Actions actions {
        WifiActionGuard::resolve(snapshot, snapshot.networks[0])};
    EXPECT(!actions.connect);
    EXPECT(!actions.enterPassword);
    EXPECT(!actions.forget);
    // A network that is being forgotten is not connected, so even its own DISCONNECT is off.
    EXPECT(!actions.disconnect);
}
