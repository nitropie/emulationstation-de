// SPDX-License-Identifier: MIT
// Image consumer regression tests.

#include "HttpReq.h"
#include "ImageIO.h"
#include "Settings.h"
#include "TestHarness.h"
#include "scrapers/Scraper.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    std::vector<unsigned char> bytes(const fs::path& path)
    {
        std::ifstream input {path, std::ios::binary};
        return {std::istreambuf_iterator<char> {input}, std::istreambuf_iterator<char> {}};
    }

    void resizePattern(size_t width,
                       size_t height,
                       size_t expectedWidth,
                       size_t expectedHeight,
                       ImageFormat format)
    {
        const fs::path path {fs::temp_directory_path() / "esde-resize-test-image"};
        ImageBuffer input;
        input.width = width;
        input.height = height;
        input.pixels.resize(width * height * 4);
        for (size_t y {0}; y < height; ++y) {
            for (size_t x {0}; x < width; ++x) {
                const size_t i {(y * width + x) * 4};
                input.pixels[i] = x < width / 2 ? 40 : 200;
                input.pixels[i + 1] = y < (height + 1) / 2 ? 30 : 170;
                input.pixels[i + 2] = x < width / 2 ? 220 : 20;
                input.pixels[i + 3] = format != ImageFormat::JPEG && x < width / 2 ? 128 : 255;
            }
        }
        std::string error;
        EXPECT(ImageIO::saveToFile(path.string(), input, format, 75, error));
        ImageBuffer decodedInput, scaled;
        EXPECT(ImageIO::loadFromFile(path.string(), decodedInput, error));
        EXPECT(ImageIO::rescale(decodedInput, expectedWidth, expectedHeight, scaled, error));
        EXPECT(resizeImage(path.string(), "screenshots"));
        const auto outputBytes {bytes(path)};
        EXPECT(ImageIO::detectFormat(outputBytes.data(), outputBytes.size()) == format);
        ImageBuffer output;
        EXPECT(ImageIO::loadFromFile(path.string(), output, error));
        EXPECT(output.width == expectedWidth && output.height == expectedHeight);
        int maxAlphaDelta {0};
        if (output.width && output.height &&
            output.pixels.size() == output.width * output.height * 4 &&
            scaled.pixels.size() == output.pixels.size()) {
            for (size_t y : {output.height / 4, output.height * 3 / 4}) {
                for (size_t x : {output.width / 4, output.width * 3 / 4}) {
                    const size_t i {(y * output.width + x) * 4};
                    const bool left {x < output.width / 2};
                    const bool top {height == 1 || y < output.height / 2};
                    const int expected[] {left ? 40 : 200, top ? 30 : 170, left ? 220 : 20};
                    const int tolerance {format == ImageFormat::PNG ? 8 : 16};
                    for (size_t c {0}; c < 3; ++c)
                        EXPECT(std::abs(static_cast<int>(output.pixels[i + c]) - expected[c]) <=
                               tolerance);
                    const int alpha {format != ImageFormat::JPEG && left ? 128 : 255};
                    const int delta {std::abs(static_cast<int>(scaled.pixels[i + 3]) - alpha)};
                    maxAlphaDelta = std::max(maxAlphaDelta, delta);
                    EXPECT(delta <= (alpha == 255 ? 0 : 1));
                    // PNG/WebP serialization must preserve the already-rescaled alpha exactly.
                    EXPECT(output.pixels[i + 3] == scaled.pixels[i + 3]);
                }
            }
        }
        else {
            EXPECT(output.pixels.size() == expectedWidth * expectedHeight * 4);
        }
        std::printf("resize %zux%zu max alpha delta: %d\n", width, height, maxAlphaDelta);
        std::error_code ec;
        fs::remove(path, ec);
    }

    void resizeWide() { resizePattern(3000, 100, 2560, 85, ImageFormat::PNG); }
    void resizeTall() { resizePattern(100, 1800, 80, 1440, ImageFormat::JPEG); }
    void resizeSkinny() { resizePattern(3000, 1, 2560, 1, ImageFormat::WebP); }

    void resizeNearlyTransparent()
    {
        ImageBuffer input, scaled;
        input.width = 64;
        input.height = 64;
        for (size_t i {0}; i < 64 * 64; ++i)
            input.pixels.insert(input.pixels.end(), {64, 128, 192, 1});
        std::string error;
        EXPECT(ImageIO::rescale(input, 32, 32, scaled, error));
        EXPECT(scaled.width == 32 && scaled.height == 32);
        if (scaled.pixels.size() != 32 * 32 * 4) {
            EXPECT(scaled.pixels.size() == 32 * 32 * 4);
            return;
        }
        const size_t p {(8 * 32 + 8) * 4};
        const unsigned int expected[] {64, 128, 192, 1};
        const unsigned int alpha {scaled.pixels[p + 3]};
        EXPECT(std::abs(static_cast<int>(alpha) - 1) <= 1);
        std::printf("resize alpha=1 reference BGRA (64,128,192,1), observed (%u,%u,%u,%u)",
                    scaled.pixels[p], scaled.pixels[p + 1], scaled.pixels[p + 2], alpha);
        for (unsigned int background : {0U, 255U}) {
            std::printf(" composite-%s (", background == 0 ? "black" : "white");
            for (size_t c {0}; c < 3; ++c) {
                const int reference {
                    static_cast<int>((expected[c] + background * 254 + 127) / 255)};
                const int actual {static_cast<int>(
                    (scaled.pixels[p + c] * alpha + background * (255 - alpha) + 127) / 255)};
                EXPECT(std::abs(actual - reference) <= 1);
                std::printf("%s%d", c ? "," : "", actual);
            }
            std::printf(")");
        }
        std::printf("\n");
    }

    void skipBytes(const char* fixtureName, bool makeWideWebP = false)
    {
        const fs::path source {fs::path {ES_APP_TEST_DATA_DIR} / "imageio" / fixtureName};
        auto original {bytes(source)};
        EXPECT(!original.empty());
        if (makeWideWebP) {
            const unsigned char marker[] {'V', 'P', '8', 'X'};
            const auto chunk {std::search(original.begin(), original.end(), std::begin(marker),
                                          std::end(marker))};
            EXPECT(chunk != original.end() && original.end() - chunk >= 18);
            if (chunk == original.end() || original.end() - chunk < 18)
                return;
            chunk[12] = 0xe8; // A 1001-pixel canvas exceeds the marquee width limit.
            chunk[13] = 0x03;
            chunk[14] = 0;
        }
        const fs::path path {fs::temp_directory_path() / "esde-resize-skip-test"};
        {
            std::ofstream out {path, std::ios::binary};
            out.write(reinterpret_cast<const char*>(original.data()), original.size());
        }
        EXPECT(resizeImage(path.string(), "marquees"));
        EXPECT(bytes(path) == original);
        std::error_code ec;
        fs::remove(path, ec);
    }
    void skipGif() { skipBytes("gif-disposals.gif"); }
    void skipWideGif() { skipBytes("gif-wide-canvas.gif"); }
    void skipAnimatedWebP() { skipBytes("webp-animated-first.webp", true); }

    void backcover(const char* variant)
    {
        const fs::path root {fs::temp_directory_path() / "esde-backcover-test"};
        fs::create_directories(root);
        const fs::path response {root / "response.png"};
        const fs::path saved {root / "cover.png"};
        const std::string kind {variant};
        ImageBuffer input;
        input.width = kind == "small" ? 32 : 64;
        input.height = 64;
        input.pixels.resize(input.width * input.height * 4);
        for (size_t y {0}; y < input.height; ++y) {
            for (size_t x {0}; x < input.width; ++x) {
                const size_t i {(y * input.width + x) * 4};
                input.pixels[i] =
                    (kind == "valid" || kind == "hidden-rgb") && x >= input.width / 2 ? 200 : 0;
                input.pixels[i + 1] = 0;
                input.pixels[i + 2] =
                    (kind == "valid" || kind == "hidden-rgb") && x < input.width / 2 ? 230 : 0;
                input.pixels[i + 3] = (kind == "transparent" || kind == "hidden-rgb") ? 0 : 255;
            }
        }
        std::string error;
        EXPECT(ImageIO::saveToFile(response.string(), input, ImageFormat::PNG, 75, error));
        if (kind == "invalid") {
            std::ofstream out {response, std::ios::binary | std::ios::trunc};
            out << std::string(100, 'x');
        }
        {
            std::ofstream out {saved, std::ios::binary};
            out << "previous cover";
        }
        const auto previous {bytes(saved)};
        Settings::getInstance()->setString("Scraper", "screenscraper");
        bool savedNew {false};
        AsyncHandleStatus status {ASYNC_IN_PROGRESS};
        {
            MediaDownloadHandle download {"file://" + response.string(),
                                          saved.string(),
                                          saved.string(),
                                          "backcovers",
                                          false,
                                          savedNew};
            const auto deadline {std::chrono::steady_clock::now() + std::chrono::seconds(5)};
            while ((status = download.status()) == ASYNC_IN_PROGRESS &&
                   std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        HttpReq::cleanupCurlMulti();
        EXPECT(status == (kind == "invalid" ? ASYNC_ERROR : ASYNC_DONE));
        if (kind == "valid" || kind == "hidden-rgb") {
            EXPECT(savedNew);
            if (const char* captureDir {kind == "valid" ? std::getenv("ES_DE_TEST_IMAGE_OUTPUTS") :
                                                          nullptr}) {
                fs::create_directories(captureDir);
                fs::copy_file(saved, fs::path {captureDir} / "backcover-valid.png",
                              fs::copy_options::overwrite_existing);
            }
            ImageBuffer observed;
            EXPECT(ImageIO::loadFromFile(saved.string(), observed, error));
            EXPECT(observed.width == 64 && observed.height == 64);
            if (observed.pixels.size() == 64 * 64 * 4) {
                const size_t left {(20 * 64 + 10) * 4};
                const size_t right {(20 * 64 + 50) * 4};
                EXPECT(observed.pixels[left + 2] == 230);
                EXPECT(observed.pixels[right] == 200);
                EXPECT(observed.pixels[left + 3] == (kind == "valid" ? 255 : 0));
                EXPECT(observed.pixels[right + 3] == (kind == "valid" ? 255 : 0));
            }
        }
        else {
            EXPECT(!savedNew);
            EXPECT(bytes(saved) == previous);
        }
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void backcoverSmall() { backcover("small"); }
    void backcoverUniform() { backcover("uniform"); }
    void backcoverTransparent() { backcover("transparent"); }
    void backcoverValid() { backcover("valid"); }
    void backcoverHiddenRgb() { backcover("hidden-rgb"); }
    void backcoverInvalid() { backcover("invalid"); }
    void resizeInvalidPreservesInput()
    {
        const fs::path path {fs::temp_directory_path() / "esde-invalid-resize-test"};
        {
            std::ofstream out {path, std::ios::binary};
            out << "invalid image data";
        }
        const auto original {bytes(path)};
        EXPECT(!resizeImage(path.string(), "screenshots"));
        EXPECT(bytes(path) == original);
        std::error_code ec;
        fs::remove(path, ec);
    }
    const TestHarness::Registrar smallCover {"screenscraper-backcover-small", backcoverSmall};
    const TestHarness::Registrar uniformCover {"screenscraper-backcover-uniform", backcoverUniform};
    const TestHarness::Registrar transparentCover {"screenscraper-backcover-transparent",
                                                   backcoverTransparent};
    const TestHarness::Registrar validCover {"screenscraper-backcover-valid", backcoverValid};
    const TestHarness::Registrar hiddenCover {"screenscraper-backcover-hidden-rgb",
                                              backcoverHiddenRgb};
    const TestHarness::Registrar invalidCover {"screenscraper-backcover-invalid-preserves-input",
                                               backcoverInvalid};
    const TestHarness::Registrar invalidResize {"scraper-resize-invalid-preserves-input",
                                                resizeInvalidPreservesInput};

    const TestHarness::Registrar wide {"scraper-resize-wide", resizeWide};
    const TestHarness::Registrar tall {"scraper-resize-tall", resizeTall};
    const TestHarness::Registrar skinny {"scraper-resize-skinny", resizeSkinny};
    const TestHarness::Registrar nearTransparent {"scraper-resize-alpha-one",
                                                  resizeNearlyTransparent};
    const TestHarness::Registrar gif {"scraper-resize-skip-gif", skipGif};
    const TestHarness::Registrar wideGif {"scraper-resize-skip-wide-gif", skipWideGif};
    const TestHarness::Registrar webp {"scraper-resize-skip-animated-webp", skipAnimatedWebP};
} // namespace
