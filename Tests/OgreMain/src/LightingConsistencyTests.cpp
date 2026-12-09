#include <gtest/gtest.h>

#include "OgreLightingConsistency.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

using namespace Ogre;

namespace
{
    constexpr float kNearDistance = LightingCorrectionTable::NEAR_ANCHOR_DISTANCE;
    constexpr float kMiddleDistance = LightingCorrectionTable::MIDDLE_ANCHOR_DISTANCE;
    constexpr float kFarDistance = LightingCorrectionTable::FAR_ANCHOR_DISTANCE;

    ColourValue simulatedMaterialRadiance(const LightingCorrectionTable::Entry& entry,
                                          float distance)
    {
        const float attenuation =
            LightingConsistencyCorrector::attenuationFactor(entry.parameters, distance);
        const float brightness =
            entry.parameters.nominalIntensity * attenuation;
        return ColourValue(brightness, brightness, brightness, 1.0f);
    }

    float maximumRelativeDifference(const std::vector<float>& values)
    {
        float maximum = 0.0f;
        for (size_t i = 0; i < values.size(); ++i)
        {
            for (size_t j = i + 1; j < values.size(); ++j)
            {
                const float reference = std::max(std::abs(values[i]), std::abs(values[j]));
                if (reference > 1.0e-12f)
                    maximum = std::max(maximum, std::abs(values[i] - values[j]) / reference);
            }
        }
        return maximum;
    }

    uint64_t colourChecksum(const LightingCorrectionResult& result)
    {
        uint64_t checksum = 1469598103934665603ULL;
        const float channels[4] = {result.colour.r, result.colour.g,
                                   result.colour.b, result.colour.a};
        for (float channel : channels)
        {
            uint32_t bits = 0;
            std::memcpy(&bits, &channel, sizeof(bits));
            checksum ^= static_cast<uint64_t>(bits);
            checksum *= 1099511628211ULL;
        }
        checksum ^= static_cast<uint64_t>(result.flags) << 32;
        checksum ^= static_cast<uint64_t>(result.setupId);
        return checksum;
    }
}

TEST(LightingConsistency, TableHasFixedCapacityAndDoesNotGrowWithMaterials)
{
    const LightingCorrectionTable& table = LightingConsistencyCorrector::defaultTable();

    EXPECT_EQ(table.entryCount(), 6u);
    EXPECT_EQ(LightingCorrectionTable::DEFAULT_PROFILE_COUNT, 2u);
    EXPECT_EQ(LightingCorrectionTable::TIER_COUNT, 3u);
    EXPECT_EQ(LightingCorrectionTable::MAX_ENTRY_COUNT, 24u);

    std::vector<uint32_t> materialSetupIds;
    materialSetupIds.reserve(100000);
    for (uint32_t materialIndex = 0; materialIndex < 100000; ++materialIndex)
        materialSetupIds.push_back(materialIndex % LightingSetupCount);

    for (uint32_t setupId : materialSetupIds)
    {
        const LightingDistanceTier tier =
            LightingConsistencyCorrector::classifyDistance(kMiddleDistance);
        EXPECT_NE(table.findEntry(setupId, tier), nullptr);
    }

    EXPECT_EQ(table.entryCount(), 6u);
}

