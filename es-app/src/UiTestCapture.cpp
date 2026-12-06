//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestCapture.cpp
//

#include "UiTestCapture.h"

#include <FreeImage.h>

#include <cstddef>
#include <filesystem>
#include <system_error>

namespace
{
    // main.cpp initialises FreeImage for the frontend, but the test executable
    // reaches this code without it. FreeImage_Initialise is reference counted,
    // so doing it once here is harmless in either process.
    void ensureFreeImage()
    {
        static const bool sInitialised {[] {
            FreeImage_Initialise(FALSE);
            return true;
        }()};
        (void)sInitialised;
    }

    bool isAllowedNameChar(const char character)
    {
        return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
               (character >= '0' && character <= '9') || character == '.' || character == '_' ||
               character == '-';
    }
} // namespace

std::string UiTestCapture::sanitizeName(const std::string& name)
{
    std::string sanitized;
    sanitized.reserve(name.size());
    for (const char character : name)
        sanitized.push_back(isAllowedNameChar(character) ? character : '_');

    // "." and ".." would still escape the capture directory, and an empty name
    // has no file to write.
    if (sanitized.empty() || sanitized == "." || sanitized == "..")
        return "capture";
    return sanitized;
}

bool UiTestCapture::writePng(const std::string& path,
                             const unsigned char* rgba,
                             const int width,
                             const int height,
                             std::string& error)
{
    error.clear();
    if (rgba == nullptr || width <= 0 || height <= 0) {
        error = "the frame buffer is empty";
        return false;
    }

    const std::filesystem::path target {path};
    if (target.has_parent_path()) {
        std::error_code code;
        std::filesystem::create_directories(target.parent_path(), code);
        if (code) {
            error = "cannot create " + target.parent_path().string() + ": " + code.message();
            return false;
        }
    }

    ensureFreeImage();

    // 24 bits per pixel drops the alpha channel: the references are opaque and
    // the driver's alpha is not meaningful after the emulator pass.
    FIBITMAP* bitmap {FreeImage_Allocate(width, height, 24)};
    if (bitmap == nullptr) {
        error = "cannot allocate a " + std::to_string(width) + "x" + std::to_string(height) +
                " bitmap";
        return false;
    }

    // FreeImage stores scanline 0 as the bottom row, the same origin as
    // glReadPixels, so the buffer is copied in order. RGBQUAD carries the
    // channels as blue/green/red regardless of the host byte order, which skips
    // the RGBA-to-BGRA shuffle by hand.
    for (int y {0}; y < height; ++y) {
        for (int x {0}; x < width; ++x) {
            const unsigned char* source {rgba + (static_cast<std::size_t>(y) * width + x) * 4};
            RGBQUAD color;
            color.rgbBlue = source[2];
            color.rgbGreen = source[1];
            color.rgbRed = source[0];
            color.rgbReserved = 0;
            FreeImage_SetPixelColor(bitmap, x, y, &color);
        }
    }

    const bool saved {FreeImage_Save(FIF_PNG, bitmap, target.string().c_str(), PNG_DEFAULT) != 0};
    FreeImage_Unload(bitmap);
    if (!saved) {
        error = "FreeImage could not write " + target.string();
        return false;
    }
    return true;
}
