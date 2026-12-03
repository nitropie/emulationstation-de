// SPDX-License-Identifier: MIT
// Miximage generation against fixed pristine FreeImage reference pixels.

#include "ImageIO.h"
#include "MiximageGenerator.h"
#include "Settings.h"
#include "SystemData.h"
#include "TestHarness.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <string>

namespace
{
    namespace fs = std::filesystem;
    void checkMiximage(bool fallback, bool webp, int corrupt = 0)
    {
        const fs::path root {fs::temp_directory_path() / "esde-miximage-test"};
        fs::remove_all(root);
        fs::create_directories(root / "roms");
        const fs::path rom {root / "roms/Game.sfc"};
        {
            std::ofstream out {rom};
        }
        auto* env = new SystemEnvironmentData;
        env->mStartPath = (root / "roms").string();
        env->mSearchExtensions = {".sfc"};
        env->mLaunchCommands = {{"%EMULATOR% %ROM%", "Test"}};
        Settings::getInstance()->setString("MediaDirectory", (root / "media").string());
        Settings::getInstance()->setString("MiximageResolution", "640x480");
        Settings::getInstance()->setString("MiximageFileFormat", webp ? "webp" : "png");
        Settings::getInstance()->setBool("MiximageOverwrite", true);
        Settings::getInstance()->setBool("MiximageIncludeMarquee", true);
        Settings::getInstance()->setBool("MiximageIncludeBox", true);
        Settings::getInstance()->setBool("MiximageCoverFallback", true);
        Settings::getInstance()->setBool("MiximageIncludePhysicalMedia", true);
        Settings::getInstance()->setBool("MiximageRotateHorizontalBoxes", false);
        Settings::getInstance()->setBool("MiximageRemoveLetterboxes", false);
        Settings::getInstance()->setBool("MiximageRemovePillarboxes", false);
        SystemData system {"snes", "Snes", "Snes", env, "snes", false, false};
        FileData game {GAME, rom.string(), system.getSystemEnvData(), &system};
        const auto copy = [&](const char* kind, const char* name) {
            const fs::path directory {root / "media/snes" / kind};
            fs::create_directories(directory);
            fs::copy_file(fs::path {ES_APP_TEST_DATA_DIR} / "imageio" / name,
                          directory / "Game.png");
        };
        copy("screenshots", "screenshot.png");
        copy("marquees", "marquee.png");
        copy("physicalmedia", "physical.png");
        copy("covers", "cover.png");
        if (!fallback)
            copy("3dboxes", "box.png");
        if (corrupt) {
            const char* kind {corrupt == 1 ? "screenshots" :
                              corrupt == 4 ? "3dboxes" :
                              corrupt == 5 ? "covers" :
                              corrupt == 6 ? "physicalmedia" :
                                             "marquees"};
            const fs::path damaged {root / "media/snes" / kind / "Game.png"};
            std::ofstream out {damaged, std::ios::binary | std::ios::trunc};
            if (corrupt >= 3) {
                const unsigned char signature[] {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
                out.write(reinterpret_cast<const char*>(signature), sizeof(signature));
            }
            out << std::string(100, 'x');
        }
        if (corrupt == 1) {
            fs::create_directories(root / "media/snes/miximages");
            std::ofstream out {root / "media/snes/miximages/Game.png", std::ios::binary};
            out << "previous miximage";
        }
        std::string message;
        MiximageGenerator generator {&game, message};
        std::promise<bool> promise;
        auto future {promise.get_future()};
        generator.startThread(&promise);
        const bool failed {future.get()};
        EXPECT(failed == (corrupt == 1));
        const char* messages[] {"",
                                "",
                                "",
                                "Error loading marquee image, corrupt file?",
                                "Error loading 3d box image, corrupt file?",
                                "Error loading box cover image, corrupt file?",
                                "Error loading physical media image, corrupt file?"};
        if (corrupt >= 2)
            EXPECT(message == messages[corrupt]);
        const fs::path output {root / "media/snes/miximages" / (webp ? "Game.webp" : "Game.png")};
        if (corrupt == 1) {
            std::ifstream original {root / "media/snes/screenshots/Game.png", std::ios::binary};
            const std::string originalBytes {std::istreambuf_iterator<char> {original}, {}};
            std::ifstream previous {output, std::ios::binary};
            const std::string previousBytes {std::istreambuf_iterator<char> {previous}, {}};
            EXPECT(originalBytes == std::string(100, 'x'));
            EXPECT(previousBytes == "previous miximage");
            std::error_code ec;
            fs::remove_all(root, ec);
            return;
        }
        if (const char* captureDir {corrupt == 0 ? std::getenv("ES_DE_TEST_IMAGE_OUTPUTS") :
                                                   nullptr}) {
            const fs::path captured {
                fs::path {captureDir} /
                (std::string {fallback ? "fallback." : "all."} + (webp ? "webp" : "png"))};
            fs::create_directories(captured.parent_path());
            fs::copy_file(output, captured, fs::copy_options::overwrite_existing);
        }
        ImageBuffer image;
        std::string error;
        EXPECT(ImageIO::loadFromFile(output.string(), image, error));
        EXPECT(image.width == 640 && image.height == 480);
        EXPECT(image.format == (webp ? ImageFormat::WebP : ImageFormat::PNG));
        const unsigned int xs[] {260, 380, 580, 50, 210, 600};
        const unsigned int ys[] {200, 200, 50, 400, 400, 450};
        unsigned char expected[][4] {{220, 30, 20, 255},
                                     {20, 40, 220, 255},
                                     {250, 160, 20, 255},
                                     {20, static_cast<unsigned char>(fallback ? 180 : 200),
                                      static_cast<unsigned char>(fallback ? 210 : 50), 255},
                                     {180, 30, 200, 255},
                                     {0, 0, 0, 0}};
        if (corrupt == 2 || corrupt == 3) {
            // The pristine generator shows the blue screenshot beneath a skipped marquee.
            expected[2][0] = 20;
            expected[2][1] = 40;
            expected[2][2] = 220;
        }
        if (corrupt == 4 || corrupt == 5) {
            expected[3][0] = 180;
            expected[3][1] = 30;
            expected[3][2] = 200;
        }
        if (image.pixels.size() == 640 * 480 * 4) {
            for (size_t i {0}; i < 6; ++i) {
                // Without a box the physical-media overlay moves left as well.
                if ((corrupt == 4 || corrupt == 5) && i == 4)
                    continue;
                if (corrupt == 6 && i == 4)
                    continue;
                const size_t p {(ys[i] * 640 + xs[i]) * 4};
                for (size_t c {0}; c < 3; ++c)
                    EXPECT(std::abs(static_cast<int>(image.pixels[p + 2 - c]) - expected[i][c]) <=
                           (webp ? 16 : 0));
                EXPECT(image.pixels[p + 3] == expected[i][3]);
            }
        }
        else {
            EXPECT(image.pixels.size() == 640 * 480 * 4);
        }
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void allPng() { checkMiximage(false, false); }
    void allWebp() { checkMiximage(false, true); }
    void fallbackPng() { checkMiximage(true, false); }
    void fallbackWebp() { checkMiximage(true, true); }
    void invalidScreenshot() { checkMiximage(false, false, 1); }
    void invalidOptional() { checkMiximage(false, false, 2); }
    void invalidOptionalMessage()
    {
        checkMiximage(false, false, 3);
        checkMiximage(false, false, 4);
        checkMiximage(true, false, 5);
        checkMiximage(false, false, 6);
    }
    const TestHarness::Registrar allPngCase {"miximage-all-overlays-png", allPng};
    const TestHarness::Registrar allWebpCase {"miximage-all-overlays-webp85", allWebp};
    const TestHarness::Registrar fallbackPngCase {"miximage-cover-fallback-png", fallbackPng};
    const TestHarness::Registrar fallbackWebpCase {"miximage-cover-fallback-webp85", fallbackWebp};
    const TestHarness::Registrar invalidScreenshotCase {"miximage-invalid-screenshot",
                                                        invalidScreenshot};
    const TestHarness::Registrar invalidOptionalCase {"miximage-invalid-optional-skip",
                                                      invalidOptional};
    const TestHarness::Registrar invalidOptionalMessageCase {"miximage-invalid-optional-message",
                                                             invalidOptionalMessage};
} // namespace
