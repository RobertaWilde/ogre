#include <gtest/gtest.h>

#include "OgreDayNightCycle.h"
#include "OgreLight.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace Ogre;

namespace
{
    void expectColourNear(const ColourValue& actual, const ColourValue& expected,
                          float tolerance)
    {
        EXPECT_NEAR(actual.r, expected.r, tolerance);
        EXPECT_NEAR(actual.g, expected.g, tolerance);
        EXPECT_NEAR(actual.b, expected.b, tolerance);
        EXPECT_NEAR(actual.a, expected.a, tolerance);
    }

    void expectStateNear(const DayNightCycleState& actual,
                         const DayNightCycleState& expected, float tolerance)
    {
        expectColourNear(actual.keyDiffuse, expected.keyDiffuse, tolerance);
        expectColourNear(actual.keySpecular, expected.keySpecular, tolerance);
        expectColourNear(actual.ambient, expected.ambient, tolerance);
        EXPECT_NEAR(actual.keyDirection.x, expected.keyDirection.x, tolerance);
        EXPECT_NEAR(actual.keyDirection.y, expected.keyDirection.y, tolerance);
        EXPECT_NEAR(actual.keyDirection.z, expected.keyDirection.z, tolerance);
        EXPECT_NEAR(actual.totalEnergy, expected.totalEnergy, tolerance);
        EXPECT_NEAR(actual.solarElevation, expected.solarElevation, tolerance);
        EXPECT_NEAR(actual.dayFactor, expected.dayFactor, tolerance);
        EXPECT_NEAR(actual.twilightFactor, expected.twilightFactor, tolerance);
    }

    float channelSum(const DayNightCycleState& state, int channel)
    {
        return state.keyDiffuse[channel] + state.keySpecular[channel] +
               state.ambient[channel];
    }

    void expectFiniteState(const DayNightCycleState& state)
    {
        const float values[] = {
            state.keyDiffuse.r, state.keyDiffuse.g, state.keyDiffuse.b,
            state.keySpecular.r, state.keySpecular.g, state.keySpecular.b,
            state.ambient.r, state.ambient.g, state.ambient.b,
            state.keyDirection.x, state.keyDirection.y, state.keyDirection.z,
            state.solarElevation, state.dayFactor, state.twilightFactor,
            state.totalEnergy};
        for (float value : values)
            EXPECT_TRUE(std::isfinite(value));
    }
}

TEST(DayNightCycle, FullCycleReturnsExactlyToItsStartingState)
{
    DayNightCycle cycle;

    for (uint32 sampleIndex = 0; sampleIndex < 512; ++sampleIndex)
    {
        const double hour = 24.0 * static_cast<double>(sampleIndex) / 512.0;
        const DayNightCycleState start = cycle.sampleHours(hour);
        const DayNightCycleState afterOneCycle = cycle.sampleHours(hour + 24.0);
        const DayNightCycleState afterManyCycles =
            cycle.sampleHours(hour + 24.0 * 100000.0);

        expectStateNear(afterOneCycle, start, 1.0e-6f);
        expectStateNear(afterManyCycles, start, 1.0e-6f);
        EXPECT_FLOAT_EQ(afterOneCycle.totalEnergy, start.totalEnergy);
        EXPECT_FLOAT_EQ(afterManyCycles.totalEnergy, start.totalEnergy);
    }

    const DayNightCycleState midnight = cycle.sampleHours(0.0);
    EXPECT_FLOAT_EQ(cycle.sampleHours(24.0).totalEnergy, midnight.totalEnergy);
    EXPECT_FLOAT_EQ(cycle.sampleHours(-24.0).totalEnergy, midnight.totalEnergy);
}

