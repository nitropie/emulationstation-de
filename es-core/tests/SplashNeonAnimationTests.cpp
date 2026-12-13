//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SplashNeonAnimationTests.cpp
//
//  Test cases for the splash screen neon sign progression and frontier flicker animation.
//

#include "TestHarness.h"

#include "Settings.h"
#include "SplashNeonAnimation.h"
#include "Window.h"

#include "lunasvg.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

TEST_CASE(SplashNeonSegmentsTileUnitWidth)
{
    const auto& segments {SplashNeonAnimation::segments()};
    EXPECT(segments.front().x0 == 0.0f);
    EXPECT(segments.back().x1 == 1.0f);

    for (std::size_t i {0}; i < segments.size(); ++i) {
        EXPECT(segments[i].x0 < segments[i].x1);
        if (i > 0)
            EXPECT(std::fabs(segments[i].x0 - segments[i - 1].x1) < 1e-6f);
    }
}

TEST_CASE(SplashNeonProgressLightsLeftToRight)
{
    const SplashNeonAnimation anim {42ULL};

    const auto atStart {anim.evaluate(0.0f, 100U, false)};
    // Segments well ahead of the frontier are completely unlit at progress 0.
    for (std::size_t i {2}; i < SplashNeonAnimation::kSegmentCount; ++i)
        EXPECT(atStart[i] == 0.0f);

    const auto atHalf {anim.evaluate(0.5f, 100U, false)};
    // Segments strictly behind the frontier (frontier = 4.5 -> 0..3) are solidly lit.
    for (std::size_t i {0}; i < 4; ++i)
        EXPECT(atHalf[i] == 1.0f);
    // Segments well ahead of the frontier (6..8) remain unlit.
    for (std::size_t i {6}; i < SplashNeonAnimation::kSegmentCount; ++i)
        EXPECT(atHalf[i] == 0.0f);

    const auto atFull {anim.evaluate(1.0f, 100U, false)};
    for (float intensity : atFull)
        EXPECT(intensity == 1.0f);

    const auto reloading {anim.evaluate(0.0f, 100U, true)};
    for (float intensity : reloading)
        EXPECT(intensity == 1.0f);
}

TEST_CASE(SplashNeonFrontierMixesFlickeringAndSteadyCharacters)
{
    for (std::uint64_t seed {1}; seed <= 16; ++seed) {
        const SplashNeonAnimation anim {seed};
        std::size_t flickeringCount {0};
        std::size_t steadyCount {0};
        for (std::size_t i {0}; i < SplashNeonAnimation::kSegmentCount; ++i) {
            if (anim.segmentFlickers(i))
                ++flickeringCount;
            else
                ++steadyCount;
        }
        EXPECT(flickeringCount >= 2);
        EXPECT(steadyCount >= 2);
    }
}

TEST_CASE(SplashNeonFlickeringSegmentFlashesWhileSteadySegmentDoesNot)
{
    const SplashNeonAnimation anim {1337ULL};

    std::size_t flickeringIdx {SplashNeonAnimation::kSegmentCount};
    std::size_t steadyIdx {SplashNeonAnimation::kSegmentCount};
    for (std::size_t i {0}; i < SplashNeonAnimation::kSegmentCount; ++i) {
        if (anim.segmentFlickers(i) && flickeringIdx == SplashNeonAnimation::kSegmentCount)
            flickeringIdx = i;
        if (!anim.segmentFlickers(i) && steadyIdx == SplashNeonAnimation::kSegmentCount)
            steadyIdx = i;
    }
    EXPECT(flickeringIdx < SplashNeonAnimation::kSegmentCount);
    EXPECT(steadyIdx < SplashNeonAnimation::kSegmentCount);

    // Place the frontier midway through the flickering segment and sample over time.
    const float flickerProgress {(static_cast<float>(flickeringIdx) + 0.35f) /
                                 static_cast<float>(SplashNeonAnimation::kSegmentCount)};
    bool sawDark {false};
    bool sawBright {false};
    for (std::uint32_t t {0}; t < 3000U; t += 40U) {
        const float intensity {anim.evaluate(flickerProgress, t, false)[flickeringIdx]};
        EXPECT(intensity >= 0.0f && intensity <= 1.0f);
        if (intensity == 0.0f)
            sawDark = true;
        if (intensity >= 0.65f)
            sawBright = true;
    }
    EXPECT(sawDark);
    EXPECT(sawBright);

    // A non-flickering segment on the frontier stays constant across time for fixed progress.
    const float steadyProgress {(static_cast<float>(steadyIdx) + 0.5f) /
                                static_cast<float>(SplashNeonAnimation::kSegmentCount)};
    const float expectedSteady {anim.evaluate(steadyProgress, 0U, false)[steadyIdx]};
    EXPECT(expectedSteady > 0.0f && expectedSteady < 1.0f);
    for (std::uint32_t t {40U}; t < 1500U; t += 40U)
        EXPECT(anim.evaluate(steadyProgress, t, false)[steadyIdx] == expectedSteady);
}

TEST_CASE(SplashScreenStyleDefaultsToDefault)
{
    EXPECT(Settings::getInstance()->getString("SplashScreenStyle") == "default");
    EXPECT(Window::getSplashImagePath() == ":/graphics/splash.svg");

    Settings::getInstance()->setString("SplashScreenStyle", "nitropie-neon");
    EXPECT(Window::getSplashImagePath() == ":/graphics/splash_nitropie_neon.svg");

    Settings::getInstance()->setString("SplashScreenStyle", "default");
    EXPECT(Window::getSplashImagePath() == ":/graphics/splash.svg");
}

TEST_CASE(SplashNitropieNeonSvgRendersWithLunaSvg)
{
    const std::filesystem::path svgPath {std::filesystem::path {ES_CORE_SOURCE_DIR} /
                                         "../resources/graphics/splash_nitropie_neon.svg"};
    std::ifstream input {svgPath, std::ios::binary};
    EXPECT(input.is_open());

    std::ostringstream buffer;
    buffer << input.rdbuf();
    const std::string svgData {buffer.str()};
    EXPECT(!svgData.empty());

    const auto doc {lunasvg::Document::loadFromData(svgData)};
    EXPECT(doc != nullptr);
    if (doc != nullptr) {
        EXPECT(doc->width() == 1024.0);
        EXPECT(doc->height() == 512.0);
        const auto bitmap {doc->renderToBitmap(256, 128)};
        EXPECT(!bitmap.isNull());
    }
}
