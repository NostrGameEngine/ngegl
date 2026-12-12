// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBGLESV2_COMPOSER_ADAPTIVERESOLUTION_H_
#define LIBGLESV2_COMPOSER_ADAPTIVERESOLUTION_H_

#include <algorithm>
#include <cmath>

namespace egl::composer
{
// elapsed spans two completed ends of frame, including every successful presentation in between.
class AdaptiveResolution
{
  public:
    float update(int width, int height, int surfaceWidth, int targetFps, double elapsed,
                 int presentations, float minimumRatio = 0)
    {
        if (width != mWidth || height != mHeight || surfaceWidth != mSurfaceWidth ||
            targetFps != mFps)
        {
            *this = {};
            mWidth = width;
            mHeight = height;
            mSurfaceWidth = surfaceWidth;
            mFps = targetFps;
            mScale = static_cast<float>(width) / surfaceWidth;
            return 1;
        }
        const float maximum = static_cast<float>(width) / surfaceWidth;
        const float floor = std::min(maximum, std::max(.30f, minimumRatio * maximum));
        mScale = std::max(floor, mScale);
        if (!std::isfinite(elapsed) || elapsed <= 0 || presentations <= 0)
            return mScale / maximum;

        // A suspended window cannot contribute minutes to a measurement window.
        elapsed = std::min(elapsed, 1.0);
        mTime += elapsed;
        observePresentationCount(presentations, maximum);
        if (mTime < mSettleUntil)
            return mScale / maximum;
        mWindowTime += elapsed;
        mPresentations += presentations;
        ++mIntervals;
        const double period = elapsed / presentations;
        if (period > mWorstPeriod)
        {
            mWorstPeriod = period;
            mWorstCount = presentations;
        }
        if (period * targetFps > 1.06)
            mSlow += presentations;
        if (mWindowTime < 1.5 || mIntervals < 12)
            return mScale / maximum;

        // A single streaming stall or a delayed resize must not drive the next allocation.
        const double load = targetFps * (mWindowTime - mWorstPeriod * mWorstCount) /
                            (mPresentations - mWorstCount);
        const bool overloaded = load > 1.06 && 4 * mSlow >= mPresentations;
        clearWindow();

        const float higher = std::min(maximum, mScale + .05f);
        const double growth = higher / mScale;
        const bool atTarget = !overloaded && load <= 1.04;
        const bool cadenceProbe = mScale < mCadenceProbeCeiling && atTarget;
        // Once the current size holds its budget for six seconds, retain that confidence
        // through a camera turn. Only a resize or a confirmed cadence change unlocks it.
        constexpr int settledWindows = 4;
        if (mOnBudgetWindows < settledWindows)
            mOnBudgetWindows = load <= 1.06 ? mOnBudgetWindows + 1 : 0;
        const int requiredSlowWindows = mOnBudgetWindows == settledWindows ? 4 : 2;
        mSlowWindows = overloaded ? std::min(requiredSlowWindows, mSlowWindows + 1) : 0;
        mLightWindows = !overloaded && load * growth * growth < .94
                            ? std::min(6, mLightWindows + 1) : 0;
        if (mLoadBeforeDrop > 0)
        {
            mUnhelpfulDrops = overloaded && load > .97 * mLoadBeforeDrop ? mUnhelpfulDrops + 1 : 0;
            if (mUnhelpfulDrops >= 2)
            {
                // A CPU- or refresh-bound scene may not respond to reducing pixel count.
                mDropAfter = mTime + 30;
                mUnhelpfulDrops = 0;
            }
            mLoadBeforeDrop = 0;
        }
        if (mScale > floor && mTime >= mDropAfter && mSlowWindows >= requiredSlowWindows)
        {
            // Pixel cost is roughly proportional to area. Quantize and bound each change.
            const float estimate = static_cast<float>(mScale / std::sqrt(load));
            const float step = std::clamp(std::round((mScale - estimate) / .05f), 1.f, 4.f);
            mScale = std::max(floor, mScale - step * .05f);
            mCadenceProbeCeiling = 0;
            mLoadBeforeDrop = load;
            mRaiseAfter = mTime + 12;
        }
        else if (higher > mScale && mTime >= mRaiseAfter &&
                 (mLightWindows >= 6 || cadenceProbe))
        {
            // A confirmed new cadence can justify a larger first trial. Subsequent
            // increases still require an independent window at the new resolution.
            mScale = cadenceProbe ? std::min(mScale + .10f, mCadenceProbeCeiling) : higher;
        }
        else
        {
            return mScale / maximum;
        }
        mLightWindows = mSlowWindows = mOnBudgetWindows = 0;
        // The frame following allocation can include shader compilation and GPU retirement.
        mSettleUntil = mTime + 1;
        return mScale / maximum;
    }

  private:
    void clearWindow()
    {
        mWindowTime = mWorstPeriod = 0;
        mIntervals = mPresentations = mWorstCount = mSlow = 0;
    }

    void observePresentationCount(int count, float maximum)
    {
        if (mCadence == 0)
            mCadence = count;
        if (count == mCadence)
        {
            mChangedIntervals = 0;
            return;
        }
        // The compositor presents one or two images per engine frame. A history reset,
        // resize, or occasional missed interpolation can briefly produce only one.
        if (++mChangedIntervals < 8)
            return;
        mCadenceProbeCeiling = 0;
        if (count > mCadence)
        {
            const float pixelBudgetRatio = static_cast<float>(count) / mCadence;
            const float estimate = .05f * std::round(mScale * std::sqrt(pixelBudgetRatio) / .05f);
            mCadenceProbeCeiling = std::min(maximum, estimate);
        }
        mCadence = count;
        mChangedIntervals = 0;
        clearWindow();
        mSlowWindows = mLightWindows = mOnBudgetWindows = mUnhelpfulDrops = 0;
        mLoadBeforeDrop = 0;
        mRaiseAfter = mDropAfter = mTime;
        mSettleUntil = mTime + 1;
    }

    int mCadence = 0, mChangedIntervals = 0;
    float mCadenceProbeCeiling = 0;
    int mWidth = 0, mHeight = 0, mSurfaceWidth = 0, mFps = 0;
    int mIntervals = 0, mPresentations = 0, mSlow = 0, mWorstCount = 0;
    int mSlowWindows = 0, mLightWindows = 0, mOnBudgetWindows = 0, mUnhelpfulDrops = 0;
    double mTime = 0, mSettleUntil = 1, mRaiseAfter = 0, mDropAfter = 0;
    double mLoadBeforeDrop = 0;
    double mWindowTime = 0, mWorstPeriod = 0;
    float mScale = 1;
};
}  // namespace egl::composer
#endif
