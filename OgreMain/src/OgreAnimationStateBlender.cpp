/*
-----------------------------------------------------------------------------
This source file is part of OGRE
    (Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org/

Copyright (c) 2000-2014 Torus Knot Software Ltd

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
-----------------------------------------------------------------------------
*/
#include "OgreStableHeaders.h"
#include "OgreAnimationStateBlender.h"

#include "OgreAnimationState.h"
#include "OgreBone.h"
#include "OgreEntity.h"
#include "OgreSkeletonInstance.h"

#include <algorithm>
#include <cmath>

namespace Ogre
{
    namespace
    {
        const Real kMinimumFadeDuration = 1e-4f;

        Real smoothStep01(Real t)
        {
            t = Math::Clamp(t, Real(0), Real(1));
            return t * t * (Real(3) - Real(2) * t);
        }
    }

    AnimationStateBlender::AnimationStateBlender(Entity* entity)
        : AnimationStateBlender(entity, Settings())
    {
    }

    AnimationStateBlender::AnimationStateBlender(Entity* entity, const Settings& settings)
        : AnimationStateBlender(entity ? entity->getSkeleton() : nullptr,
                                entity ? entity->getAllAnimationStates() : nullptr, settings)
    {
    }

    AnimationStateBlender::AnimationStateBlender(Skeleton* skeleton, AnimationStateSet* states)
        : AnimationStateBlender(skeleton, states, Settings())
    {
    }

    AnimationStateBlender::AnimationStateBlender(Skeleton* skeleton, AnimationStateSet* states,
                                                 const Settings& settings)
        : mSkeleton(skeleton)
        , mStates(states)
        , mSettings(settings)
        , mTarget(nullptr)
        , mElapsed(0.0)
        , mDuration(0.0f)
        , mTransitioning(false)
        , mPoseMode(false)
    {
        if (mSettings.maxActiveStates < 2)
            mSettings.maxActiveStates = 2;
        if (!std::isfinite(mSettings.weightEpsilon) || mSettings.weightEpsilon < 0.0f)
            mSettings.weightEpsilon = 1e-5f;
        if (!std::isfinite(mSettings.defaultFadeDuration) || mSettings.defaultFadeDuration < 0.0f)
            mSettings.defaultFadeDuration = 0.0f;
        if (!std::isfinite(mSettings.maximumFadeDuration))
            mSettings.maximumFadeDuration = 10.0f;

        mEntries.reserve(mSettings.maxActiveStates + 1);
    }

    AnimationStateBlender::~AnimationStateBlender()
    {
        if (mSkeleton && mPoseMode)
        {
            // Never leave a transient pose installed after the controller disappears.
            mSkeleton->_clearAnimationPoseOverride();
        }
    }

    Real AnimationStateBlender::resolveFadeDuration(Real requested) const
    {
        Real duration = requested;
        if (!std::isfinite(duration) || duration < 0.0f)
            duration = mSettings.defaultFadeDuration;

        Real maximum = mSettings.maximumFadeDuration;
        if (!std::isfinite(maximum) || maximum <= 0.0f)
            maximum = kMinimumFadeDuration;

        const Real minimum = std::min(kMinimumFadeDuration, maximum);
        return Math::Clamp(duration, minimum, maximum);
    }

    bool AnimationStateBlender::isValidAnimation(const String& animationName) const
    {
        if (!mSkeleton || !mStates || !mStates->hasAnimationState(animationName))
            return false;

        return isManaged(mStates->getAnimationState(animationName));
    }

    bool AnimationStateBlender::isManaged(AnimationState* state) const
    {
        if (!state)
            return false;
        if (mSettings.managedAnimations.empty())
            return true;

        return std::find(mSettings.managedAnimations.begin(),
                         mSettings.managedAnimations.end(),
                         state->getAnimationName()) != mSettings.managedAnimations.end();
    }

    AnimationStateBlender::Entry* AnimationStateBlender::findEntry(AnimationState* state)
    {
        for (auto& entry : mEntries)
        {
            if (entry.state == state)
                return &entry;
        }
        return nullptr;
    }

    const AnimationStateBlender::Entry* AnimationStateBlender::findEntry(AnimationState* state) const
    {
        for (const auto& entry : mEntries)
        {
            if (entry.state == state)
                return &entry;
        }
        return nullptr;
    }