TEST(DayNightCycle, EnergyBudgetHoldsForEveryPhase)
{
    DayNightCycleConfig config;
    config.maxTotalEnergy = 0.8f;
    DayNightCycle cycle(config);

    constexpr uint32 sampleCount = 200000;
    float highestEnergy = 0.0f;
    for (uint32 sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
    {
        const double hour = 24.0 * static_cast<double>(sampleIndex) / sampleCount;
        const DayNightCycleState state = cycle.sampleHours(hour);

        ASSERT_NO_FATAL_FAILURE(expectFiniteState(state)) << "hour=" << hour;
        EXPECT_GE(state.keyDiffuse.r, 0.0f);
        EXPECT_GE(state.keyDiffuse.g, 0.0f);
        EXPECT_GE(state.keyDiffuse.b, 0.0f);
        EXPECT_GE(state.ambient.r, 0.0f);
        EXPECT_GE(state.ambient.g, 0.0f);
        EXPECT_GE(state.ambient.b, 0.0f);

        for (int channel = 0; channel < 3; ++channel)
        {
            EXPECT_LE(channelSum(state, channel), config.maxTotalEnergy + 2.0e-6f);
        }
        EXPECT_LE(state.totalEnergy, config.maxTotalEnergy + 2.0e-6f);
        highestEnergy = std::max(highestEnergy, state.totalEnergy);
    }

    EXPECT_LE(highestEnergy, config.maxTotalEnergy + 2.0e-6f);
    EXPECT_GT(highestEnergy, config.maxTotalEnergy * 0.95f);
}

TEST(DayNightCycle, ExtremeArtDirectionIsNormalisedWithoutOverexposure)
{
    DayNightCycleConfig config;
    const float huge = 1.0e30f;
    config.dayKeyColour = ColourValue(huge, huge * 0.5f, huge * 0.1f, 1.0f);
    config.twilightKeyColour = ColourValue(huge, huge, huge, 1.0f);
    config.dayAmbientColour = ColourValue(huge, huge, huge, 1.0f);
    config.twilightAmbientColour = ColourValue(huge, huge, huge, 1.0f);
    config.nightAmbientColour = ColourValue(huge * 0.01f, huge * 0.01f, huge, 1.0f);
    config.maxTotalEnergy = 0.5f;
    config.specularScale = 4.0f;

    DayNightCycle cycle(config);
    for (uint32 sampleIndex = 0; sampleIndex < 100000; ++sampleIndex)
    {
        const double hour = 24.0 * static_cast<double>(sampleIndex) / 100000.0;
        const DayNightCycleState state = cycle.sampleHours(hour);
        ASSERT_NO_FATAL_FAILURE(expectFiniteState(state)) << "hour=" << hour;
        EXPECT_LE(state.totalEnergy, config.maxTotalEnergy + 2.0e-6f);
        for (int channel = 0; channel < 3; ++channel)
            EXPECT_LE(channelSum(state, channel), config.maxTotalEnergy + 2.0e-6f);
    }

    config.twilightWidth = std::numeric_limits<float>::quiet_NaN();
    config.specularScale = std::numeric_limits<float>::infinity();
    config.maxTotalEnergy = -1.0f;
    DayNightCycle sanitised(config);
    EXPECT_TRUE(sanitised.hasValidConfig());

    const DayNightCycleState nanTime =
        sanitised.sample(std::numeric_limits<double>::quiet_NaN());
    ASSERT_NO_FATAL_FAILURE(expectFiniteState(nanTime));
    const DayNightCycleState infTime =
        sanitised.sample(std::numeric_limits<double>::infinity());
    ASSERT_NO_FATAL_FAILURE(expectFiniteState(infTime));
}

TEST(DayNightCycle, LongRunDoesNotAccumulateBrightness)
{
    DayNightCycle cycle;
    cycle.setTimeOfDayHours(12.0);
    const DayNightCycleState baseline = cycle.getCurrentState();

    constexpr uint32 framesPerDay = 24u * 60u * 60u;
    for (uint32 frame = 0; frame < framesPerDay; ++frame)
        cycle.advance(1.0);

    const DayNightCycleState afterOneDay = cycle.getCurrentState();
    EXPECT_NEAR(cycle.getTimeOfDayHours(), 12.0, 1.0e-8);
    expectStateNear(afterOneDay, baseline, 2.0e-5f);
    EXPECT_NEAR(afterOneDay.totalEnergy, baseline.totalEnergy, 2.0e-6f);

    cycle.setTimeOfDayHours(18.5);
    for (uint32 cycleIndex = 0; cycleIndex < 30; ++cycleIndex)
        cycle.advance(86400.0);

    EXPECT_NEAR(cycle.getTimeOfDayHours(), 18.5, 1.0e-8);
    expectStateNear(cycle.getCurrentState(), cycle.sampleHours(18.5), 1.0e-6f);
}

TEST(DayNightCycle, PeriodTransitionsAndDayBoundaryAreContinuous)
{
    DayNightCycle cycle;
    const double boundaries[] = {0.0, 6.0, 18.0, 24.0};
    const double epsilon = 1.0e-5;

    for (double boundary : boundaries)
    {
        const DayNightCycleState before = cycle.sampleHours(boundary - epsilon);
        const DayNightCycleState at = cycle.sampleHours(boundary);
        const DayNightCycleState after = cycle.sampleHours(boundary + epsilon);

        expectStateNear(before, at, 2.0e-4f);
        expectStateNear(at, after, 2.0e-4f);
        EXPECT_NEAR(before.totalEnergy, after.totalEnergy, 1.0e-4f);
    }

    constexpr uint32 sampleCount = 50000;
    double previousHour = 0.0;
    DayNightCycleState previous = cycle.sampleHours(previousHour);
    float largestStep = 0.0f;
    for (uint32 sampleIndex = 1; sampleIndex <= sampleCount; ++sampleIndex)
    {
        const double hour = 24.0 * static_cast<double>(sampleIndex) / sampleCount;
        const DayNightCycleState current = cycle.sampleHours(hour);

        largestStep =
            std::max(largestStep, std::fabs(current.keyDiffuse.r - previous.keyDiffuse.r));
        largestStep =
            std::max(largestStep, std::fabs(current.keyDiffuse.g - previous.keyDiffuse.g));
        largestStep =
            std::max(largestStep, std::fabs(current.keyDiffuse.b - previous.keyDiffuse.b));
        largestStep =
            std::max(largestStep, std::fabs(current.ambient.r - previous.ambient.r));
        largestStep =
            std::max(largestStep, std::fabs(current.ambient.g - previous.ambient.g));
        largestStep =
            std::max(largestStep, std::fabs(current.ambient.b - previous.ambient.b));
        largestStep =
            std::max(largestStep, std::fabs(current.totalEnergy - previous.totalEnergy));

        previous = current;
        previousHour = hour;
    }

    EXPECT_LT(largestStep, 2.0e-3f) << "largest sample step at hour=" << previousHour;
}

TEST(DayNightCycle, PeriodsAndDirectionsFollowTheConfiguredSolarPath)
{
    DayNightCycleConfig config;
    config.sunriseHour = 5.0f;
    config.sunsetHour = 21.0f;
    DayNightCycle cycle(config);

    EXPECT_EQ(cycle.sampleHours(13.0).period, DNP_DAY);
    EXPECT_EQ(cycle.sampleHours(1.0).period, DNP_NIGHT);
    EXPECT_EQ(cycle.sampleHours(5.0).period, DNP_DAWN);
    EXPECT_EQ(cycle.sampleHours(21.0).period, DNP_DUSK);

    const DayNightCycleState dawn = cycle.sampleHours(5.0);
    const DayNightCycleState noon = cycle.sampleHours(13.0);
    const DayNightCycleState dusk = cycle.sampleHours(21.0);
    EXPECT_GT(dawn.keyDirection.y, -0.01f);
    EXPECT_LT(noon.keyDirection.y, -0.99f);
    EXPECT_GT(dusk.keyDirection.y, -0.01f);
    EXPECT_LT(dawn.keyDirection.x, 0.0f);
    EXPECT_GT(dusk.keyDirection.x, 0.0f);

    EXPECT_FLOAT_EQ(noon.keyDirection.length(), 1.0f);
    EXPECT_FLOAT_EQ(dawn.keyDirection.length(), 1.0f);
    EXPECT_FLOAT_EQ(dusk.keyDirection.length(), 1.0f);
}

TEST(DayNightCycle, ApplyingReusesTheExistingLightAndRestoresArtBaseline)
{
    Light sunLight("DayNightCycleTestSun");
    sunLight.setDiffuseColour(ColourValue(0.7f, 0.6f, 0.5f, 1.0f));
    sunLight.setSpecularColour(ColourValue(0.2f, 0.15f, 0.1f, 1.0f));
    sunLight.setPowerScale(1.75f);

    DayNightCycle cycle;
    cycle.attach(nullptr, &sunLight);

    EXPECT_FLOAT_EQ(sunLight.getPowerScale(), 1.0f);
    EXPECT_NE(sunLight.getDiffuseColour(), ColourValue(0.7f, 0.6f, 0.5f, 1.0f));
    EXPECT_NE(sunLight.getSpecularColour(), ColourValue(0.2f, 0.15f, 0.1f, 1.0f));

    for (uint32 frame = 0; frame < 1000; ++frame)
        cycle.update(1.0 / 60.0);

    const DayNightCycleState state = cycle.getCurrentState();
    expectColourNear(sunLight.getDiffuseColour(), state.keyDiffuse, 1.0e-6f);
    expectColourNear(sunLight.getSpecularColour(), state.keySpecular, 1.0e-6f);
    EXPECT_LE(state.totalEnergy, cycle.getConfig().maxTotalEnergy + 1.0e-6f);

    cycle.detach();
    EXPECT_EQ(sunLight.getDiffuseColour(), ColourValue(0.7f, 0.6f, 0.5f, 1.0f));
    EXPECT_EQ(sunLight.getSpecularColour(), ColourValue(0.2f, 0.15f, 0.1f, 1.0f));
    EXPECT_FLOAT_EQ(sunLight.getPowerScale(), 1.75f);
}
