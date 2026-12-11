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

#ifndef __AnimationStateBlender_H__
#define __AnimationStateBlender_H__

#include "OgrePrerequisites.h"
#include "OgreStringVector.h"
#include "OgreSkeleton.h"
#include "OgreHeaderPrefix.h"

namespace Ogre
{
    class AnimationState;
    class AnimationStateSet;
    class Entity;

    /** \addtogroup Core
    *  @{
    */
    /** \addtogroup Animation
    *  @{
    */

    /** Pose-continuous blending between the animation states of one entity.

        The class owns a small, per-instance weight stack.  A new animation enters
        with weight zero at the exact instant of the switch, so the pose itself does
        not change on that frame regardless of whether the transition is a normal
        one, a transition away from a partially blended pose, or a transition that
        interrupts another transition.  Weights are rebased from the absolute
        elapsed transition time on every update rather than accumulated, which keeps
        ten-thousand switches free of drift.

        All state is owned by the instance: there are no global registries, locks or
        shared scratch buffers.  Many characters can therefore run independent
        blenders concurrently.  When a burst of switches would exceed
        Settings::maxActiveStates, the controller captures the exact current local
        pose and fades from that snapshot to the target instead of growing the stack
        without bound.
    */
    class _OgreExport AnimationStateBlender
    {
    public:
        struct Settings
        {
            /// Fade used when play() is called without an explicit duration.
            Real defaultFadeDuration = 0.2f;
            /// Upper bound applied to an explicit request. Non-positive values use a minimal fade.
            Real maximumFadeDuration = 10.0f;
            /// Weights at or below this value are treated as complete.
            Real weightEpsilon = 1e-5f;
            /**
                Maximum simultaneously animated states in this layer before posing from a snapshot.

                Two states (source and target) are enough for an ordinary crossfade.  A
                third overlapping switch uses the exact-pose fallback instead of paying
                for another full skeleton evaluation.
            */
            size_t maxActiveStates = 2;
            /**
                Restricts the controller to the named animations.

                An empty list manages every state in the supplied AnimationStateSet.
                Use disjoint lists when several blenders drive independent layers
                (for example base, upper body and hands) on the same entity.
            */
            StringVector managedAnimations;
        };

        struct PlayOptions
        {
            /// Negative selects Settings::defaultFadeDuration.
            Real fadeDuration = -1.0f;
            bool loop = true;
            /// Time scale for the target animation while it is the active state.
            Real speed = 1.0f;
        };

        /// Opaque transaction point returned by save() and consumed by restore().
        class Snapshot
        {
        public:
            Snapshot() = default;
            bool valid() const { return mValid; }

        private:
            friend class AnimationStateBlender;

            struct StateData
            {
                String name;
                Real time;
                Real length;
                Real weight;
                bool enabled;
                bool loop;
            };

            struct EntryData
            {
                String name;
                Real baseWeight;
                Real weight;
                Real speed;
            };

            bool mValid = false;
            const AnimationStateBlender* mOwner = nullptr;
            const Skeleton* mSkeleton = nullptr;
            const AnimationStateSet* mStates = nullptr;
            std::vector<StateData> mStateData;
            std::vector<EntryData> mEntryData;
            String mTargetName;
            Real mElapsed = 0.0f;
            Real mDuration = 0.0f;
            Real mPoseWeight = 0.0f;
            bool mTransitioning = false;
            bool mPoseMode = false;
            std::vector<Skeleton::BonePose> mPose;
        };

        /// Creates a blender for an entity. Returns an invalid blender if it has no skeleton.
        explicit AnimationStateBlender(Entity* entity);
        AnimationStateBlender(Entity* entity, const Settings& settings);
        /// Creates a blender directly for a skeleton and its animation state set.
        AnimationStateBlender(Skeleton* skeleton, AnimationStateSet* states);
        AnimationStateBlender(Skeleton* skeleton, AnimationStateSet* states,
                              const Settings& settings);
        ~AnimationStateBlender();
        AnimationStateBlender(const AnimationStateBlender&) = delete;
        AnimationStateBlender& operator=(const AnimationStateBlender&) = delete;

        /// Starts a transition using the default fade duration.
        bool play(const String& animationName, Real fadeDuration = -1.0f, bool loop = true);
        /// Starts a transition with explicit options.
        bool play(const String& animationName, const PlayOptions& options);

        /** Advances the transition and all animations owned by this controller.

            Call once per frame before the entity's skeleton is evaluated.  Negative
            or non-finite deltas are ignored; this keeps the controller's absolute
            clock and weights finite.
        */
        void update(Real deltaSeconds);

        /// Fades all managed states out. The skeleton returns to its bind pose.
        void stop(Real fadeDuration = -1.0f);

        /// Completes the current transition immediately without jumping the pose.
        void finish(void);

        /// Returns true while weights are still changing.
        bool isBlending(void) const { return mTransitioning; }
        /// Returns transition progress in [0, 1].
        Real getTransitionProgress(void) const;
        /// Returns the target animation, or null after stop().
        AnimationState* getTargetAnimation(void) const { return mTarget; }
        const String& getTargetAnimationName(void) const { return mTargetName; }
        /// Number of states currently carrying a non-zero weight in this layer.
        size_t getActiveStateCount(void) const { return mEntries.size(); }
        /// True while the exact-pose fallback is active.
        bool isPoseFallbackActive(void) const { return mPoseMode; }
        bool isValid(void) const { return mSkeleton && mStates; }
        /// Checks membership in the configured layer and existence in the state set.
        bool isValidAnimation(const String& animationName) const;

        /// Captures every animation state and the internal transition bookkeeping.
        Snapshot save(void) const;
        /// Restores a snapshot transactionally; returns false and changes nothing if stale.
        bool restore(const Snapshot& snapshot);

    private:
        struct Entry
        {
            AnimationState* state = nullptr;
            Real baseWeight = 0.0f;
            Real weight = 0.0f;
            Real speed = 1.0f;
        };

        Skeleton* mSkeleton;
        AnimationStateSet* mStates;
        Settings mSettings;
        std::vector<Entry> mEntries;
        std::vector<Skeleton::BonePose> mPoseFrom;

        AnimationState* mTarget;
        String mTargetName;
        double mElapsed;
        Real mDuration;
        bool mTransitioning;
        bool mPoseMode;

        Real resolveFadeDuration(Real requested) const;
        Real currentAlpha(void) const;
        bool isManaged(AnimationState* state) const;
        Entry* findEntry(AnimationState* state);
        const Entry* findEntry(AnimationState* state) const;
        void appendCurrentlyEnabledStates(void);
        void rebaseWeights(void);
        void applyWeights(Real alpha);
        void advanceAnimations(Real deltaSeconds);
        void captureCurrentPose(void);
        bool enterPoseFallback(AnimationState* target, Real fadeDuration, Real speed);
        void finishImmediately(void);
        void setTargetWeight(Real weight);
    };

    /** @} */
    /** @} */
}

#include "OgreHeaderSuffix.h"

#endif
