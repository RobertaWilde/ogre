// This file is part of the OGRE project.
// It is subject to the license terms in the LICENSE file found in the top-level directory
// of this distribution and at https://www.ogre3d.org/licensing.
// SPDX-License-Identifier: MIT

#include "Ogre.h"
#include "OgreSkeletonManager.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace Ogre;

namespace
{
    using Clock = std::chrono::steady_clock;

    double elapsedNs(Clock::time_point start, Clock::time_point end)
    {
        return std::chrono::duration<double, std::nano>(end - start).count();
    }

    Real smoothStep01(Real t)
    {
        t = Math::Clamp(t, Real(0), Real(1));
        return t * t * (Real(3) - Real(2) * t);
    }

    struct BenchmarkRig
    {
        SkeletonPtr skeleton;
        AnimationStateSet states;
        std::vector<Bone*> bones;
    };

    void buildRig(BenchmarkRig& rig)
    {
        rig.skeleton = SkeletonManager::getSingleton().create("BlenderBench", RGN_DEFAULT, true);
        rig.skeleton->load();

        Bone* parent = nullptr;
        for (unsigned short index = 0; index < 24; ++index)
        {
            Bone* bone = parent
                ? parent->createChild(index, Vector3(0.0f, 0.3f, 0.0f))
                : rig.skeleton->createBone("bone0", index);
            bone->setInitialState();
            rig.bones.push_back(bone);
            parent = bone;
        }

        const char* names[3] = { "A", "B", "C" };
        for (int animationIndex = 0; animationIndex < 3; ++animationIndex)
        {
            Animation* animation = rig.skeleton->createAnimation(names[animationIndex], 2.0f);
            for (int boneIndex = 0; boneIndex < 24; ++boneIndex)
            {
                NodeAnimationTrack* track =
                    animation->createNodeTrack(static_cast<unsigned short>(boneIndex));
                for (int key = 0; key <= 20; ++key)
                {
                    const Real time = Real(2) * Real(key) / Real(20);
                    TransformKeyFrame* frame = track->createNodeKeyFrame(time);
                    frame->setTranslate(Vector3(
                        Real(0.05) * std::sin(time + animationIndex + boneIndex),
                        Real(0.02) * std::cos(time * Real(2) + boneIndex), Real(0)));
                    frame->setRotation(Quaternion(
                        Degree(Real(15) * std::sin(time + boneIndex + animationIndex)),
                        Vector3::UNIT_Y));
                    frame->setScale(Vector3::UNIT_SCALE);
                }
            }
        }

        rig.skeleton->_initAnimationState(&rig.states);
        for (const auto& statePair : rig.states.getAnimationStates())
        {
            statePair.second->setWeight(0.0f);
            statePair.second->setEnabled(true);
        }
        rig.states.getAnimationState("A")->setWeight(1.0f);
    }

    struct BaselineCrossfade
    {
        AnimationState* from = nullptr;
        AnimationState* to = nullptr;
        Real elapsed = 0.0f;
        Real duration = 0.2f;

        void update(BenchmarkRig& rig, Real deltaSeconds)
        {
            elapsed += deltaSeconds;
            if (elapsed >= duration)
            {
                elapsed = 0.0f;
                std::swap(from, to);
            }

            const Real alpha = smoothStep01(elapsed / duration);
            from->setWeight(Real(1) - alpha);
            to->setWeight(alpha);
            from->addTime(deltaSeconds);
            to->addTime(deltaSeconds);
            rig.skeleton->setAnimationState(rig.states);
        }
    };
}

int main()
{
    Root root("");

    BenchmarkRig rig;
    buildRig(rig);

    AnimationState* stateA = rig.states.getAnimationState("A");
    AnimationState* stateB = rig.states.getAnimationState("B");
    stateA->setWeight(1.0f);
    stateB->setWeight(0.0f);

    BaselineCrossfade baseline;
    baseline.from = stateA;
    baseline.to = stateB;

    const char* names[3] = { "A", "B", "C" };
    AnimationStateBlender blender(rig.skeleton.get(), &rig.states);
    blender.play("A");
    blender.play("B", Real(0.2));
    int targetIndex = 1;

    const Real deltaSeconds = Real(1) / Real(60);
    const int switchInterval = 8;
    const int warmupFrames = 5000;
    const int measuredFrames = 200000;

    for (int frame = 0; frame < warmupFrames; ++frame)
    {
        baseline.update(rig, deltaSeconds);
        blender.update(deltaSeconds);
        if ((frame % switchInterval) == switchInterval - 1)
        {
            targetIndex = (targetIndex + 1) % 3;
            blender.play(names[targetIndex], Real(0.2));
        }
        rig.skeleton->setAnimationState(rig.states);
    }

    baseline.from = stateA;
    baseline.to = stateB;
    baseline.elapsed = 0.0f;
    blender.finish();
    blender.play("A");
    blender.play("B", Real(0.2));
    targetIndex = 1;

    const auto baselineStart = Clock::now();
    for (int frame = 0; frame < measuredFrames; ++frame)
        baseline.update(rig, deltaSeconds);
    const auto baselineEnd = Clock::now();

    size_t maxActiveStates = 0;
    const auto blenderStart = Clock::now();
    for (int frame = 0; frame < measuredFrames; ++frame)
    {
        blender.update(deltaSeconds);
        maxActiveStates = std::max(maxActiveStates, blender.getActiveStateCount());
        if ((frame % switchInterval) == switchInterval - 1)
        {
            targetIndex = (targetIndex + 1) % 3;
            blender.play(names[targetIndex], Real(0.2));
        }
        rig.skeleton->setAnimationState(rig.states);
    }
    const auto blenderEnd = Clock::now();

    const double baselineNs = elapsedNs(baselineStart, baselineEnd) / measuredFrames;
    const double blenderNs = elapsedNs(blenderStart, blenderEnd) / measuredFrames;
    const double ratio = blenderNs / baselineNs;

    std::printf("bones=24 animations=3 frames=%d switch_interval=%d\n", measuredFrames,
                switchInterval);
    std::printf("baseline_ns_per_frame=%.3f\n", baselineNs);
    std::printf("blender_ns_per_frame=%.3f\n", blenderNs);
    std::printf("ratio=%.4f\n", ratio);
    std::printf("max_active_states=%zu\n", maxActiveStates);
    std::printf("AnimationStateBlenderBench: %s\n", ratio <= 1.2 ? "PASS" : "FAIL");

    return ratio <= 1.2 ? 0 : 1;
}
