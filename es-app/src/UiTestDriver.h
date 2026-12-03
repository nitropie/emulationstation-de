//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestDriver.h
//
//  Native UI test driver. It is compiled into the frontend, but it only activates when
//  ES_DE_UI_TEST_SCRIPT names a scenario file. The driver injects SDL input events, reads the
//  rendered scene and quits; it has no shell, file-write or network facility.
//

#ifndef ES_APP_UI_TEST_DRIVER_H
#define ES_APP_UI_TEST_DRIVER_H

namespace UiTest
{
    // True when the scenario environment is present. The shipped frontend links a
    // stub that always returns false, so release builds carry no test hook.
    bool isActive();

    // Reads the scenario named by ES_DE_UI_TEST_SCRIPT. Does nothing when it is unset.
    void initialize();
    bool isEnabled();

    // Override the update clock only for an explicitly configured UI test.
    int adjustDeltaTime(int deltaTime);

    // Called once per frame, after the frame has been rendered and before it is presented.
    void frame();
} // namespace UiTest

#endif // ES_APP_UI_TEST_DRIVER_H
