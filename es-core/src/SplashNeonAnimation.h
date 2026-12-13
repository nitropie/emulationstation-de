//  SPDX-License-Identifier: MIT
//
//  ES-DE Frontend
//  SplashNeonAnimation.h
//
//  Controls left-to-right neon sign illumination and randomized frontier flicker
//  for the splash screen loading animation.
//

#ifndef ES_CORE_SPLASH_NEON_ANIMATION_H
#define ES_CORE_SPLASH_NEON_ANIMATION_H

#include <array>
#include <cstddef>
#include <cstdint>

class SplashNeonAnimation
{
public:
    struct Segment {
        float x0;
        float x1;
    };

    static constexpr std::size_t kSegmentCount {9};

    explicit SplashNeonAnimation(std::uint64_t seed = 0);

    void reset(std::uint64_t seed);

    static const std::array<Segment, kSegmentCount>& segments();

    // Returns per-segment lit intensity in [0.0f, 1.0f].
    std::array<float, kSegmentCount> evaluate(float progress,
                                              std::uint32_t timeMs,
                                              bool fullyLit = false) const;

    bool segmentFlickers(std::size_t index) const;

private:
    struct SegmentProfile {
        bool flickers {false};
        std::uint32_t phaseOffsetMs {0};
        std::uint32_t stepMs {70};
    };

    static std::uint64_t splitmix64(std::uint64_t& state);
    static float hashToUnitFloat(std::uint64_t seed, std::uint64_t a, std::uint64_t b);

    std::uint64_t mSeed {0};
    std::array<SegmentProfile, kSegmentCount> mProfiles;
};

#endif // ES_CORE_SPLASH_NEON_ANIMATION_H
