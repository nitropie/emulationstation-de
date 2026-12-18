//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestCapture.h
//
//  PNG dump for the opt-in `capture` frames of the native UI test driver. The
//  driver hands the OpenGL readback buffer straight in; keeping the conversion
//  here makes the orientation, channel order and opaqueness testable without a
//  running frontend.
//

#ifndef ES_APP_UI_TEST_CAPTURE_H
#define ES_APP_UI_TEST_CAPTURE_H

#include <string>

namespace UiTestCapture
{
    // Restricts a capture name to [A-Za-z0-9._-]. A name that sanitizes to empty,
    // "." or ".." becomes "capture", so the file always stays inside its
    // directory.
    std::string sanitizeName(const std::string& name);

    // Writes an opaque PNG. `rgba` is a width*height*4 buffer in OpenGL's
    // bottom-left origin and RGBA order, exactly what glReadPixels returns.
    // Creates the parent directories. Returns false and fills `error` on any
    // failure, including an unwritable directory.
    bool writePng(const std::string& path,
                  const unsigned char* rgba,
                  int width,
                  int height,
                  std::string& error);

    // Writes a binary PPM crop of the same buffer. `left` and `top` are in
    // top-left-origin pixels; the crop must fit inside the frame.
    bool writePpm(const std::string& path,
                  const unsigned char* rgba,
                  int width,
                  int height,
                  int left,
                  int top,
                  int cropWidth,
                  int cropHeight,
                  std::string& error);
} // namespace UiTestCapture

#endif // ES_APP_UI_TEST_CAPTURE_H
