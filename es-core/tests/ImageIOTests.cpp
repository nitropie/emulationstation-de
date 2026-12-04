//  SPDX-License-Identifier: MIT
//
//  ImageIO regression tests.
//

#include "GifDecoder.h"
#include "GifPlayback.h"
#include "ImageIO.h"
#include "Log.h"
#include "TestHarness.h"
#include "resources/TextureData.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#if !defined(_WIN64)
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

namespace
{
    namespace fs = std::filesystem;

    struct TestDirectory {
        fs::path path;
        TestDirectory()
        {
            for (unsigned int i {0}; i < 1000; ++i) {
                auto candidate {fs::temp_directory_path() /
                                ("esde-imageio-test-" + std::to_string(i))};
                std::error_code ec;
                if (fs::create_directory(candidate, ec)) {
                    path = candidate;
                    break;
                }
            }
        }
        ~TestDirectory()
        {
            if (!path.empty()) {
                std::error_code ec;
                fs::remove_all(path, ec);
            }
        }
    };
    std::vector<unsigned char> fixture(const char* name)
    {
        std::ifstream input {std::string {ES_CORE_SOURCE_DIR} + "/tests/data/imageio/" + name,
                             std::ios::binary};
        return {std::istreambuf_iterator<char> {input}, std::istreambuf_iterator<char> {}};
    }

    void checkAsymmetric(const char* name,
                         bool alpha,
                         ImageFormat format,
                         bool transparentBlack = false)
    {
        const auto data {fixture(name)};
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(image.width == 3 && image.height == 2);
        EXPECT(image.format == format);
        if (image.pixels.size() != 24) {
            EXPECT(image.pixels.size() == 24);
            return;
        }
        const unsigned char expected[] {32, 16,  240, 255, 80,  200, 8,  128, 220, 24, 12,  255,
                                        6,  180, 210, 64,  150, 90,  35, 200, 190, 40, 230, 0};
        for (size_t i {0}; i < 24; ++i) {
            const auto value {static_cast<unsigned char>(
                transparentBlack && i >= 20 ? 0 : ((i % 4 == 3 && !alpha) ? 255 : expected[i]))};
            EXPECT(image.pixels[i] == value);
        }
    }

