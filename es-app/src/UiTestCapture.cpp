//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestCapture.cpp
//

#include "UiTestCapture.h"

#include "ImageIO.h"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <new>
#include <system_error>

namespace
{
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

    const std::filesystem::path target {std::filesystem::u8path(path)};
    if (target.has_parent_path()) {
        std::error_code code;
        std::filesystem::create_directories(target.parent_path(), code);
        if (code) {
            error = "cannot create " + target.parent_path().string() + ": " + code.message();
            return false;
        }
    }

    ImageBuffer image;
    image.width = static_cast<size_t>(width);
    image.height = static_cast<size_t>(height);
    if (!ImageIO::validDimensions(image.width, image.height)) {
        error =
            "cannot allocate a " + std::to_string(width) + "x" + std::to_string(height) + " bitmap";
        return false;
    }
    try {
        image.pixels.resize(image.width * image.height * 4);
    }
    catch (const std::bad_alloc&) {
        error =
            "cannot allocate a " + std::to_string(width) + "x" + std::to_string(height) + " bitmap";
        return false;
    }

    // glReadPixels is bottom-up RGBA; ImageIO takes top-down straight BGRA.
    for (size_t y {0}; y < image.height; ++y) {
        for (size_t x {0}; x < image.width; ++x) {
            const unsigned char* source {rgba + ((image.height - 1 - y) * image.width + x) * 4};
            unsigned char* targetPixel {image.pixels.data() + (y * image.width + x) * 4};
            targetPixel[0] = source[2];
            targetPixel[1] = source[1];
            targetPixel[2] = source[0];
            targetPixel[3] = source[3];
        }
    }
    std::string detail;
    if (!ImageIO::saveToFile(path, image, ImageFormat::PNG, 100, detail, PngAlpha::Opaque)) {
        error = "Could not write PNG " + path + ": " + detail;
        return false;
    }
    return true;
}

bool UiTestCapture::writePpm(const std::string& path,
                             const unsigned char* rgba,
                             const int width,
                             const int height,
                             const int left,
                             const int top,
                             const int cropWidth,
                             const int cropHeight,
                             std::string& error)
{
    error.clear();
    if (rgba == nullptr || width <= 0 || height <= 0 || left < 0 || top < 0 || cropWidth <= 0 ||
        cropHeight <= 0 || left > width || top > height || cropWidth > width - left ||
        cropHeight > height - top) {
        error = "the frame or capture rectangle is outside the framebuffer";
        return false;
    }

    const std::filesystem::path target {std::filesystem::u8path(path)};
    if (target.has_parent_path()) {
        std::error_code code;
        std::filesystem::create_directories(target.parent_path(), code);
        if (code) {
            error = "cannot create " + target.parent_path().string() + ": " + code.message();
            return false;
        }
    }

    std::ofstream out {target, std::ios::binary};
    out << "P6\n" << cropWidth << " " << cropHeight << "\n255\n";
    for (int y {top}; y < top + cropHeight; ++y) {
        for (int x {left}; x < left + cropWidth; ++x) {
            out.write(reinterpret_cast<const char*>(rgba + ((height - 1 - y) * width + x) * 4), 3);
        }
    }
    out.close();
    if (!out) {
        error = "could not write " + path;
        return false;
    }
    return true;
}