    void AnimationStateBlender::appendCurrentlyEnabledStates(void)
    {
        for (AnimationState* state : mStates->getEnabledAnimationStates())
        {
            if (!isManaged(state) || findEntry(state))
                continue;
            if (state->getWeight() <= mSettings.weightEpsilon)
                continue;

            Entry entry;
            entry.state = state;
            entry.baseWeight = state->getWeight();
            entry.weight = state->getWeight();
            entry.speed = 1.0f;
            mEntries.push_back(entry);
        }
    }

    void AnimationStateBlender::rebaseWeights(void)
    {
        for (auto& entry : mEntries)
            entry.baseWeight = entry.weight;

        appendCurrentlyEnabledStates();

    }

    void AnimationStateBlender::setTargetWeight(Real weight)
    {
        if (!mTarget)
            return;

        mTarget->setWeight(weight);
        if (!mTarget->getEnabled())
            mTarget->setEnabled(true);
    }

    void AnimationStateBlender::applyWeights(Real alpha)
    {
        const Real remainder = Real(1) - alpha;

        for (auto& entry : mEntries)
        {
            Real weight;
            if (entry.state == mTarget)
                weight = entry.baseWeight * remainder + alpha;
            else
                weight = entry.baseWeight * remainder;

            weight = Math::Clamp(weight, Real(0), Real(1));
            entry.weight = weight;
            entry.state->setWeight(weight);

            if (entry.state == mTarget)
            {
                if (!entry.state->getEnabled())
                    entry.state->setEnabled(true);
            }
            else if (weight <= 0.0f)
            {
                entry.state->setEnabled(false);
            }
        }

        if (mTarget && !findEntry(mTarget))
            setTargetWeight(alpha);
    }

    void AnimationStateBlender::advanceAnimations(Real deltaSeconds)
    {
        if (deltaSeconds <= 0.0f)
            return;

        for (auto& entry : mEntries)
        {
            if (entry.state->getEnabled())
                entry.state->addTime(deltaSeconds * entry.speed);
        }
    }

    void AnimationStateBlender::captureCurrentPose(void)
    {
        mSkeleton->setAnimationState(*mStates);

        const size_t boneCount = mSkeleton->getNumBones();
        mPoseFrom.resize(boneCount);
        for (size_t i = 0; i < boneCount; ++i)
        {
            Bone* bone = mSkeleton->getBone(static_cast<unsigned short>(i));
            Skeleton::BonePose& pose = mPoseFrom[i];
            pose.position = bone->getPosition();
            pose.orientation = bone->getOrientation();
            pose.scale = bone->getScale();
        }
    }

    bool AnimationStateBlender::enterPoseFallback(AnimationState* target, Real fadeDuration,
                                                   Real speed)
    {
        captureCurrentPose();

        for (auto& entry : mEntries)
        {
            if (entry.state == target)
                continue;
            entry.state->setWeight(0.0f);
            entry.state->setEnabled(false);
        }

        target->setWeight(1.0f);
        if (!target->getEnabled())
            target->setEnabled(true);

        mEntries.clear();
        Entry entry;
        entry.state = target;
        entry.baseWeight = 1.0f;
        entry.weight = 1.0f;
        entry.speed = speed;
        mEntries.push_back(entry);

        mTarget = target;
        mTargetName = target->getAnimationName();
        mElapsed = 0.0;
        mDuration = fadeDuration;
        mTransitioning = true;
        mPoseMode = true;

        mSkeleton->_setAnimationPoseOverride(mPoseFrom.data(), mPoseFrom.size());
        mSkeleton->_setAnimationPoseOverrideWeight(0.0f);
        return true;
    }

    bool AnimationStateBlender::play(const String& animationName, Real fadeDuration, bool loop)
    {
        PlayOptions options;
        options.fadeDuration = fadeDuration;
        options.loop = loop;
        return play(animationName, options);
    }

