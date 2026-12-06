//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestDriverStub.cpp
//
//  The release build links this no-op driver. It defines the same interface as
//  UiTestDriver.cpp without the scenario reader, injected input or capture hooks,
//  so the shipped binary carries none of the test environment strings.
//

#include "UiTestDriver.h"

namespace UiTest
{
    bool isActive()
    {
        return false;
    }

    void initialize()
    {
    }

    void frame()
    {
    }
} // namespace UiTest
