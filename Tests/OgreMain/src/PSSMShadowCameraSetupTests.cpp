#include <gtest/gtest.h>

#include "OgreSharedPtr.h"
#include "OgreShadowCameraSetupPSSM.h"

#include <chrono>

using namespace Ogre;

class PSSMShadowCameraSetupTests : public ::testing::Test
{
protected:
    PSSMShadowCameraSetup setup;
    Vector3 cameraPosition;
    Vector3 cameraDirection;

    void SetUp() override
    {
        setup.calculateSplitPoints(4, 10, 1000, 0.7f);
        setup.setSplitPadding(2);
        setup.setCascadeMotionSmoothing(0.25f);
        setup.setCascadeBoundaryBlend(0.1f);
        cameraPosition = Vector3::ZERO;
        cameraDirection = Vector3::NEGATIVE_UNIT_Z;
    }

    void updateFrame(const Vector3& position, Real deltaTime = 1.0f / 60.0f)
    {
        setup.beginCascadeFrame(position, cameraDirection, deltaTime);
    }
};

TEST_F(PSSMShadowCameraSetupTests, StationaryCameraKeepsCascadeTableStable)
{
    updateFrame(cameraPosition);
    const PSSMShadowCameraSetup::CascadeInfoList initial = setup.getCascadeTable();
    ASSERT_EQ(initial.size(), 4u);

    for (auto& info : initial)
        EXPECT_TRUE(info.boundaryAligned);

    for (int i = 0; i < 30; ++i)
        updateFrame(cameraPosition);

    ASSERT_EQ(setup.getCascadeTable().size(), initial.size());
    for (size_t i = 0; i < initial.size(); ++i)
    {
        const auto& current = setup.getCascadeTable()[i];
        EXPECT_EQ(current.switchState, PSSMShadowCameraSetup::CASCADE_STABLE);
        EXPECT_EQ(current.coverageNear, initial[i].coverageNear);
        EXPECT_EQ(current.coverageFar, initial[i].coverageFar);
        EXPECT_EQ(current.shadowMapIndex, i);
        EXPECT_EQ(current.transitionWeight, 0);
    }
}

TEST_F(PSSMShadowCameraSetupTests, FastForwardUsesBoundedMotionBlend)
{
    updateFrame(cameraPosition);

    const Vector3 fastPosition(0, 0, -950);
    updateFrame(fastPosition);

    ASSERT_EQ(setup.getCascadeTable().size(), 4u);
    for (size_t i = 0; i < setup.getCascadeTable().size(); ++i)
    {
        const auto& info = setup.getCascadeTable()[i];
        EXPECT_NE(info.switchState, PSSMShadowCameraSetup::CASCADE_REBUILT);
        EXPECT_EQ(info.shadowMapIndex, i);
        EXPECT_GE(info.transitionWeight, setup.getCascadeMotionSmoothing());
        EXPECT_LE(info.transitionWeight, 1);
    }

    // A fast forward step must not resize or reorder the cascade table.
    EXPECT_EQ(setup.getCascadeTable().front().coverageNear, setup.getSplitPoints().front());
    EXPECT_EQ(setup.getCascadeTable().back().coverageFar, setup.getSplitPoints().back());
}

TEST_F(PSSMShadowCameraSetupTests, ObjectExactlyOnSplitUsesBothCascades)
{
    updateFrame(cameraPosition);

    const Real boundary = setup.getSplitPoints()[1];
    size_t lower = 0;
    size_t upper = 0;
    Real weight = -1;
    EXPECT_TRUE(setup.getCascadeTransition(boundary, lower, upper, weight));
    EXPECT_EQ(lower, 0u);
    EXPECT_EQ(upper, 1u);
    EXPECT_NEAR(weight, 0.5f, 1e-5);

    const auto& first = setup.getCascadeTable()[0];
    const auto& second = setup.getCascadeTable()[1];
    EXPECT_LE(first.transitionStart, boundary);
    EXPECT_GE(first.transitionEnd, boundary);
    EXPECT_LE(second.coverageNear, boundary);
    EXPECT_TRUE(first.boundaryAligned);
}

TEST_F(PSSMShadowCameraSetupTests, SplitCountChangeRebuildsTable)
{
    setup.calculateSplitPoints(3, 10, 1000, 0.7f);
    updateFrame(cameraPosition);
    ASSERT_EQ(setup.getCascadeTable().size(), 3u);

    setup.calculateSplitPoints(4, 10, 1000, 0.7f);
    updateFrame(cameraPosition);

    ASSERT_EQ(setup.getCascadeTable().size(), 4u);
    for (size_t i = 0; i < 4; ++i)
    {
        EXPECT_EQ(setup.getCascadeTable()[i].switchState,
                  PSSMShadowCameraSetup::CASCADE_REBUILT);
        EXPECT_EQ(setup.getCascadeTable()[i].cascadeIndex, i);
        EXPECT_EQ(setup.getCascadeTable()[i].shadowMapIndex, i);
    }
}

TEST_F(PSSMShadowCameraSetupTests, FourCascadeUpdateWithinOneMillisecond)
{
    setup.calculateSplitPoints(4, 10, 1000, 0.7f);
    updateFrame(cameraPosition);

    const size_t iterations = 5000;
    const auto start = std::chrono::high_resolution_clock::now();
    for (size_t i = 0; i < iterations; ++i)
    {
        cameraPosition.z -= 0.25f;
        updateFrame(cameraPosition);
    }
    const auto end = std::chrono::high_resolution_clock::now();
    const Real averageMs =
        std::chrono::duration<Real, std::milli>(end - start).count() / iterations;

    EXPECT_LT(averageMs, 1.0f);
    EXPECT_LT(setup.getLastCascadeUpdateTime(), 1.0f);
}
