// This file is part of the OGRE project.
// It is subject to the license terms in the LICENSE file found in the top-level directory
// of this distribution and at https://www.ogre3d.org/licensing.
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "RootWithoutRenderSystemFixture.h"

#include "OgreAnimation.h"
#include "OgreAnimationState.h"
#include "OgreAnimationStateBlender.h"
#include "OgreAnimationTrack.h"
#include "OgreBone.h"
#include "OgreKeyFrame.h"
#include "OgreSkeleton.h"
#include "OgreSkeletonManager.h"
#include "OgreStringConverter.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

using namespace Ogre;

namespace
{
    struct PoseSample
    {
        Vector3 position;
        Quaternion orientation;
        Vector3 scale;

        Real positionDistance(const PoseSample& rhs) const
        {
            return (position - rhs.position).length();
        }
    };

    struct Rig
    {
        SkeletonPtr skeleton;
        std::unique_ptr<AnimationStateSet> states;
        Bone* root = nullptr;
        Bone* child = nullptr;
    };

    std::unique_ptr<Rig> makeRig(const String& name, bool constantPoses)
    {
        auto rig = std::make_unique<Rig>();
        rig->skeleton = SkeletonManager::getSingleton().create(name, RGN_DEFAULT, true);
        rig->skeleton->load();

        rig->root = rig->skeleton->createBone("root", 0);
        rig->root->setPosition(Vector3::ZERO);
        rig->root->setInitialState();

        rig->child = rig->root->createChild(1, Vector3(0, 1, 0));
        rig->child->setInitialState();

        const Vector3 offsets[3] = {
            Vector3(1.0f, 0.0f, 0.0f),
            Vector3(0.0f, 2.0f, 0.0f),
            Vector3(0.0f, 0.0f, 3.0f)
        };
        const char* names[3] = { "A", "B", "C" };

        for (int index = 0; index < 3; ++index)
        {
            Animation* animation = rig->skeleton->createAnimation(names[index], 1.0f);
            NodeAnimationTrack* rootTrack = animation->createNodeTrack(0);
            rootTrack->createNodeKeyFrame(0.0f)->setTranslate(offsets[index]);
            rootTrack->createNodeKeyFrame(1.0f)->setTranslate(offsets[index]);

            NodeAnimationTrack* childTrack = animation->createNodeTrack(1);
            const Real angle = constantPoses ? Real(10) : Real(10 + index * 10);
            childTrack->createNodeKeyFrame(0.0f)->setRotation(
                Quaternion(Degree(angle), Vector3::UNIT_Z));
            childTrack->createNodeKeyFrame(1.0f)->setRotation(
                Quaternion(Degree(constantPoses ? angle : angle + Real(5)), Vector3::UNIT_Z));
        }

        rig->states.reset(new AnimationStateSet());
        rig->skeleton->_initAnimationState(rig->states.get());
        return rig;
    }

    void activateOnly(Rig& rig, const String& name, Real time = 0.0f)
    {
        for (const auto& statePair : rig.states->getAnimationStates())
        {
            statePair.second->setWeight(0.0f);
            statePair.second->setEnabled(false);
        }

        AnimationState* state = rig.states->getAnimationState(name);
        state->setTimePosition(time);
        state->setWeight(1.0f);
        state->setEnabled(true);
        rig.skeleton->setAnimationState(*rig.states);
    }

    PoseSample sample(Rig& rig)
    {
        rig.skeleton->setAnimationState(*rig.states);

        PoseSample result;
        result.position = rig.root->getPosition();
        result.orientation = rig.child->getOrientation();
        result.scale = rig.root->getScale();
        return result;
    }

    void expectPoseNear(const PoseSample& actual, const PoseSample& expected, Real tolerance)
    {
        EXPECT_LT(actual.positionDistance(expected), tolerance);
        EXPECT_TRUE(actual.orientation.orientationEquals(expected.orientation, tolerance));
        EXPECT_LT((actual.scale - expected.scale).length(), tolerance);
    }
}

class AnimationStateBlenderTests : public RootWithoutRenderSystemFixture
{
};

