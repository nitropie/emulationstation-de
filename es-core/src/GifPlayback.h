// SPDX-License-Identifier: MIT
// Clock-driven frame scheduling for GIF animations.
#ifndef ES_CORE_GIF_PLAYBACK_H
#define ES_CORE_GIF_PLAYBACK_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

class GifPlayback
{
public:
    void configure(const std::vector<uint32_t>& delaysCentiseconds,
                   bool reverse,
                   bool alternate,
                   unsigned int iterations,
                   float speed)
    {
        mDelays.clear();
        for (const uint32_t delay : delaysCentiseconds) {
            const uint32_t ms {
                delay == 0 ? 100U :
                             static_cast<uint32_t>(std::min<uint64_t>(
                                 1000, std::max<uint64_t>(20, static_cast<uint64_t>(delay) * 10)))};
            mDelays.push_back(
                std::max(1U, static_cast<unsigned int>(ms / (speed > 0.0f ? speed : 1.0f))));
        }
        mStartReverse = reverse;
        mAlternate = alternate;
        // Alternating theme iterations contain one traversal in each direction.
        mIterations = static_cast<uint64_t>(iterations) * (alternate ? 2U : 1U);
        mCycleDuration = 0;
        for (const auto delay : mDelays)
            mCycleDuration += delay;
        if (mAlternate && mDelays.size() > 1)
            mCycleDuration = mCycleDuration * 2 - mDelays.front() - mDelays.back();
        reset();
    }

    void reset()
    {
        mReverse = mStartReverse;
        mIndex = mDelays.empty() || !mReverse ? 0 : mDelays.size() - 1;
        mElapsed = 0;
        mCompleted = 0;
        mStopped = mDelays.size() <= 1;
    }

    bool advance(uint32_t delta, bool paused = false)
    {
        if (paused || mStopped || mDelays.empty())
            return false;
        const size_t initial {mIndex};
        mElapsed += delta;
        if (!mIterations && mCycleDuration && mElapsed >= mCycleDuration)
            mElapsed %= mCycleDuration;
        while (!mStopped && mElapsed >= mDelays[mIndex]) {
            mElapsed -= mDelays[mIndex];
            const bool endpoint {mReverse ? mIndex == 0 : mIndex + 1 == mDelays.size()};
            if (endpoint) {
                ++mCompleted;
                if (mIterations && mCompleted >= mIterations) {
                    mStopped = true;
                    mElapsed = 0;
                    break;
                }
                if (mAlternate) {
                    mReverse = !mReverse;
                    mIndex = mReverse ? mIndex - 1 : mIndex + 1;
                }
                else {
                    mIndex = mReverse ? mDelays.size() - 1 : 0;
                }
            }
            else {
                mIndex = mReverse ? mIndex - 1 : mIndex + 1;
            }
        }
        return mIndex != initial;
    }
    size_t index() const { return mIndex; }
    unsigned int delay() const { return mDelays.empty() ? 0 : mDelays[mIndex]; }
    bool stopped() const { return mStopped; }
    bool reverse() const { return mReverse; }
    bool empty() const { return mDelays.empty(); }

private:
    std::vector<unsigned int> mDelays;
    size_t mIndex {0};
    uint64_t mElapsed {0};
    uint64_t mCycleDuration {0};
    uint64_t mCompleted {0};
    uint64_t mIterations {0};
    bool mReverse {false};
    bool mStartReverse {false};
    bool mAlternate {false};
    bool mStopped {true};
};
#endif