TEST(LightingConsistency, SixDistanceAndSetupCombinationsHaveEqualBrightness)
{
    const LightingCorrectionTable& table = LightingConsistencyCorrector::defaultTable();
    const float distances[3] = {kNearDistance, kMiddleDistance, kFarDistance};
    const LightingDistanceTier tiers[3] = {
        LightingDistanceTier::Near, LightingDistanceTier::Middle, LightingDistanceTier::Far};

    std::vector<float> correctedBrightness;
    std::vector<float> rawBrightness;
    correctedBrightness.reserve(6);
    rawBrightness.reserve(6);

    for (uint32_t setupId = 0; setupId < LightingSetupCount; ++setupId)
    {
        for (size_t tierIndex = 0; tierIndex < 3; ++tierIndex)
        {
            const LightingCorrectionTable::Entry* entry =
                table.findEntry(setupId, tiers[tierIndex]);
            ASSERT_NE(entry, nullptr);

            const ColourValue raw =
                simulatedMaterialRadiance(*entry, distances[tierIndex]);
            const LightingCorrectionResult result =
                LightingConsistencyCorrector::correct(raw, distances[tierIndex], setupId);

            ASSERT_TRUE(result.isColourFinite());
            EXPECT_EQ(result.tier, tiers[tierIndex]);
            EXPECT_EQ(result.setupId, setupId);
            EXPECT_GT(result.gain, 0.0f);

            const float target = entry->parameters.targetBrightness;
            EXPECT_NEAR(result.colour.r, target, 2.0e-4f);
            EXPECT_NEAR(result.colour.g, target, 2.0e-4f);
            EXPECT_NEAR(result.colour.b, target, 2.0e-4f);
            EXPECT_FLOAT_EQ(result.colour.a, 1.0f);

            correctedBrightness.push_back(result.colour.r);
            rawBrightness.push_back(raw.r);
        }
    }

    EXPECT_LT(rawBrightness[2], rawBrightness[0] * 0.25f);
    EXPECT_LT(rawBrightness[5], rawBrightness[3] * 0.25f);

    EXPECT_LT(maximumRelativeDifference(correctedBrightness), 2.0e-4f);
}

TEST(LightingConsistency, ExplicitLightParametersUseSameSafeCurve)
{
    const LightingCorrectionTable& table = LightingConsistencyCorrector::defaultTable();
    const LightingCorrectionTable::Entry* entry =
        table.findEntry(LightingSetupAlternate, LightingDistanceTier::Far);
    ASSERT_NE(entry, nullptr);

    LightingCorrectionParameters parameters = entry->parameters;
    const ColourValue raw = simulatedMaterialRadiance(*entry, kFarDistance);

    const LightingCorrectionResult result =
        LightingConsistencyCorrector::correct(raw, kFarDistance,
                                              LightingSetupAlternate, &parameters);

    ASSERT_TRUE(result.isColourFinite());
    EXPECT_EQ(result.flags, LCF_NONE);
    EXPECT_NEAR(result.colour.r, 1.0f, 2.0e-4f);
}