TEST_F(AnimationStateBlenderTests, SwitchIsContinuousAcrossEveryOrderedPair)
{
    auto rig = makeRig("BlenderEveryPair", false);
    const char* names[3] = { "A", "B", "C" };

    for (const char* from : names)
    {
        for (const char* to : names)
        {
            if (from == to)
                continue;

            activateOnly(*rig, from, 0.37f);
            const PoseSample before = sample(*rig);

            AnimationStateBlender blender(rig->skeleton.get(), rig->states.get());
            ASSERT_TRUE(blender.play(to, 0.25f));

            blender.update(0.0f);
            const PoseSample atSwitch = sample(*rig);
            expectPoseNear(atSwitch, before, 1e-6f);

            blender.update(0.12f);
            const PoseSample halfway = sample(*rig);
            EXPECT_LT(halfway.positionDistance(before), 4.0f);
            EXPECT_TRUE(std::isfinite(halfway.position.x));

            blender.finish();
            const PoseSample finished = sample(*rig);
            EXPECT_EQ(blender.getActiveStateCount(), 1u);
            EXPECT_FALSE(blender.isBlending());
            expectPoseNear(finished, sample(*rig), 1e-6f);
        }
    }
}

TEST_F(AnimationStateBlenderTests, InterruptedTransitionsDoNotJump)
{
    auto rig = makeRig("BlenderInterrupt", false);
    const char* names[3] = { "A", "B", "C" };

    activateOnly(*rig, "A", 0.2f);
    AnimationStateBlender blender(rig->skeleton.get(), rig->states.get());

    for (int switchIndex = 0; switchIndex < 200; ++switchIndex)
    {
        const PoseSample before = sample(*rig);
        ASSERT_TRUE(blender.play(names[(switchIndex + 1) % 3], 0.3f));
        blender.update(0.0f);
        const PoseSample atSwitch = sample(*rig);
        expectPoseNear(atSwitch, before, 1e-6f);

        blender.update(0.017f);
    }

    EXPECT_LE(blender.getActiveStateCount(), 32u);
    blender.finish();
    EXPECT_EQ(blender.getActiveStateCount(), 1u);
}

TEST_F(AnimationStateBlenderTests, TenThousandSwitchesDoNotDrift)
{
    auto rig = makeRig("BlenderTenThousand", true);
    const char* names[3] = { "A", "B", "C" };
    const Vector3 expected[3] = {
        Vector3(1.0f, 0.0f, 0.0f),
        Vector3(0.0f, 2.0f, 0.0f),
        Vector3(0.0f, 0.0f, 3.0f)
    };

    activateOnly(*rig, "A");
    AnimationStateBlender blender(rig->skeleton.get(), rig->states.get());
    ASSERT_TRUE(blender.play("A"));

    for (int switchIndex = 0; switchIndex < 10000; ++switchIndex)
    {
        const int targetIndex = (switchIndex + 1) % 3;
        ASSERT_TRUE(blender.play(names[targetIndex], 0.05f));
        blender.update(0.06f);

        const PoseSample pose = sample(*rig);
        EXPECT_LT((pose.position - expected[targetIndex]).length(), 1e-5f);
        EXPECT_EQ(blender.getTargetAnimationName(), names[targetIndex]);
        EXPECT_FALSE(blender.isBlending());
    }

    for (const auto& statePair : rig->states->getAnimationStates())
    {
        const Real weight = statePair.second->getWeight();
        EXPECT_TRUE(std::isfinite(weight));
        EXPECT_GE(weight, 0.0f);
        EXPECT_LE(weight, 1.0f);
    }
    EXPECT_EQ(blender.getActiveStateCount(), 1u);
}

TEST_F(AnimationStateBlenderTests, PoseFallbackKeepsBurstsContinuousAndBounded)
{
    auto rig = makeRig("BlenderFallback", false);
    const char* names[3] = { "A", "B", "C" };

    activateOnly(*rig, "A", 0.1f);

    AnimationStateBlender::Settings settings;
    settings.maxActiveStates = 2;
    settings.defaultFadeDuration = 0.3f;
    AnimationStateBlender blender(rig->skeleton.get(), rig->states.get(), settings);
    ASSERT_TRUE(blender.play("B", 0.3f));

    bool sawFallback = false;
    Real largestJump = 0.0f;
    for (int switchIndex = 0; switchIndex < 2000; ++switchIndex)
    {
        const PoseSample before = sample(*rig);
        ASSERT_TRUE(blender.play(names[(switchIndex + 2) % 3], 0.3f));
        blender.update(0.0f);
        const PoseSample atSwitch = sample(*rig);
        largestJump = std::max(largestJump, atSwitch.positionDistance(before));

        sawFallback = sawFallback || blender.isPoseFallbackActive();
        EXPECT_LE(blender.getActiveStateCount(), settings.maxActiveStates);
        blender.update(1.0f / 120.0f);
    }

    EXPECT_TRUE(sawFallback);
    EXPECT_LT(largestJump, 1e-6f);
    blender.finish();
    EXPECT_EQ(blender.getActiveStateCount(), 1u);
    EXPECT_FALSE(blender.isPoseFallbackActive());
}