    void asymmetricRgb() { checkAsymmetric("asymmetric-rgb.png", false, ImageFormat::PNG); }
    void asymmetricRgba() { checkAsymmetric("asymmetric-rgba.png", true, ImageFormat::PNG); }
    void rgba16() { checkAsymmetric("rgba16.png", true, ImageFormat::PNG); }
    void adam7() { checkAsymmetric("adam7.png", true, ImageFormat::PNG); }
    void paletteTrns() { checkAsymmetric("palette-trns.png", true, ImageFormat::PNG); }
    void webpLosslessAlpha()
    {
        checkAsymmetric("webp-lossless-alpha.webp", true, ImageFormat::WebP);
    }
    void webpAnimatedFirst()
    {
        checkAsymmetric("webp-animated-first.webp", true, ImageFormat::WebP, true);
    }
    void grayTrns()
    {
        const auto data {fixture("gray-trns.png")};
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(image.width == 3 && image.height == 2);
        if (image.pixels.size() != 24) {
            EXPECT(image.pixels.size() == 24);
            return;
        }
        for (size_t i {0}; i < 6; ++i) {
            for (size_t c {0}; c < 3; ++c)
                EXPECT(image.pixels[i * 4 + c] == i * 40);
            EXPECT(image.pixels[i * 4 + 3] == (i == 2 ? 0 : 255));
        }
    }
    void checkPatches(const char* name, ImageFormat format, bool gray)
    {
        const auto data {fixture(name)};
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(image.width == 32 && image.height == 32 && image.format == format);
        if (image.pixels.size() != 32 * 32 * 4) {
            EXPECT(image.pixels.size() == 32 * 32 * 4);
            return;
        }
        const int expected[][3] {{32, 16, 240}, {80, 200, 8}, {220, 24, 12}, {6, 180, 210}};
        const int grayscale[] {88, 129, 43, 169};
        for (size_t i {0}; i < 4; ++i) {
            const size_t x {i % 2 ? 24U : 8U};
            const size_t y {i / 2 ? 24U : 8U};
            const size_t pos {(y * 32 + x) * 4};
            for (size_t c {0}; c < 3; ++c)
                EXPECT(std::abs(static_cast<int>(image.pixels[pos + c]) -
                                (gray ? grayscale[i] : expected[i][c])) <= 8);
            EXPECT(image.pixels[pos + 3] == 255);
        }
    }
    void jpegBaseline() { checkPatches("jpeg-baseline.jpg", ImageFormat::JPEG, false); }
    void jpegRecoverable(const char* name, bool fromFile, bool combineWarnings)
    {
        auto data {fixture(name)};
        if (combineWarnings && data.size() >= 2)
            data.resize(data.size() - 2);
        ImageBuffer image;
        std::string error;
        std::ostringstream diagnostics;
        const auto level {Log::getReportingLevel()};
        Log::setReportingLevel(LogDebug);
        auto* previous {std::cerr.rdbuf(diagnostics.rdbuf())};
        const std::string path {std::string {ES_CORE_SOURCE_DIR} + "/tests/data/imageio/" + name};
        const bool ok {fromFile ? ImageIO::loadFromFile(path, image, error) :
                                  ImageIO::loadFromMemory(data.data(), data.size(), image, error)};
        std::cerr.rdbuf(previous);
        Log::setReportingLevel(level);
        EXPECT(ok);
        EXPECT(image.width == 32 && image.height == 32 && image.format == ImageFormat::JPEG);
        const std::string output {diagnostics.str()};
        const auto first {output.find("JPEG decode warning")};
        EXPECT(first != std::string::npos);
        if (first != std::string::npos)
            EXPECT(output.find("JPEG decode warning", first + 1) == std::string::npos);
        if (fromFile)
            EXPECT(output.find(path) != std::string::npos);
        if (image.pixels.size() != 32 * 32 * 4) {
            EXPECT(image.pixels.size() == 32 * 32 * 4);
            return;
        }
        const int expected[][3] {{32, 16, 241}, {79, 200, 8}, {220, 24, 12}, {6, 180, 210}};
        for (size_t i {0}; i < 4; ++i) {
            const size_t x {i % 2 ? 24U : 8U}, y {i / 2 ? 24U : 8U};
            const size_t pos {(y * 32 + x) * 4};
            for (size_t c {0}; c < 3; ++c)
                EXPECT(std::abs(static_cast<int>(image.pixels[pos + c]) - expected[i][c]) <= 8);
            EXPECT(image.pixels[pos + 3] == 255);
        }
    }
    void jpegRecoverableMarkerPadding()
    {
        jpegRecoverable("jpeg-recoverable-marker-padding.jpg", true, false);
    }
    void jpegRecoverableEof() { jpegRecoverable("jpeg-recoverable-eof.jpg", false, false); }
    void jpegMultipleWarnings()
    {
        jpegRecoverable("jpeg-recoverable-marker-padding.jpg", false, true);
    }
    void jpegFatalHeader()
    {
        const unsigned char data[] {0xff, 0xd8, 0xff, 0xdb, 0x00, 0x02, 0xff, 0xd9};
        ImageBuffer image;
        std::string error;
        EXPECT(!ImageIO::loadFromMemory(data, sizeof(data), image, error));
        EXPECT(!error.empty() && image.width == 0 && image.height == 0 && image.pixels.empty());
    }
    void jpegProgressive() { checkPatches("jpeg-progressive.jpg", ImageFormat::JPEG, false); }
    void jpegGray() { checkPatches("jpeg-gray.jpg", ImageFormat::JPEG, true); }
    void jpegCmykAdobe() { checkPatches("jpeg-cmyk-adobe.jpg", ImageFormat::JPEG, false); }
    void jpegCmykPlain() { checkPatches("jpeg-cmyk-plain.jpg", ImageFormat::JPEG, false); }
    void jpegYcck()
    {
        const auto data {fixture("jpeg-ycck.jpg")};
        const unsigned char marker[] {'A', 'd', 'o', 'b', 'e'};
        const auto found {
            std::search(data.begin(), data.end(), std::begin(marker), std::end(marker))};
        EXPECT(found != data.end() && data.end() - found >= 12 && found[11] == 2);
        checkPatches("jpeg-ycck.jpg", ImageFormat::JPEG, false);
    }
    void webpLossy() { checkPatches("webp-lossy-patches.webp", ImageFormat::WebP, false); }
    void gifDisposals()
    {
        const auto data {fixture("gif-disposals.gif")};
        GifDecoder decoder;
        std::string error;
        EXPECT(decoder.open(data.data(), data.size(), error));
        EXPECT(decoder.width() == 3 && decoder.height() == 2 && decoder.frameCount() == 5);
        const unsigned int delays[] {3, 7, 12, 20, 9};
        for (size_t i {0}; i < 5; ++i)
            EXPECT(decoder.delayCentiseconds(i) == delays[i]);
        const unsigned char expected[][24] {
            {0, 0,   0,   0,   80,  200, 8,  255, 220, 24, 12,  255,
             6, 180, 210, 255, 150, 90,  35, 255, 190, 40, 230, 255},
            {0, 0,   0,   0,   80,  200, 8,  255, 80,  200, 8,   255,
             6, 180, 210, 255, 150, 90,  35, 255, 190, 40,  230, 255},
            {0, 0,   0,   0,   80,  200, 8,  255, 80,  200, 8,   255,
             6, 180, 210, 255, 220, 24,  12, 255, 190, 40,  230, 255},
            {0,   0,  0,  0,   80,  200, 8,  255, 80,  200, 8,   255,
             150, 90, 35, 255, 220, 24,  12, 255, 190, 40,  230, 255},
            {0, 0,   0,   0,   80, 200, 8, 255, 80,  200, 8,  255,
             6, 180, 210, 255, 0,  0,   0, 0,   150, 90,  35, 255},
        };
        for (size_t frame :
             {size_t {0}, size_t {1}, size_t {2}, size_t {3}, size_t {4}, size_t {1}}) {
            std::vector<unsigned char> pixels;
            EXPECT(decoder.frame(frame, pixels, error));
            if (pixels.size() != 24) {
                EXPECT(pixels.size() == 24);
                return;
            }
            for (size_t i {0}; i < 24; ++i)
                EXPECT(pixels[i] == expected[frame][i]);
        }
        // Compare cached reverse windows to the same independently specified disposal pixels,
        // including cache hits, backward jumps, and alternating direction boundaries.
        for (size_t frame : {4U, 3U, 2U, 1U, 0U, 4U, 0U, 3U, 2U}) {
            std::vector<unsigned char> pixels;
            EXPECT(decoder.frame(frame, pixels, error, true));
            EXPECT(pixels.size() == 24);
            if (pixels.size() == 24)
                EXPECT(std::equal(pixels.begin(), pixels.end(), std::begin(expected[frame])));
        }
    }
    void gifStaticTransparent()
    {
        const auto data {fixture("gif-disposals.gif")};
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(image.width == 3 && image.height == 2 && image.format == ImageFormat::GIF);
        if (image.pixels.size() != 24) {
            EXPECT(image.pixels.size() == 24);
            return;
        }
        const unsigned char expected[] {0, 0,   0,   0,   80,  200, 8,  255, 220, 24, 12,  255,
                                        6, 180, 210, 255, 150, 90,  35, 255, 190, 40, 230, 255};
        for (size_t i {0}; i < 24; ++i)
            EXPECT(image.pixels[i] == expected[i]);
    }
    void gifTimedPartialFrames()
    {
        const auto data {fixture("gif-timed-partial.gif")};
        GifDecoder decoder;
        std::string error;
        TestDirectory dir;
        EXPECT(!dir.path.empty());
        if (dir.path.empty())
            return;
        const auto path {dir.path / "playback.gif"};
        {
            std::ofstream out {path, std::ios::binary};
            out.write(reinterpret_cast<const char*>(data.data()), data.size());
        }
        EXPECT(decoder.openFile(path.string(), error));
        std::error_code ec;
        EXPECT(fs::remove(path, ec));
        EXPECT(decoder.frameCount() == 5);
        std::vector<uint32_t> delays;
        for (size_t i {0}; i < decoder.frameCount(); ++i)
            delays.push_back(decoder.delayCentiseconds(i));
        EXPECT((delays == std::vector<uint32_t> {20, 40, 60, 80, 100}));
        GifPlayback playback;
        playback.configure(delays, false, false, 0, 1.0f);
        for (size_t i {0}; i < 5; ++i) {
            EXPECT(playback.index() == i);
            EXPECT(playback.delay() == (i + 1) * 200);
            EXPECT(!playback.advance(playback.delay() - 1));
            EXPECT(playback.index() == i);
            EXPECT(playback.advance(1));
        }
        EXPECT(playback.index() == 0);
        playback.configure(delays, true, false, 0, 1.0f);
        for (size_t i {5}; i > 0; --i) {
            EXPECT(playback.index() == i - 1);
            EXPECT(playback.delay() == i * 200);
            playback.advance(playback.delay());
        }
        EXPECT(playback.index() == 4);
        playback.configure(delays, false, true, 0, 1.0f);
        for (size_t expected : {0U, 1U, 2U, 3U, 4U, 3U, 2U, 1U, 0U, 1U}) {
            EXPECT(playback.index() == expected);
            playback.advance(playback.delay());
        }
        playback.configure(delays, true, true, 0, 1.0f);
        for (size_t expected : {4U, 3U, 2U, 1U, 0U, 1U, 2U, 3U, 4U, 3U}) {
            EXPECT(playback.index() == expected);
            playback.advance(playback.delay());
        }
        playback.configure(delays, false, false, 1, 1.0f);
        playback.advance(2999);
        EXPECT(playback.index() == 4 && !playback.stopped());
        playback.advance(1);
        EXPECT(playback.index() == 4 && playback.stopped());
        playback.configure(delays, false, false, 1, 1.0f);
        EXPECT(playback.advance(10000));
        EXPECT(playback.stopped() && playback.index() == 4);
        playback.configure(delays, true, false, 1, 1.0f);
        EXPECT(playback.advance(10000));
        EXPECT(playback.stopped() && playback.index() == 0);
        playback.configure(delays, false, false, 1, 1.0f);
        playback.reset();
        EXPECT(playback.index() == 0 && !playback.stopped());
        playback.advance(1600);
        EXPECT(playback.index() == 3);
        std::vector<unsigned char> pixels;
        EXPECT(decoder.frame(playback.index(), pixels, error));
        const unsigned char expectedFrame[] {0,   0,   0,  0,   80,  200, 8,   255,
                                             80,  200, 8,  255, 150, 90,  35,  255,
                                             220, 24,  12, 255, 190, 40,  230, 255};
        EXPECT(pixels.size() == sizeof(expectedFrame));
        if (pixels.size() == sizeof(expectedFrame))
            EXPECT(std::equal(pixels.begin(), pixels.end(), std::begin(expectedFrame)));
        EXPECT(decoder.frame(4, pixels, error));
        const unsigned char expectedAfterDisposal[] {0, 0, 0, 0, 80, 200, 8, 255, 80, 200, 8, 255,
                                                      6, 180, 210, 255, 0, 0, 0, 0, 150, 90, 35, 255};
        EXPECT(pixels.size() == sizeof(expectedAfterDisposal));
        if (pixels.size() == sizeof(expectedAfterDisposal))
            EXPECT(std::equal(pixels.begin(), pixels.end(), std::begin(expectedAfterDisposal)));
        const auto replacement {fixture("gif-large-canvas.gif")};
        EXPECT(decoder.frame(4, pixels, error, true));
        EXPECT(decoder.cachedFrames() > 0);
        EXPECT(decoder.open(replacement.data(), replacement.size(), error));
        EXPECT(decoder.cachedFrames() == 0 && decoder.cachedBytes() == 0);
        EXPECT(decoder.frameCount() == 1 && decoder.width() == 640 && decoder.height() == 480);
        EXPECT(decoder.frame(0, pixels, error));
        EXPECT(pixels.size() == 640U * 480U * 4U);
        if (pixels.size() == 640U * 480U * 4U) {
            const size_t marker {(9U * 640U + 8U) * 4U};
            EXPECT(pixels[marker] == 80 && pixels[marker + 1] == 200 &&
                   pixels[marker + 2] == 8 && pixels[marker + 3] == 255);
        }
        const auto before {playback.index()};
        EXPECT(!playback.advance(1000, true));
        EXPECT(playback.index() == before);
        playback.advance(400);
        EXPECT(playback.index() == 4);
        playback.configure({0, 1, 101, 1000000000}, false, false, 0, 3.0f);
        for (unsigned int expected : {33U, 6U, 333U, 333U}) {
            EXPECT(playback.delay() == expected);
            playback.advance(playback.delay());
        }
        for (const bool reverse : {false, true}) {
            for (const unsigned int rounds : {1U, 2U}) {
                playback.configure(delays, reverse, true, rounds, 1.0f);
                std::vector<size_t> expected {reverse ? 4U : 0U};
                for (unsigned int round {0}; round < rounds; ++round) {
                    for (size_t step {1}; step <= 4; ++step)
                        expected.push_back(reverse ? 4 - step : step);
                    for (size_t step {1}; step <= 4; ++step)
                        expected.push_back(reverse ? step : 4 - step);
                }
                for (size_t i {0}; i < expected.size(); ++i) {
                    EXPECT(playback.index() == expected[i]);
                    EXPECT(!playback.stopped());
                    playback.advance(playback.delay());
                }
                EXPECT(playback.stopped());
                EXPECT(playback.index() == (reverse ? 4U : 0U));
            }
        }
        playback.configure({1}, false, false, 0, 100000.0f);
        EXPECT(playback.delay() == 1);
    }
    void gifReverseWindowBounds()
    {
        auto create = [](unsigned int width, unsigned int height) {
            std::vector<unsigned char> gif {'G','I','F','8','9','a',
                static_cast<unsigned char>(width), static_cast<unsigned char>(width >> 8),
                static_cast<unsigned char>(height), static_cast<unsigned char>(height >> 8),
                0x80,0,0, 0,0,0, 255,0,0};
            const unsigned char frame[] {0x21,0xf9,4,0,10,0,0,0,
                0x2c,0,0,0,0,1,0,1,0,0, 2,2,0x4c,1,0};
            for (unsigned int i {0}; i < 20; ++i)
                gif.insert(gif.end(), std::begin(frame), std::end(frame));
            gif.push_back(0x3b);
            return gif;
        };
        for (auto dimensions : {std::pair<unsigned int, unsigned int> {640,480}, {1280,720}}) {
            const auto data {create(dimensions.first, dimensions.second)};
            GifDecoder decoder;
            std::string error;
            std::vector<unsigned char> pixels;
            EXPECT(decoder.open(data.data(), data.size(), error));
            EXPECT(decoder.frameCount() == 20);
            EXPECT(decoder.frame(19, pixels, error, true));
            const size_t frameBytes {dimensions.first * dimensions.second * 4U};
            EXPECT(decoder.cachedFrames() == (dimensions.first == 640 ? 16U : 9U));
            EXPECT(decoder.cachedFrames() <= 16 && decoder.cachedFrames() < decoder.frameCount());
            EXPECT(decoder.cachedBytes() == decoder.cachedFrames() * frameBytes);
            EXPECT(decoder.cachedBytes() <= 32U * 1024U * 1024U);
            EXPECT(pixels.size() == frameBytes);
            if (pixels.size() == frameBytes)
                EXPECT(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 255 && pixels[3] == 255);
            EXPECT(decoder.frame(18, pixels, error, true) && decoder.lastFrameWasCacheHit());
            EXPECT(!decoder.frame(20, pixels, error, true) && pixels.empty());
        }
        // A structurally valid stream can still contain invalid LZW frame data. A failed
        // refill must discard the previous window and must never return its old pixels.
        auto corrupt {create(3, 2)};
        corrupt[corrupt.size() - 4] = 0xff;
        corrupt[corrupt.size() - 3] = 0xff;
        GifDecoder decoder;
        std::string error;
        std::vector<unsigned char> pixels;
        EXPECT(decoder.open(corrupt.data(), corrupt.size(), error));
        EXPECT(decoder.frame(18, pixels, error, true));
        EXPECT(decoder.cachedFrames() > 0);
        EXPECT(!decoder.frame(19, pixels, error, true));
        EXPECT(pixels.empty() && decoder.cachedFrames() == 0 && decoder.cachedBytes() == 0);
    }
    void gifSingleFrame()
    {
        const auto data {fixture("gif-large-canvas.gif")};
        GifDecoder decoder;
        std::string error;
        EXPECT(decoder.open(data.data(), data.size(), error));
        EXPECT(decoder.frameCount() == 1);
        GifPlayback playback;
        playback.configure({decoder.delayCentiseconds(0)}, true, true, 1, 1.0f);
        EXPECT(playback.index() == 0 && playback.stopped());
        EXPECT(!playback.advance(100000));
        std::vector<unsigned char> pixels;
        EXPECT(decoder.frame(0, pixels, error));
        EXPECT(pixels.size() == 640U * 480U * 4U);
        if (pixels.size() == 640U * 480U * 4U) {
            const size_t marker {(9U * 640U + 8U) * 4U};
            EXPECT(pixels[marker] == 80 && pixels[marker + 1] == 200 && pixels[marker + 2] == 8 &&
                   pixels[marker + 3] == 255);
        }
    }
    void gifMissingTrailer()
    {
        const auto valid {fixture("gif-disposals.gif")};
        EXPECT(!valid.empty() && valid.back() == 0x3b);
        if (valid.empty() || valid.back() != 0x3b)
            return;

        std::string error;
        ImageBuffer image;
        GifDecoder control;
        std::vector<unsigned char> pixels;
        EXPECT(ImageIO::loadFromMemory(valid.data(), valid.size(), image, error));
        EXPECT(image.width == 3 && image.height == 2 && image.pixels.size() == 24);
        if (image.pixels.size() == 24)
            EXPECT(image.pixels[4] == 80 && image.pixels[5] == 200 && image.pixels[6] == 8);
        EXPECT(control.open(valid.data(), valid.size(), error));
        EXPECT(control.frameCount() == 5 && control.frame(0, pixels, error));
        EXPECT(pixels == image.pixels);

        auto invalid {valid};
        invalid.pop_back();
        for (bool replaceTrailer : {false, true}) {
            if (replaceTrailer)
                invalid.push_back(0x00);
            EXPECT(!ImageIO::loadFromMemory(invalid.data(), invalid.size(), image, error));
            EXPECT(error == "Invalid or truncated GIF data");
            EXPECT(image.width == 0 && image.height == 0 && image.pixels.empty());
            GifDecoder decoder;
            EXPECT(!decoder.open(invalid.data(), invalid.size(), error));
            EXPECT(error == "Invalid or truncated GIF data" && decoder.frameCount() == 0);
            pixels.clear();
            EXPECT(!decoder.frame(0, pixels, error) && pixels.empty());
        }
    }
    void gifInvalid()
    {
        const unsigned char bytes[] {'G', 'I', 'F', '8', '9', 'a', 1};
        GifDecoder decoder;
        std::string error;
        EXPECT(!decoder.open(bytes, sizeof(bytes), error));
        EXPECT(!error.empty() && decoder.frameCount() == 0);
        std::vector<unsigned char> pixels;
        EXPECT(!decoder.frame(0, pixels, error));
        EXPECT(pixels.empty());
        GifPlayback playback;
        playback.configure({}, false, false, 1, 1.0f);
        EXPECT(playback.empty() && !playback.advance(100));
    }
    void gifInterlaced()
    {
        const auto data {fixture("gif-interlaced.gif")};
        EXPECT(data.size() > 13 + 768 + 18);
        if (data.size() <= 13 + 768 + 18)
            return;
        const size_t descriptor {13 + 768 + 8};
        EXPECT(data[descriptor] == 0x2c && (data[descriptor + 9] & 0x40));
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(image.width == 32 && image.height == 32 && image.pixels.size() == 4096);
        if (image.pixels.size() != 4096)
            return;
        const unsigned char expected[][3] {
            {80, 200, 8}, {220, 24, 12}, {6, 180, 210}, {150, 90, 35}};
        for (size_t i {0}; i < 4; ++i) {
            const size_t x {i % 2 ? 24U : 8U}, y {i / 2 ? 24U : 8U};
            const size_t pos {(y * 32 + x) * 4};
            for (size_t c {0}; c < 3; ++c)
                EXPECT(image.pixels[pos + c] == expected[i][c]);
            EXPECT(image.pixels[pos + 3] == 255);
        }
    }
    void checkGifCanvas(const char* name, size_t width, size_t height, size_t x, size_t y)
    {
        const auto data {fixture(name)};
        GifDecoder decoder;
        std::string error;
        EXPECT(decoder.open(data.data(), data.size(), error));
        EXPECT(decoder.width() == width && decoder.height() == height);
        std::vector<unsigned char> pixels;
        EXPECT(decoder.frame(0, pixels, error));
        EXPECT(pixels.size() == width * height * 4);
        if (pixels.size() == width * height * 4) {
            EXPECT(pixels[3] == 0);
            const size_t green {((y * width) + x + 1) * 4};
            const size_t magenta {(((y + 1) * width) + x + 2) * 4};
            EXPECT(pixels[green] == 80 && pixels[green + 1] == 200 && pixels[green + 2] == 8 &&
                   pixels[green + 3] == 255);
            EXPECT(pixels[magenta] == 190 && pixels[magenta + 1] == 40 &&
                   pixels[magenta + 2] == 230 && pixels[magenta + 3] == 255);
        }
    }
    void gifLogicalCanvas() { checkGifCanvas("gif-large-canvas.gif", 640, 480, 7, 9); }
    void gifWideCanvas() { checkGifCanvas("gif-wide-canvas.gif", 2049, 2, 7, 0); }
    void compatibilityTransform()
    {
        const auto data {fixture("asymmetric-rgba.png")};
        size_t width {0}, height {0};
        const auto pixels {ImageIO::loadFromMemoryRGBA32(data.data(), data.size(), width, height)};
        EXPECT(width == 3 && height == 2);
        if (pixels.size() != 24) {
            EXPECT(pixels.size() == 24);
            return;
        }
        const unsigned char expected[] {2,  45, 53,  64,  118, 71,  27, 200, 0,   0,  0,  0,
                                        32, 16, 240, 255, 40,  100, 4,  128, 220, 24, 12, 255};
        for (size_t i {0}; i < 24; ++i)
            EXPECT(pixels[i] == expected[i]);
    }
    void staticUploadTransform()
    {
        const auto data {fixture("asymmetric-rgba.png")};
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        const auto pixels {ImageIO::toTexturePixels(image)};
        const unsigned char expected[] {2,  45, 53,  64,  118, 71,  27, 200, 0,   0,  0,  0,
                                        32, 16, 240, 255, 40,  100, 4,  128, 220, 24, 12, 255};
        EXPECT(pixels.size() == sizeof(expected));
        if (pixels.size() == sizeof(expected))
            EXPECT(std::equal(pixels.begin(), pixels.end(), std::begin(expected)));
    }
    void textureDecodeErrorLog()
    {
        const unsigned char truncated[] {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
        std::ostringstream diagnostics;
        const auto level {Log::getReportingLevel()};
        Log::setReportingLevel(LogDebug);
        auto* previous {std::cerr.rdbuf(diagnostics.rdbuf())};
        TextureData texture {false};
        texture.initFromPath("broken.png");
        const bool ok {texture.initImageFromMemory(truncated, sizeof(truncated))};
        std::cerr.rdbuf(previous);
        Log::setReportingLevel(level);
        EXPECT(!ok);
        EXPECT(diagnostics.str().find("broken.png") != std::string::npos);
        EXPECT(diagnostics.str().find("PNG decode failed:") != std::string::npos);
    }
    void pngEncodeRoundtrip()
    {
        const auto data {fixture("asymmetric-rgba.png")};
        ImageBuffer image, decoded;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        TestDirectory dir;
        EXPECT(!dir.path.empty());
        if (dir.path.empty())
            return;
        const auto path {dir.path / "encoded.png"};
        EXPECT(ImageIO::saveToFile(path.string(), image, ImageFormat::PNG, 75, error));
        EXPECT(ImageIO::loadFromFile(path.string(), decoded, error));
        EXPECT(decoded.width == image.width && decoded.height == image.height);
        EXPECT(decoded.format == ImageFormat::PNG && decoded.pixels == image.pixels);
    }
    void lossyEncodeRoundtrip(ImageFormat format, int quality)
    {
        ImageBuffer image;
        image.width = image.height = 32;
        image.pixels.resize(32 * 32 * 4);
        const unsigned char colors[][3] {{32, 16, 240}, {80, 200, 8}, {220, 24, 12}, {6, 180, 210}};
        for (size_t y {0}; y < 32; ++y) {
            for (size_t x {0}; x < 32; ++x) {
                const size_t patch {(y / 16) * 2 + x / 16};
                const size_t pos {(y * 32 + x) * 4};
                for (size_t c {0}; c < 3; ++c)
                    image.pixels[pos + c] = colors[patch][c];
                image.pixels[pos + 3] = format == ImageFormat::WebP ? 80 + patch * 40 : 255;
            }
        }
        TestDirectory dir;
        EXPECT(!dir.path.empty());
        if (dir.path.empty())
            return;
        const auto path {dir.path / "encoded"};
        std::string error;
        EXPECT(ImageIO::saveToFile(path.string(), image, format, quality, error));
        std::ifstream in {path, std::ios::binary};
        const std::vector<unsigned char> data {std::istreambuf_iterator<char> {in}, {}};
        EXPECT(ImageIO::detectFormat(data.data(), data.size()) == format);
        if (format == ImageFormat::WebP) {
            const unsigned char marker[] {'V', 'P', '8', ' '};
            EXPECT(std::search(data.begin(), data.end(), std::begin(marker), std::end(marker)) !=
                   data.end());
        }
        else {
            bool baseline420 {false}, quality75 {false};
            for (size_t i {2}; i + 12 < data.size();) {
                if (data[i] != 0xff)
                    break;
                const unsigned char marker {data[i + 1]};
                if (marker == 0xda || marker == 0xd9)
                    break;
                const size_t length {(static_cast<size_t>(data[i + 2]) << 8) | data[i + 3]};
                if (length < 2 || length > data.size() - i - 2)
                    break;
                if (marker == 0xc0 && length >= 17)
                    baseline420 =
                        data[i + 11] == 0x22 && data[i + 14] == 0x11 && data[i + 17] == 0x11;
                if (marker == 0xdb && length >= 67 && data[i + 4] == 0)
                    quality75 = data[i + 5] == 8;
                i += 2 + length;
            }
            EXPECT(baseline420);
            EXPECT(quality75);
        }
        ImageBuffer decoded;
        EXPECT(ImageIO::loadFromFile(path.string(), decoded, error));
        EXPECT(decoded.width == 32 && decoded.height == 32 &&
               decoded.pixels.size() == image.pixels.size());
        if (decoded.pixels.size() != image.pixels.size())
            return;
        for (size_t i {3}; i < image.pixels.size(); i += 4)
            EXPECT(decoded.pixels[i] == image.pixels[i]);
        for (size_t p {0}; p < 4; ++p) {
            const size_t x {p % 2 ? 24U : 8U}, y {p / 2 ? 24U : 8U};
            const size_t pos {(y * 32 + x) * 4};
            for (size_t c {0}; c < 3; ++c)
                EXPECT(std::abs(static_cast<int>(decoded.pixels[pos + c]) -
                                image.pixels[pos + c]) <= 16);
            EXPECT(decoded.pixels[pos + 3] == image.pixels[pos + 3]);
        }
    }
    void jpegEncodeRoundtrip() { lossyEncodeRoundtrip(ImageFormat::JPEG, 75); }
    void webpEncodeRoundtrip() { lossyEncodeRoundtrip(ImageFormat::WebP, 75); }
    void webpEncodeQuality85() { lossyEncodeRoundtrip(ImageFormat::WebP, 85); }
    void unicodeAndReplace()
    {
        const auto data {fixture("asymmetric-rgba.png")};
        ImageBuffer image, decoded;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        TestDirectory dir;
        EXPECT(!dir.path.empty());
        if (dir.path.empty())
            return;
        const auto path {dir.path / fs::u8path(u8"obrázek-猫.png")};
        EXPECT(ImageIO::saveToFile(path.u8string(), image, ImageFormat::PNG, 75, error));
        EXPECT(ImageIO::loadFromFile(path.u8string(), decoded, error));
        EXPECT(decoded.pixels == image.pixels);
        const auto target {dir.path / "existing-directory"};
        EXPECT(fs::create_directory(target));
        const auto marker {target / "marker"};
        {
            std::ofstream out {marker};
            out << "preserved";
        }
        EXPECT(!ImageIO::saveToFile(target.string(), image, ImageFormat::PNG, 75, error));
        std::ifstream in {marker};
        std::string value;
        in >> value;
        EXPECT(value == "preserved");
        const auto existing {dir.path / "existing-file"};
        {
            std::ofstream out {existing};
            out << "original";
        }
        EXPECT(!ImageIO::saveToFile((existing / "child").string(), image, ImageFormat::PNG, 75,
                                    error));
        std::ifstream original {existing};
        original >> value;
        EXPECT(value == "original");
#if !defined(_WIN64)
        // Force a real temporary-file write failure while replacing an existing regular file.
        struct rlimit saved {};
        const bool gotLimit {getrlimit(RLIMIT_FSIZE, &saved) == 0};
        EXPECT(gotLimit);
        if (gotLimit) {
            struct rlimit limited {saved};
            limited.rlim_cur = 1;
            auto previous {std::signal(SIGXFSZ, SIG_IGN)};
            const bool installed {previous != SIG_ERR && setrlimit(RLIMIT_FSIZE, &limited) == 0};
            bool savedImage {false};
            if (installed)
                savedImage =
                    ImageIO::saveToFile(existing.string(), image, ImageFormat::PNG, 75, error);
            const bool restored {setrlimit(RLIMIT_FSIZE, &saved) == 0};
            if (previous != SIG_ERR)
                std::signal(SIGXFSZ, previous);
            EXPECT(installed && restored && !savedImage);
            std::ifstream after {existing};
            after >> value;
            EXPECT(value == "original");
        }
#endif
    }
#if !defined(_WIN64)
    void savePermissions()
    {
        const auto data {fixture("asymmetric-rgba.png")};
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        TestDirectory dir;
        EXPECT(!dir.path.empty());
        if (dir.path.empty())
            return;
        const auto path {dir.path / "permissions.png"};
        const mode_t originalMask {umask(0022)};
        const bool created {ImageIO::saveToFile(path.string(), image, ImageFormat::PNG, 75, error)};
        struct stat info {};
        const int firstStat {stat(path.c_str(), &info)};
        const mode_t newMode {info.st_mode & 0777};
        const int changed {chmod(path.c_str(), 0640)};
        const bool replaced {
            ImageIO::saveToFile(path.string(), image, ImageFormat::PNG, 75, error)};
        const int secondStat {stat(path.c_str(), &info)};
        const mode_t replacedMode {info.st_mode & 0777};
        umask(originalMask);
        EXPECT(created && firstStat == 0 && newMode == 0644);
        EXPECT(changed == 0 && replaced && secondStat == 0 && replacedMode == 0640);
    }
#endif
    void codecBounds()
    {
        ImageBuffer image;
        std::string error;
        auto data {fixture("too-many-pixels.png")};
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("pixel limit") != std::string::npos);
        data = fixture("too-wide.png");
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("PNG dimension limit") != std::string::npos);
        data = fixture("jpeg-baseline.jpg");
        size_t sof {2};
        while (sof + 9 < data.size() && data[sof] == 0xff && data[sof + 1] != 0xc0) {
            const size_t segment {(static_cast<size_t>(data[sof + 2]) << 8) | data[sof + 3]};
            if (segment < 2 || segment > data.size() - sof - 2)
                break;
            sof += segment + 2;
        }
        EXPECT(sof + 9 < data.size() && data[sof] == 0xff && data[sof + 1] == 0xc0);
        if (sof + 9 < data.size() && data[sof] == 0xff && data[sof + 1] == 0xc0) {
            data[sof + 7] = 0x20;
            data[sof + 8] = 0x01;
            EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
            EXPECT(error.find("JPEG dimension or pixel limit") != std::string::npos);
            data[sof + 5] = 0x10;
            data[sof + 6] = 0x00;
            data[sof + 7] = 0x10;
            data[sof + 8] = 0x01;
            EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
            EXPECT(error.find("JPEG dimension or pixel limit") != std::string::npos);
        }
        data = fixture("webp-animated-first.webp");
        const unsigned char vp8x[] {'V', 'P', '8', 'X'};
        const auto found {std::search(data.begin(), data.end(), std::begin(vp8x), std::end(vp8x))};
        EXPECT(found != data.end() && data.end() - found >= 18);
        if (found != data.end() && data.end() - found >= 18) {
            const size_t offset {static_cast<size_t>(found - data.begin())};
            data[offset + 12] = 0x00;
            data[offset + 13] = 0x20;
            data[offset + 14] = 0x00;
            EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
            EXPECT(error.find("WebP canvas dimension or pixel limit") != std::string::npos);
            data[offset + 12] = 0x00;
            data[offset + 13] = 0x10;
            data[offset + 15] = 0xff;
            data[offset + 16] = 0x0f;
            data[offset + 17] = 0x00;
            EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
            EXPECT(error.find("WebP canvas dimension or pixel limit") != std::string::npos);
        }
        data.assign(32U * 1024U * 1024U + 1, 0);
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("encoded byte limit") != std::string::npos);
        data.assign(16U * 1024U * 1024U + 1, 0);
        const unsigned char header[] {'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0, 0, 0};
        std::copy(std::begin(header), std::end(header), data.begin());
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("GIF encoded byte limit") != std::string::npos);
        auto gif = [](size_t count, unsigned int side) {
            std::vector<unsigned char> bytes {'G',
                                              'I',
                                              'F',
                                              '8',
                                              '9',
                                              'a',
                                              static_cast<unsigned char>(side & 255),
                                              static_cast<unsigned char>(side >> 8),
                                              static_cast<unsigned char>(side & 255),
                                              static_cast<unsigned char>(side >> 8),
                                              0,
                                              0,
                                              0};
            for (size_t i {0}; i < count; ++i) {
                const unsigned char descriptor[] {0x2c,
                                                  0,
                                                  0,
                                                  0,
                                                  0,
                                                  static_cast<unsigned char>(side & 255),
                                                  static_cast<unsigned char>(side >> 8),
                                                  static_cast<unsigned char>(side & 255),
                                                  static_cast<unsigned char>(side >> 8),
                                                  0,
                                                  2,
                                                  2,
                                                  0x44,
                                                  1,
                                                  0};
                bytes.insert(bytes.end(), std::begin(descriptor), std::end(descriptor));
            }
            bytes.push_back(0x3b);
            return bytes;
        };
        data = gif(4097, 1);
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("GIF frame count limit") != std::string::npos);
        data = gif(1, 4097);
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("GIF canvas dimension limit") != std::string::npos);
        data = gif(1, 2049);
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("GIF canvas pixel limit") != std::string::npos);
        data = gif(1, 1);
        data[18] = 1;
        data[19] = 16;
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("GIF frame canvas dimension or pixel limit") != std::string::npos);
        data = gif(65, 2048);
        EXPECT(!ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(error.find("GIF frame pixel limit") != std::string::npos);
    }
    void invalidAndTruncated()
    {
        ImageBuffer image;
        std::string error;
        const unsigned char invalid[] {1, 2, 3, 4};
        EXPECT(!ImageIO::loadFromMemory(invalid, sizeof(invalid), image, error));
        EXPECT(!error.empty());
        for (const char* name : {"asymmetric-rgb.png", "jpeg-baseline.jpg",
                                 "webp-lossless-alpha.webp", "gif-disposals.gif"}) {
            const auto data {fixture(name)};
            EXPECT(data.size() > 16);
            EXPECT(!ImageIO::loadFromMemory(data.data(), data.size() / 2, image, error));
            EXPECT(!error.empty());
        }
    }
    void signatureMismatch()
    {
        const auto data {fixture("asymmetric-rgb.png")};
        TestDirectory dir;
        EXPECT(!dir.path.empty());
        if (dir.path.empty())
            return;
        const auto path {dir.path / "wrong-extension.jpg"};
        {
            std::ofstream out {path, std::ios::binary};
            out.write(reinterpret_cast<const char*>(data.data()), data.size());
        }
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromFile(path.string(), image, error));
        EXPECT(image.format == ImageFormat::PNG && image.width == 3 && image.height == 2);
        EXPECT(image.pixels.size() == 24 && image.pixels[0] == 32 && image.pixels[2] == 240);
    }
    void rescaleTransform()
    {
        const auto data {fixture("asymmetric-rgb.png")};
        ImageBuffer image, scaled;
        std::string error;
        EXPECT(ImageIO::loadFromMemory(data.data(), data.size(), image, error));
        EXPECT(ImageIO::rescale(image, 3, 2, scaled, error));
        EXPECT(scaled.width == 3 && scaled.height == 2 && scaled.pixels == image.pixels);
    }
    void rescaleDownscale()
    {
        ImageBuffer image;
        image.width = image.height = 16;
        image.pixels.resize(16 * 16 * 4);
        const unsigned char colors[][3] {{30, 70, 120}, {85, 35, 60}, {50, 120, 40}, {110, 90, 25}};
        for (size_t y {0}; y < 16; ++y) {
            for (size_t x {0}; x < 16; ++x) {
                const size_t quadrant {(y / 8) * 2 + x / 8};
                const size_t pos {(y * 16 + x) * 4};
                for (size_t c {0}; c < 3; ++c)
                    image.pixels[pos + c] = colors[quadrant][c];
                image.pixels[pos + 3] = 255;
            }
        }
        for (const auto dimensions : {std::pair<size_t, size_t> {4, 4}, {5, 3}}) {
            ImageBuffer scaled;
            std::string error;
            const size_t width {dimensions.first}, height {dimensions.second};
            EXPECT(ImageIO::rescale(image, width, height, scaled, error));
            EXPECT(scaled.width == width && scaled.height == height &&
                   scaled.pixels.size() == width * height * 4);
            if (scaled.pixels.size() != width * height * 4)
                continue;
            // Eight levels allow bounded Lanczos edge mixing and swscale colour rounding.
            for (size_t quadrant {0}; quadrant < 4; ++quadrant) {
                const size_t x {quadrant % 2 ? width - 1 : 0};
                const size_t y {quadrant / 2 ? height - 1 : 0};
                const size_t pos {(y * width + x) * 4};
                for (size_t c {0}; c < 3; ++c)
                    EXPECT(std::abs(static_cast<int>(scaled.pixels[pos + c]) -
                                    colors[quadrant][c]) <= 8);
                EXPECT(scaled.pixels[pos + 3] == 255);
            }
        }
    }
    void rescaleAlphaEdge()
    {
        ImageBuffer image;
        image.width = 2;
        image.height = 1;
        image.format = ImageFormat::PNG;
        image.pixels = {0, 0, 255, 255, 255, 0, 0, 0};
        ImageBuffer scaled;
        std::string error;
        EXPECT(ImageIO::rescale(image, 8, 1, scaled, error));
        EXPECT(scaled.width == 8 && scaled.height == 1 && scaled.pixels.size() == 32);
        if (scaled.pixels.size() != 32)
            return;
        EXPECT(scaled.pixels[3] > 128);
        for (size_t i {0}; i < 8; ++i) {
            EXPECT(scaled.pixels[i * 4] == 0);
            EXPECT(scaled.pixels[i * 4 + 1] == 0);
            if (scaled.pixels[i * 4 + 3] > 16)
                EXPECT(scaled.pixels[i * 4 + 2] >= 250);
        }
        EXPECT(scaled.pixels[3] > scaled.pixels[7 * 4 + 3]);
    }
    void rescaleSkinny()
    {
        ImageBuffer image;
        image.width = 1;
        image.height = 7;
        image.pixels = std::vector<unsigned char>(28, 255);
        ImageBuffer scaled;
        std::string error;
        EXPECT(ImageIO::rescale(image, 1, 1, scaled, error));
        EXPECT(scaled.width == 1 && scaled.height == 1 && scaled.pixels.size() == 4);
        if (scaled.pixels.size() == 4)
            EXPECT(scaled.pixels[0] == 255 && scaled.pixels[1] == 255 && scaled.pixels[2] == 255 &&
                   scaled.pixels[3] == 255);
    }
    const TestHarness::Registrar rgbCase {"asymmetric-rgb", asymmetricRgb};
    const TestHarness::Registrar rgbaCase {"asymmetric-rgba", asymmetricRgba};
    const TestHarness::Registrar rgba16Case {"rgba16", rgba16};
    const TestHarness::Registrar adam7Case {"adam7", adam7};
    const TestHarness::Registrar grayCase {"gray-trns", grayTrns};
    const TestHarness::Registrar paletteCase {"palette-trns", paletteTrns};
    const TestHarness::Registrar webpCase {"webp-lossless-alpha", webpLosslessAlpha};
    const TestHarness::Registrar webpAnimatedCase {"webp-animated-first", webpAnimatedFirst};
    const TestHarness::Registrar gifCase {"gif-disposals", gifDisposals};
    const TestHarness::Registrar gifDisposalGolden {"gif-disposals-0-1-2-3", gifDisposals};
    const TestHarness::Registrar gifTimedCase {"gif-timed-partial-frames", gifTimedPartialFrames};
    const TestHarness::Registrar gifWindowBounds {"gif-reverse-window-bounds", gifReverseWindowBounds};
    const TestHarness::Registrar gifSingleCase {"gif-single-frame", gifSingleFrame};
    const TestHarness::Registrar gifInvalidCase {"gif-invalid", gifInvalid};
    const TestHarness::Registrar gifMissingTrailerCase {"gif-missing-trailer", gifMissingTrailer};
    const TestHarness::Registrar gifStaticCase {"gif-static-transparent", gifStaticTransparent};
    const TestHarness::Registrar gifInterlacedCase {"gif-interlaced", gifInterlaced};
    const TestHarness::Registrar gifCanvasCase {"gif-logical-canvas", gifLogicalCanvas};
    const TestHarness::Registrar gifWideCase {"gif-wide-canvas", gifWideCanvas};
    const TestHarness::Registrar transformCase {"compatibility-transform", compatibilityTransform};
    const TestHarness::Registrar staticUploadCase {"static-upload-transform",
                                                   staticUploadTransform};
    const TestHarness::Registrar textureErrorCase {"texture-decode-error-log",
                                                   textureDecodeErrorLog};
    const TestHarness::Registrar pngEncodeCase {"encode-png-roundtrip", pngEncodeRoundtrip};
    const TestHarness::Registrar jpegEncodeCase {"encode-jpeg-roundtrip", jpegEncodeRoundtrip};
    const TestHarness::Registrar webpEncodeCase {"encode-webp-roundtrip", webpEncodeRoundtrip};
    const TestHarness::Registrar webp85Case {"encode-webp-quality85", webpEncodeQuality85};
    const TestHarness::Registrar unicodeCase {"codec-unicode-replace", unicodeAndReplace};