    bool AnimationStateBlender::play(const String& animationName, const PlayOptions& options)
    {
        if (!isValid() || !isValidAnimation(animationName))
            return false;
        if (!std::isfinite(options.fadeDuration) && options.fadeDuration != -1.0f)
            return false;
        if (!std::isfinite(options.speed) || options.speed <= 0.0f)
            return false;

        AnimationState* target = mStates->getAnimationState(animationName);
        const Real fadeDuration = resolveFadeDuration(options.fadeDuration);

        if (target == mTarget && mTransitioning)
            return true;
        if (target == mTarget && !mTransitioning)
        {
            target->setLoop(options.loop);
            if (Entry* entry = findEntry(target))
                entry->speed = options.speed;
            return true;
        }

        if (mPoseMode)
        {
            const bool targetWasActive = target->getEnabled() && target->getWeight() > 0.0f;
            if (!targetWasActive)
                target->setTimePosition(0.0f);
            target->setLoop(options.loop);
            return enterPoseFallback(target, fadeDuration, options.speed);
        }

        rebaseWeights();

        const bool targetWasActive = findEntry(target) != nullptr;
        if (!targetWasActive)
        {
            target->setTimePosition(0.0f);
            target->setWeight(0.0f);
            target->setLoop(options.loop);
            target->setEnabled(true);

            Entry entry;
            entry.state = target;
            entry.baseWeight = 0.0f;
            entry.weight = 0.0f;
            entry.speed = options.speed;
            mEntries.push_back(entry);
        }
        else
        {
            target->setLoop(options.loop);
            Entry* entry = findEntry(target);
            entry->speed = options.speed;
        }

        // Remove states that made no contribution at the instant of the switch.
        // Their weight is already zero, so removing them cannot change the pose.
        for (size_t i = 0; i < mEntries.size();)
        {
            Entry& entry = mEntries[i];
            if (entry.state == target || entry.baseWeight > mSettings.weightEpsilon)
            {
                ++i;
                continue;
            }

            entry.state->setWeight(0.0f);
            entry.state->setEnabled(false);
            mEntries.erase(mEntries.begin() + i);
        }

        const size_t projectedStates = mEntries.size();
        if (projectedStates > mSettings.maxActiveStates)
            return enterPoseFallback(target, fadeDuration, options.speed);

        mTarget = target;
        mTargetName = animationName;
        mElapsed = 0.0;
        mDuration = fadeDuration;
        mTransitioning = true;
        mPoseMode = false;

        // The target enters with exactly its old weight, usually zero. This makes
        // the switch a no-op for the pose even before any fade time has elapsed.
        applyWeights(0.0f);
        return true;
    }

    Real AnimationStateBlender::currentAlpha(void) const
    {
        if (!mTransitioning)
            return mTarget ? 1.0f : 0.0f;
        if (mDuration <= 0.0f)
            return 1.0f;
        return smoothStep01(static_cast<Real>(mElapsed / mDuration));
    }

    Real AnimationStateBlender::getTransitionProgress(void) const
    {
        if (!mTransitioning)
            return mTarget ? 1.0f : 0.0f;
        if (mDuration <= 0.0f)
            return 1.0f;
        return Math::Clamp(static_cast<Real>(mElapsed / mDuration), Real(0), Real(1));
    }

    void AnimationStateBlender::update(Real deltaSeconds)
    {
        if (!isValid() || !std::isfinite(deltaSeconds) || deltaSeconds < 0.0f)
            return;

        if (!mTransitioning)
        {
            advanceAnimations(deltaSeconds);
            return;
        }

        mElapsed = std::min<double>(mElapsed + deltaSeconds, mDuration);
        const Real alpha = currentAlpha();

        advanceAnimations(deltaSeconds);

        if (mPoseMode)
        {
            mSkeleton->_setAnimationPoseOverrideWeight(alpha);
        }
        else
        {
            applyWeights(alpha);
        }

        if (alpha >= 1.0f)
            finishImmediately();
    }

    void AnimationStateBlender::finishImmediately(void)
    {
        Real targetSpeed = 1.0f;
        if (mTarget)
        {
            if (const Entry* entry = findEntry(mTarget))
                targetSpeed = entry->speed;
        }

        for (auto& entry : mEntries)
        {
            if (entry.state == mTarget)
                continue;
            entry.state->setWeight(0.0f);
            entry.state->setEnabled(false);
        }

        mEntries.clear();
        if (mTarget)
        {
            setTargetWeight(1.0f);

            Entry entry;
            entry.state = mTarget;
            entry.baseWeight = 1.0f;
            entry.weight = 1.0f;
            entry.speed = targetSpeed;
            mEntries.push_back(entry);
        }

        mPoseMode = false;
        mTransitioning = false;
        mElapsed = mDuration;
        if (mSkeleton)
            mSkeleton->_clearAnimationPoseOverride();
    }

    void AnimationStateBlender::stop(Real fadeDuration)
    {
        if (!isValid())
            return;

        const Real duration = resolveFadeDuration(fadeDuration);

        if (mPoseMode)
        {
            captureCurrentPose();

            for (auto& entry : mEntries)
            {
                entry.state->setWeight(0.0f);
                entry.state->setEnabled(false);
            }
            mEntries.clear();

            mTarget = nullptr;
            mTargetName.clear();
            mElapsed = 0.0;
            mDuration = duration;
            mTransitioning = true;
            mPoseMode = true;

            mSkeleton->_setAnimationPoseOverride(mPoseFrom.data(), mPoseFrom.size());
            mSkeleton->_setAnimationPoseOverrideWeight(0.0f);
            return;
        }

        if (mEntries.empty())
        {
            mTarget = nullptr;
            mTargetName.clear();
            mTransitioning = false;
            return;
        }

        rebaseWeights();
        mTarget = nullptr;
        mTargetName.clear();
        mElapsed = 0.0;
        mDuration = duration;
        mTransitioning = true;
        mPoseMode = false;
        applyWeights(0.0f);
    }