TEST_F(AnimationStateBlenderTests, InvalidInputAndSnapshotsAreTransactional)
{
    auto rig = makeRig("BlenderRollback", false);
    activateOnly(*rig, "A", 0.25f);

    AnimationStateBlender blender(rig->skeleton.get(), rig->states.get());
    ASSERT_TRUE(blender.play("B", 0.2f));
    blender.update(0.07f);

    const auto snapshot = blender.save();
    ASSERT_TRUE(snapshot.valid());

    const Real weightA = rig->states->getAnimationState("A")->getWeight();
    const Real weightB = rig->states->getAnimationState("B")->getWeight();
    const Real timeB = rig->states->getAnimationState("B")->getTimePosition();

    EXPECT_FALSE(blender.play("does-not-exist"));
    EXPECT_FALSE(blender.play("B", std::numeric_limits<Real>::quiet_NaN()));
    EXPECT_FALSE(blender.play("B", std::numeric_limits<Real>::infinity()));

    EXPECT_FLOAT_EQ(rig->states->getAnimationState("A")->getWeight(), weightA);
    EXPECT_FLOAT_EQ(rig->states->getAnimationState("B")->getWeight(), weightB);
    EXPECT_FLOAT_EQ(rig->states->getAnimationState("B")->getTimePosition(), timeB);

    ASSERT_TRUE(blender.play("C", 0.1f));
    blender.update(0.03f);
    EXPECT_TRUE(blender.restore(snapshot));

    EXPECT_FLOAT_EQ(rig->states->getAnimationState("A")->getWeight(), weightA);
    EXPECT_FLOAT_EQ(rig->states->getAnimationState("B")->getWeight(), weightB);
    EXPECT_FLOAT_EQ(rig->states->getAnimationState("B")->getTimePosition(), timeB);
    EXPECT_EQ(blender.getTargetAnimationName(), "B");

    AnimationStateBlender other(rig->skeleton.get(), rig->states.get());
    const auto otherSnapshot = other.save();
    auto stale = snapshot;
    EXPECT_TRUE(blender.restore(stale));
    EXPECT_FALSE(other.restore(snapshot));
    EXPECT_TRUE(other.restore(otherSnapshot));
}

TEST_F(AnimationStateBlenderTests, ManyCharactersUpdateWithoutSharedContention)
{
    const size_t characterCount = 16;
    std::vector<std::unique_ptr<Rig>> rigs;
    std::vector<std::unique_ptr<AnimationStateBlender>> blenders;
    rigs.reserve(characterCount);
    blenders.reserve(characterCount);

    for (size_t i = 0; i < characterCount; ++i)
    {
        rigs.push_back(makeRig("BlenderCrowd" + StringConverter::toString(i), true));
        activateOnly(*rigs.back(), "A");
        blenders.push_back(std::make_unique<AnimationStateBlender>(
            rigs.back()->skeleton.get(), rigs.back()->states.get()));
        ASSERT_TRUE(blenders.back()->play("A"));
    }

    const char* names[3] = { "A", "B", "C" };
    std::atomic<int> failures(0);
    std::vector<std::thread> workers;
    for (size_t workerIndex = 0; workerIndex < 4; ++workerIndex)
    {
        workers.emplace_back([&, workerIndex]() {
            for (size_t characterIndex = workerIndex; characterIndex < characterCount;
                 characterIndex += 4)
            {
                Rig& rig = *rigs[characterIndex];
                AnimationStateBlender& blender = *blenders[characterIndex];
                for (int step = 0; step < 2000; ++step)
                {
                    if (!blender.play(names[step % 3], 0.05f))
                        ++failures;
                    blender.update(0.016f);
                    rig.skeleton->setAnimationState(*rig.states);

                    for (const auto& statePair : rig.states->getAnimationStates())
                    {
                        const Real weight = statePair.second->getWeight();
                        if (!std::isfinite(weight) || weight < 0.0f || weight > 1.0f)
                            ++failures;
                    }
                }
            }
        });
    }

    for (auto& worker : workers)
        worker.join();

    EXPECT_EQ(failures.load(), 0);
    for (auto& blender : blenders)
    {
        blender->finish();
        EXPECT_EQ(blender->getActiveStateCount(), 1u);
    }
}