#if !defined(_WIN64)
    const TestHarness::Registrar permissionsCase {"codec-save-permissions", savePermissions};
#endif
    const TestHarness::Registrar boundsCase {"codec-bounds", codecBounds};
    const TestHarness::Registrar invalidCase {"invalid-and-truncated", invalidAndTruncated};
    const TestHarness::Registrar signatureCase {"signature-mismatch", signatureMismatch};
    const TestHarness::Registrar rescaleCase {"rescale-transform", rescaleTransform};
    const TestHarness::Registrar downscaleCase {"rescale-downscale", rescaleDownscale};
    const TestHarness::Registrar edgeCase {"rescale-alpha-edge", rescaleAlphaEdge};
    const TestHarness::Registrar skinnyCase {"rescale-skinny", rescaleSkinny};
    const TestHarness::Registrar jpegBaselineCase {"jpeg-baseline", jpegBaseline};
    const TestHarness::Registrar jpegMarkerCase {"jpeg-recoverable-marker-padding",
                                                 jpegRecoverableMarkerPadding};
    const TestHarness::Registrar jpegEofCase {"jpeg-recoverable-eof", jpegRecoverableEof};
    const TestHarness::Registrar jpegWarningsCase {"jpeg-multiple-warnings", jpegMultipleWarnings};
    const TestHarness::Registrar jpegFatalCase {"jpeg-fatal-header", jpegFatalHeader};
    const TestHarness::Registrar jpegProgressiveCase {"jpeg-progressive", jpegProgressive};
    const TestHarness::Registrar jpegGrayCase {"jpeg-gray", jpegGray};
    const TestHarness::Registrar jpegCmykCase {"jpeg-cmyk-adobe", jpegCmykAdobe};
    const TestHarness::Registrar jpegCmykPlainCase {"jpeg-cmyk-plain", jpegCmykPlain};
    const TestHarness::Registrar jpegYcckCase {"jpeg-ycck", jpegYcck};
    const TestHarness::Registrar webpLossyCase {"webp-lossy-patches", webpLossy};
} // namespace
