//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  BluetoothManagerNitropied.h
//
//  The nitropied thin-client Bluetooth backend. The factory is separate from the generic
//  BluetoothManager selection so the manager tests can run against a private mock daemon socket.
//

#ifndef ES_CORE_BLUETOOTH_MANAGER_NITROPIED_H
#define ES_CORE_BLUETOOTH_MANAGER_NITROPIED_H

#if defined(BLUETOOTH_MANAGER_NITROPIED)

#include "bluetooth/BluetoothManager.h"

#include <memory>

// Creates the thin client from the captured daemon session credentials. The caller checks that a
// socket is configured; BluetoothManager.cpp owns the NullBluetoothManager fallback.
std::unique_ptr<BluetoothManager> createNitropiedBluetoothManager();

#endif // BLUETOOTH_MANAGER_NITROPIED

#endif // ES_CORE_BLUETOOTH_MANAGER_NITROPIED_H
