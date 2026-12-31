//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  DisplayManagerNitropied.h
//
//  The nitropied thin-client display backend. The factory is separate from the generic
//  DisplayManager selection so the manager tests can run against a private mock daemon socket.
//

#ifndef ES_CORE_DISPLAY_MANAGER_NITROPIED_H
#define ES_CORE_DISPLAY_MANAGER_NITROPIED_H

#if defined(DISPLAY_MANAGER_NITROPIED)

#include "display/DisplayManager.h"

#include <memory>

// Creates the thin client from the captured daemon session credentials. The caller checks that a
// socket is configured; DisplayManager.cpp owns the null fallback.
std::unique_ptr<DisplayManager> createNitropiedDisplayManager();

#endif // DISPLAY_MANAGER_NITROPIED

#endif // ES_CORE_DISPLAY_MANAGER_NITROPIED_H