TEST(LightingConsistency, AdversarialInputsDoNotCrashAndDiagnosticsAreObservable)
{
    const LightingCorrectionTable& table = LightingConsistencyCorrector::defaultTable();
    const LightingCorrectionTable::Entry* entry =
        table.findEntry(LightingSetupStandard, LightingDistanceTier::Middle);
    ASSERT_NE(entry, nullptr);

    LightingCorrectionParameters negativeIntensity = entry->parameters;
    negativeIntensity.nominalIntensity = -42.0f;
    const LightingCorrectionResult negativeResult =
        LightingConsistencyCorrector::correct(ColourValue(0.7f, 0.8f, 0.9f),
                                              kMiddleDistance,
                                              LightingSetupStandard,
                                              &negativeIntensity);
    ASSERT_TRUE(negativeResult.isColourFinite());
    EXPECT_TRUE(negativeResult.hasFlag(LCF_NEGATIVE_LIGHT_INTENSITY));
    EXPECT_GT(negativeResult.gain, 0.0f);
    EXPECT_GT(negativeResult.colour.r, 0.0f);

    LightingCorrectionParameters hugeIntensity = entry->parameters;
    hugeIntensity.nominalIntensity = std::numeric_limits<float>::max();
    const ColourValue hugeColour(1.0e30f, 2.0e30f, 3.0e30f, 1.0f);
    const LightingCorrectionResult hugeResult =
        LightingConsistencyCorrector::correct(hugeColour, kMiddleDistance,
                                              LightingSetupStandard, &hugeIntensity);
    ASSERT_TRUE(hugeResult.isColourFinite());
    EXPECT_TRUE(std::isfinite(hugeResult.gain));
    EXPECT_GT(hugeResult.colour.r, 0.0f);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const LightingCorrectionResult nanColourResult =
        LightingConsistencyCorrector::correct(ColourValue(nan, 0.5f, 0.25f, 1.0f),
                                              kMiddleDistance, LightingSetupAlternate);
    ASSERT_TRUE(nanColourResult.isColourFinite());
    EXPECT_TRUE(nanColourResult.hasFlag(LCF_NON_FINITE_COLOUR));
    EXPECT_EQ(nanColourResult.colour.r, 0.0f);
    EXPECT_GT(nanColourResult.colour.g, 0.0f);
    EXPECT_GT(nanColourResult.colour.b, 0.0f);

    const LightingCorrectionResult allNanResult =
        LightingConsistencyCorrector::correct(ColourValue(nan, nan, nan, nan),
                                              kNearDistance, LightingSetupStandard);
    ASSERT_TRUE(allNanResult.isColourFinite());
    EXPECT_TRUE(allNanResult.hasFlag(LCF_NON_FINITE_COLOUR));
    EXPECT_FLOAT_EQ(allNanResult.colour.a, 1.0f);

    const LightingCorrectionTable::Entry* missingParametersEntry =
        table.findEntry(LightingSetupAlternate, LightingDistanceTier::Far);
    ASSERT_NE(missingParametersEntry, nullptr);
    const ColourValue missingParametersRaw =
        simulatedMaterialRadiance(*missingParametersEntry, kFarDistance);
    const LightingCorrectionResult missingParametersResult =
        LightingConsistencyCorrector::correct(missingParametersRaw,
                                              kFarDistance, LightingSetupAlternate, nullptr);
    ASSERT_TRUE(missingParametersResult.isColourFinite());
    EXPECT_TRUE(missingParametersResult.hasFlag(LCF_MISSING_LIGHT_PARAMETERS));
    EXPECT_NEAR(missingParametersResult.colour.r, 1.0f, 2.0e-4f);

    const float badDistances[] = {
        nan, -1.0f, std::numeric_limits<float>::infinity()};
    for (float badDistance : badDistances)
    {
        const LightingCorrectionResult result =
            LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                                   badDistance, LightingSetupStandard);
        ASSERT_TRUE(result.isColourFinite());
        EXPECT_TRUE(result.hasFlag(LCF_INVALID_DISTANCE));
        EXPECT_EQ(result.distance, kNearDistance);
        EXPECT_EQ(result.tier, LightingDistanceTier::Near);
    }

    LightingCorrectionParameters malformedParameters;
    malformedParameters.range = 0.0f;
    malformedParameters.constant = nan;
    malformedParameters.linear = -2.0f;
    malformedParameters.quadratic = std::numeric_limits<float>::infinity();
    malformedParameters.nominalIntensity = nan;
    malformedParameters.targetBrightness = -1.0f;
    const LightingCorrectionResult malformedResult =
        LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                               kMiddleDistance, LightingSetupStandard,
                                               &malformedParameters);
    ASSERT_TRUE(malformedResult.isColourFinite());
    EXPECT_TRUE(malformedResult.hasFlag(LCF_INVALID_LIGHT_PARAMETERS));
    EXPECT_TRUE(malformedResult.hasFlag(LCF_NON_FINITE_LIGHT_INTENSITY));

    const LightingCorrectionResult unknownSetupResult =
        LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                               kMiddleDistance, 999u);
    ASSERT_TRUE(unknownSetupResult.isColourFinite());
    EXPECT_TRUE(unknownSetupResult.hasFlag(LCF_INVALID_SETUP));
    EXPECT_EQ(unknownSetupResult.setupId, LightingSetupStandard);
}