    void AnimationStateBlender::finish(void)
    {
        if (!isValid() || !mTransitioning)
            return;
        finishImmediately();
    }

    AnimationStateBlender::Snapshot AnimationStateBlender::save(void) const
    {
        Snapshot snapshot;
        if (!isValid())
            return snapshot;

        snapshot.mValid = true;
        snapshot.mOwner = this;
        snapshot.mSkeleton = mSkeleton;
        snapshot.mStates = mStates;
        snapshot.mTargetName = mTargetName;
        snapshot.mElapsed = static_cast<Real>(mElapsed);
        snapshot.mDuration = mDuration;
        snapshot.mTransitioning = mTransitioning;
        snapshot.mPoseMode = mPoseMode;
        snapshot.mPoseWeight = mPoseMode ? currentAlpha() : 0.0f;
        snapshot.mPose = mPoseFrom;

        snapshot.mStateData.reserve(mStates->getAnimationStates().size());
        for (const auto& statePair : mStates->getAnimationStates())
        {
            AnimationState* state = statePair.second;
            Snapshot::StateData data;
            data.name = state->getAnimationName();
            data.time = state->getTimePosition();
            data.length = state->getLength();
            data.weight = state->getWeight();
            data.enabled = state->getEnabled();
            data.loop = state->getLoop();
            snapshot.mStateData.push_back(data);
        }

        snapshot.mEntryData.reserve(mEntries.size());
        for (const auto& entry : mEntries)
        {
            Snapshot::EntryData data;
            data.name = entry.state->getAnimationName();
            data.baseWeight = entry.baseWeight;
            data.weight = entry.weight;
            data.speed = entry.speed;
            snapshot.mEntryData.push_back(data);
        }

        return snapshot;
    }

    bool AnimationStateBlender::restore(const Snapshot& snapshot)
    {
        if (!snapshot.mValid || !isValid())
            return false;
        if (snapshot.mOwner != this || snapshot.mSkeleton != mSkeleton ||
            snapshot.mStates != mStates)
            return false;

        // Validate everything before mutating any live state.
        for (const auto& data : snapshot.mStateData)
        {
            if (!mStates->hasAnimationState(data.name))
                return false;
        }
        if (!snapshot.mTargetName.empty() && !mStates->hasAnimationState(snapshot.mTargetName))
            return false;
        for (const auto& data : snapshot.mEntryData)
        {
            if (!mStates->hasAnimationState(data.name))
                return false;
        }
        if (snapshot.mPoseMode && snapshot.mPose.size() != mSkeleton->getNumBones())
            return false;

        for (const auto& data : snapshot.mStateData)
        {
            AnimationState* state = mStates->getAnimationState(data.name);
            state->setLength(data.length);
            state->setLoop(data.loop);
            state->setTimePosition(data.time);
            state->setWeight(data.weight);
            state->setEnabled(data.enabled);
        }

        mEntries.clear();
        mEntries.reserve(snapshot.mEntryData.size() + 1);
        for (const auto& data : snapshot.mEntryData)
        {
            Entry entry;
            entry.state = mStates->getAnimationState(data.name);
            entry.baseWeight = data.baseWeight;
            entry.weight = data.weight;
            entry.speed = data.speed;
            mEntries.push_back(entry);
        }

        mTargetName = snapshot.mTargetName;
        mTarget = mTargetName.empty() ? nullptr : mStates->getAnimationState(mTargetName);
        mElapsed = snapshot.mElapsed;
        mDuration = snapshot.mDuration;
        mTransitioning = snapshot.mTransitioning;
        mPoseMode = snapshot.mPoseMode;
        mPoseFrom = snapshot.mPose;

        if (mPoseMode)
        {
            mSkeleton->_setAnimationPoseOverride(mPoseFrom.data(), mPoseFrom.size());
            mSkeleton->_setAnimationPoseOverrideWeight(snapshot.mPoseWeight);
        }
        else
        {
            mSkeleton->_clearAnimationPoseOverride();
        }

        return true;
    }
}
