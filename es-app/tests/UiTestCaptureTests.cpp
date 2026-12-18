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

#include "ImageIO.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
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

    bool isColor(const ImageBuffer& image,
                 const size_t x,
                 const size_t y,
                 const int red,
                 const int green,
                 const int blue)
    {
        const size_t offset {(y * image.width + x) * 4};
        return image.pixels[offset] == blue && image.pixels[offset + 1] == green &&
               image.pixels[offset + 2] == red && image.pixels[offset + 3] == 255;
    }
} // namespace

TEST_CASE(uiTestCaptureWritesOpaquePngInTheRightOrientation)
{
    const fs::path root {testRoot()};
    const fs::path path {root / "scene.png"};

    // glReadPixels row 0 is the bottom row. Distinct corners make a vertical or
    // horizontal flip, and a red/blue swap, visible in the readback.
    const std::vector<unsigned char> rgba {
        255, 0,   0,   0, // bottom-left red
        0,   255, 0,   32, // bottom-right green
        0,   0,   255, 128, // top-left blue
        255, 255, 255, 254, // top-right white
    };

    std::string error;
    const bool written {UiTestCapture::writePng(path.string(), rgba.data(), 2, 2, error)};
    if (!written)
        std::printf("    writePng failed: %s\n", error.c_str());
    EXPECT(written);

    // IHDR independently verifies 8-bit truecolour, with no alpha channel.
    std::ifstream png {path, std::ios::binary};
    unsigned char header[26] {};
    png.read(reinterpret_cast<char*>(header), sizeof(header));
    EXPECT(png.gcount() == sizeof(header));
    EXPECT(header[0] == 0x89 && header[1] == 'P' && header[2] == 'N' && header[3] == 'G');
    EXPECT(header[12] == 'I' && header[13] == 'H' && header[14] == 'D' && header[15] == 'R');
    EXPECT(header[24] == 8);
    EXPECT(header[25] == 2);

    ImageBuffer image;
    const bool loaded {ImageIO::loadFromFile(path.string(), image, error)};
    EXPECT(loaded);
    if (!loaded)
        return;
    EXPECT(image.width == 2);
    EXPECT(image.height == 2);
    EXPECT(image.pixels.size() == 16);
    if (image.width != 2 || image.height != 2 || image.pixels.size() != 16)
        return;
    EXPECT(isColor(image, 0, 1, 255, 0, 0));
    EXPECT(isColor(image, 1, 1, 0, 255, 0));
    EXPECT(isColor(image, 0, 0, 0, 0, 255));
    EXPECT(isColor(image, 1, 0, 255, 255, 255));

    fs::remove_all(root);
}

TEST_CASE(uiTestCaptureWritesPpmCropInTopLeftOrientation)
{
    const fs::path root {testRoot()};
    const fs::path path {root / "frame.ppm"};
    const std::vector<unsigned char> rgba {
        255, 0,   0,   0, // bottom-left red
        0,   255, 0,   32, // bottom-right green
        0,   0,   255, 128, // top-left blue
        255, 255, 255, 254, // top-right white
    };

    std::string error;
    const bool written {
        UiTestCapture::writePpm(path.string(), rgba.data(), 2, 2, 0, 0, 2, 2, error)};
    EXPECT(written);
    if (written) {
        std::ifstream ppm {path, std::ios::binary};
        std::string magic;
        std::string dimensions;
        std::string maximum;
        std::getline(ppm, magic);
        std::getline(ppm, dimensions);
        std::getline(ppm, maximum);
        const std::vector<unsigned char> pixels {std::istreambuf_iterator<char> {ppm},
                                                 std::istreambuf_iterator<char> {}};
        EXPECT(magic == "P6" && dimensions == "2 2" && maximum == "255");
        const std::vector<unsigned char> expected {
            0,   0, 255, 255, 255, 255, // top row: blue, white
            255, 0, 0,   0,   255, 0}; // bottom row: red, green
        EXPECT(pixels == expected);
    }

    const fs::path crop {root / "crop.ppm"};
    EXPECT(UiTestCapture::writePpm(crop.string(), rgba.data(), 2, 2, 0, 0, 1, 1, error));
    if (fs::is_regular_file(crop)) {
        std::ifstream ppm {crop, std::ios::binary};
        std::string line;
        for (int i {0}; i < 3; ++i)
            std::getline(ppm, line);
        const std::vector<unsigned char> pixel {std::istreambuf_iterator<char> {ppm},
                                                std::istreambuf_iterator<char> {}};
        EXPECT(pixel == (std::vector<unsigned char> {0, 0, 255}));
    }
    EXPECT(!UiTestCapture::writePpm(path.string(), rgba.data(), 2, 2, 1, 1, 2, 1, error));
    EXPECT(!error.empty());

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

TEST_CASE(uiTestCaptureRejectsOversizeBeforeReadingPixels)
{
    const unsigned char tiny[] {0};
    std::string error;
    EXPECT(!UiTestCapture::writePng("unused.png", tiny, 8193, 1, error));
    EXPECT(!error.empty());
    EXPECT(!UiTestCapture::writePng("unused.png", tiny, 8192, 2049, error));
    EXPECT(!error.empty());
}