TEST(LightingConsistency, ExtremeDistanceRatiosAvoidNaNInfinityAndHardClipping)
{
    const float distances[] = {
        1.0e-6f, 1.0e-3f, kNearDistance, kMiddleDistance, kFarDistance,
        1.0e3f, 1.0e6f, std::numeric_limits<float>::max()};

    for (float distance : distances)
    {
        for (uint32_t setupId = 0; setupId < LightingSetupCount; ++setupId)
        {
            const LightingCorrectionResult result =
                LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                                       distance, setupId);
            ASSERT_TRUE(result.isColourFinite()) << "distance=" << distance;
            EXPECT_GT(result.gain, 0.0f);
            for (int channel = 0; channel < 4; ++channel)
            {
                EXPECT_FALSE(std::isinf(result.colour[channel]));
                EXPECT_FALSE(std::isnan(result.colour[channel]));
            }
        }
    }

    LightingCorrectionParameters extremeQuadratic;
    extremeQuadratic.range = std::numeric_limits<float>::max();
    extremeQuadratic.constant = 1.0f;
    extremeQuadratic.linear = 0.0f;
    extremeQuadratic.quadratic = 1.0f;
    extremeQuadratic.nominalIntensity = 1.0f;
    extremeQuadratic.targetBrightness = 1.0f;

    const LightingCorrectionResult extremeNear =
        LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                               1.0e-20f, LightingSetupStandard,
                                               &extremeQuadratic);
    const LightingCorrectionResult extremeFar =
        LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                               1.0e20f, LightingSetupStandard,
                                               &extremeQuadratic);
    ASSERT_TRUE(extremeNear.isColourFinite());
    ASSERT_TRUE(extremeFar.isColourFinite());
    EXPECT_TRUE(extremeFar.hasFlag(LCF_GAIN_LIMITED));
    EXPECT_LE(extremeFar.colour.r, 1.0e13f);
    EXPECT_NE(extremeFar.colour.r, 1.0f);

    const LightingCorrectionResult overflowColour =
        LightingConsistencyCorrector::correct(
            ColourValue(std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max(),
                        std::numeric_limits<float>::max()),
            kFarDistance, LightingSetupStandard);
    ASSERT_TRUE(overflowColour.isColourFinite());
    EXPECT_TRUE(overflowColour.hasFlag(LCF_RANGE_SOFT_COMPRESSED));
    EXPECT_LT(overflowColour.colour.r, 1.0e29f);
    EXPECT_GT(overflowColour.colour.r, 1.0e27f);

    const LightingCorrectionResult normalHdr =
        LightingConsistencyCorrector::correct(ColourValue(10000.0f, 10000.0f, 10000.0f),
                                               kMiddleDistance, LightingSetupStandard);
    ASSERT_TRUE(normalHdr.isColourFinite());
    EXPECT_NEAR(normalHdr.colour.r, 22000.0f, 1.0f);
    EXPECT_FALSE(normalHdr.hasFlag(LCF_RANGE_SOFT_COMPRESSED));
}

TEST(LightingConsistency, ParallelCallsProduceIdenticalResultsWithoutSharedState)
{
    constexpr int threadCount = 16;
    constexpr int iterationsPerThread = 20000;

    std::atomic<bool> start(false);
    std::vector<uint64_t> checksums(threadCount, 0);
    std::vector<std::thread> threads;
    threads.reserve(threadCount);

    for (int threadIndex = 0; threadIndex < threadCount; ++threadIndex)
    {
        threads.emplace_back([&, threadIndex]()
        {
            while (!start.load(std::memory_order_acquire))
                std::this_thread::yield();

            uint64_t checksum = 0;
            const float distances[3] = {kNearDistance, kMiddleDistance, kFarDistance};

            for (int iteration = 0; iteration < iterationsPerThread; ++iteration)
            {
                const uint32_t setupId = static_cast<uint32_t>(iteration % LightingSetupCount);
                const float distance = distances[iteration % 3];
                const float shade = 0.5f + 0.00001f * static_cast<float>(iteration % 1000);
                const LightingCorrectionResult result =
                    LightingConsistencyCorrector::correct(
                        ColourValue(shade, shade * 0.98f, shade * 1.02f, 1.0f),
                        distance, setupId);
                checksum += colourChecksum(result);
            }

            checksums[threadIndex] = checksum;
        });
    }

    start.store(true, std::memory_order_release);
    for (std::thread& thread : threads)
        thread.join();

    for (int threadIndex = 1; threadIndex < threadCount; ++threadIndex)
        EXPECT_EQ(checksums[0], checksums[threadIndex]);
}
