//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  UiTestCaptureTests.cpp
//
//  The opt-in UI test capture writer: orientation, channel order, opaqueness,
//  name sanitizing and the unwritable-directory failure.
//

#include "TestHarness.h"

#include "UiTestCapture.h"

#include <FreeImage.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    fs::path testRoot()
    {
        const fs::path root {fs::temp_directory_path() / "es-de-ui-capture-tests"};
        std::error_code code;
        fs::remove_all(root, code);
        fs::create_directories(root);
        return root;
    }

    RGBQUAD readPixel(FIBITMAP* bitmap, const int x, const int y)
    {
        RGBQUAD color {};
        FreeImage_GetPixelColor(bitmap, x, y, &color);
        return color;
    }

    bool isColor(const RGBQUAD& color, const int red, const int green, const int blue)
    {
        return color.rgbRed == red && color.rgbGreen == green && color.rgbBlue == blue;
    }
} // namespace

TEST_CASE(uiTestCaptureWritesOpaquePngInTheRightOrientation)
{
    const fs::path root {testRoot()};
    const fs::path path {root / "scene.png"};

    // glReadPixels row 0 is the bottom row. Distinct corners make a vertical or
    // horizontal flip, and a red/blue swap, visible in the readback.
    const std::vector<unsigned char> rgba {
        255, 0,   0,   255, // bottom-left red
        0,   255, 0,   255, // bottom-right green
        0,   0,   255, 255, // top-left blue
        255, 255, 255, 255, // top-right white
    };

    std::string error;
    const bool written {UiTestCapture::writePng(path.string(), rgba.data(), 2, 2, error)};
    if (!written)
        std::printf("    writePng failed: %s\n", error.c_str());
    EXPECT(written);

    FIBITMAP* bitmap {FreeImage_Load(FIF_PNG, path.string().c_str(), PNG_DEFAULT)};
    EXPECT(bitmap != nullptr);
    if (bitmap == nullptr)
        return;
    EXPECT(FreeImage_GetWidth(bitmap) == 2);
    EXPECT(FreeImage_GetHeight(bitmap) == 2);
    // Opaque: a 24-bit PNG carries no alpha channel at all.
    EXPECT(FreeImage_GetBPP(bitmap) == 24);
    EXPECT(isColor(readPixel(bitmap, 0, 0), 255, 0, 0));
    EXPECT(isColor(readPixel(bitmap, 1, 0), 0, 255, 0));
    EXPECT(isColor(readPixel(bitmap, 0, 1), 0, 0, 255));
    EXPECT(isColor(readPixel(bitmap, 1, 1), 255, 255, 255));
    FreeImage_Unload(bitmap);

    fs::remove_all(root);
}

TEST_CASE(uiTestCaptureSanitizesNames)
{
    EXPECT(UiTestCapture::sanitizeName("kiosk-menu") == "kiosk-menu");
    EXPECT(UiTestCapture::sanitizeName("Supervised/Phase 1") == "Supervised_Phase_1");
    EXPECT(UiTestCapture::sanitizeName("a..b") == "a..b");
    EXPECT(UiTestCapture::sanitizeName("..") == "capture");
    EXPECT(UiTestCapture::sanitizeName(".") == "capture");
    EXPECT(UiTestCapture::sanitizeName("") == "capture");
}

TEST_CASE(uiTestCaptureFailsOnAnUnwritableDirectory)
{
    const fs::path root {testRoot()};
    const fs::path blocker {root / "not-a-directory"};
    {
        std::FILE* file {std::fopen(blocker.string().c_str(), "w")};
        EXPECT(file != nullptr);
        if (file != nullptr)
            std::fclose(file);
    }

    const std::vector<unsigned char> rgba {0, 0, 0, 255};
    std::string error;
    const bool written {
        UiTestCapture::writePng((blocker / "scene.png").string(), rgba.data(), 1, 1, error)};
    EXPECT(!written);
    EXPECT(!error.empty());

    fs::remove_all(root);
}
