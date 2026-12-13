//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SplashNeonAnimation.cpp
//
//  Controls left-to-right neon sign illumination and randomized frontier flicker
//  for the splash screen loading animation.
//

#include "SplashNeonAnimation.h"

#include <algorithm>
#include <cmath>

namespace
{
    constexpr float kFrontierLead {0.75f};
    constexpr std::size_t kMinFlickeringSegments {2};
    constexpr std::size_t kMinSteadySegments {2};

    // Normalized horizontal slices aligned to the joystick and "NiTroPiE" glyphs in
    // splash_nitropie_neon.svg.
    constexpr std::array<SplashNeonAnimation::Segment, SplashNeonAnimation::kSegmentCount>
        kSegments {{
            {0.000f, 0.244f}, // Joystick + cord
            {0.244f, 0.336f}, // N
            {0.336f, 0.382f}, // i (cold)
            {0.382f, 0.459f}, // T
            {0.459f, 0.548f}, // r
            {0.548f, 0.658f}, // o
            {0.658f, 0.744f}, // P
            {0.744f, 0.793f}, // i (warm)
            {0.793f, 1.000f}, // E + tail
        }};
} // namespace

SplashNeonAnimation::SplashNeonAnimation(std::uint64_t seed) { reset(seed); }

std::uint64_t SplashNeonAnimation::splitmix64(std::uint64_t& state)
{
    state += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z {state};
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

float SplashNeonAnimation::hashToUnitFloat(std::uint64_t seed, std::uint64_t a, std::uint64_t b)
{
    std::uint64_t state {seed ^ (a * 0x9E3779B97F4A7C15ULL) ^ (b * 0xBF58476D1CE4E5B9ULL)};
    const std::uint64_t value {splitmix64(state)};
    return static_cast<float>(value >> 40U) / static_cast<float>(1ULL << 24U);
}

void SplashNeonAnimation::reset(std::uint64_t seed)
{
    mSeed = seed;
    std::uint64_t state {seed ^ 0xA0761D6478BD642FULL};

    std::size_t flickerCount {0};
    for (std::size_t i {0}; i < kSegmentCount; ++i) {
        const std::uint64_t r1 {splitmix64(state)};
        const std::uint64_t r2 {splitmix64(state)};
        const bool flickers {(r1 % 100U) < 60U};
        mProfiles[i].flickers = flickers;
        mProfiles[i].phaseOffsetMs = static_cast<std::uint32_t>(r2 % 311U);
        mProfiles[i].stepMs = 55U + static_cast<std::uint32_t>((r2 >> 16U) % 41U);
        if (flickers)
            ++flickerCount;
    }

    // Guarantee a mix so every startup has some flickering and some steady frontier characters.
    while (flickerCount < kMinFlickeringSegments) {
        const std::size_t idx {static_cast<std::size_t>(splitmix64(state) % kSegmentCount)};
        if (!mProfiles[idx].flickers) {
            mProfiles[idx].flickers = true;
            ++flickerCount;
        }
    }
    while (flickerCount > kSegmentCount - kMinSteadySegments) {
        const std::size_t idx {static_cast<std::size_t>(splitmix64(state) % kSegmentCount)};
        if (mProfiles[idx].flickers) {
            mProfiles[idx].flickers = false;
            --flickerCount;
        }
    }
}

const std::array<SplashNeonAnimation::Segment, SplashNeonAnimation::kSegmentCount>&
SplashNeonAnimation::segments()
{
    return kSegments;
}

bool SplashNeonAnimation::segmentFlickers(std::size_t index) const
{
    return index < kSegmentCount ? mProfiles[index].flickers : false;
}

std::array<float, SplashNeonAnimation::kSegmentCount> SplashNeonAnimation::evaluate(
    float progress, std::uint32_t timeMs, bool fullyLit) const
{
    std::array<float, kSegmentCount> intensities {};

    if (fullyLit || progress >= 1.0f) {
        intensities.fill(1.0f);
        return intensities;
    }

    const float clampedProgress {std::clamp(progress, 0.0f, 1.0f)};
    const float frontier {clampedProgress * static_cast<float>(kSegmentCount)};

    for (std::size_t i {0}; i < kSegmentCount; ++i) {
        const float localProgress {frontier - static_cast<float>(i)};

        if (localProgress >= 1.0f) {
            intensities[i] = 1.0f;
            continue;
        }

        if (localProgress <= -kFrontierLead) {
            intensities[i] = 0.0f;
            continue;
        }

        const SegmentProfile& profile {mProfiles[i]};
        if (!profile.flickers) {
            if (localProgress <= 0.0f) {
                intensities[i] = 0.0f;
            }
            else {
                // Smooth ramp-on for non-flickering characters.
                intensities[i] = std::clamp(0.25f + 0.75f * localProgress, 0.0f, 1.0f);
            }
            continue;
        }

        const std::uint64_t bucket {
            static_cast<std::uint64_t>(timeMs + profile.phaseOffsetMs) /
            static_cast<std::uint64_t>(profile.stepMs)};
        const float sample {hashToUnitFloat(mSeed, i, bucket)};
        const float strikeProb {
            std::clamp((localProgress + kFrontierLead) / (1.0f + kFrontierLead), 0.18f, 0.85f)};

        if (sample < strikeProb) {
            const float levelSample {hashToUnitFloat(mSeed ^ 0x517CC1B727220A95ULL, i, bucket)};
            intensities[i] = 0.65f + 0.35f * levelSample;
        }
        else {
            intensities[i] = 0.0f;
        }
    }

    return intensities;
}
