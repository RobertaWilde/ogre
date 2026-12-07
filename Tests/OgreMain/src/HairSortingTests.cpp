#include <gtest/gtest.h>

#include "OgreCamera.h"
#include "OgreHairSorting.h"
#include "OgreRoot.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <iomanip>
#include <iostream>
#include <random>
#include <vector>

using namespace Ogre;

namespace
{
    HairCameraView makeCameraView(Real forwardX, Real forwardY, Real forwardZ)
    {
        HairCameraView camera;
        camera.position = HairVec3(0, 0, 0);
        camera.forward = HairVec3(forwardX, forwardY, forwardZ);
        camera.nearClip = 0.01f;
        camera.farClip = 1000.0f;
        camera.valid = true;
        return camera;
    }

    std::vector<uint32_t> orderedStrandIds(const HairStrandSortTable& table)
    {
        std::vector<uint32_t> ids;
        ids.reserve(table.sortedOrder().size());
        for (uint32_t rowIndex : table.sortedOrder())
            ids.push_back(table.rows()[rowIndex].strandId);
        return ids;
    }

    double millisecondsSince(std::chrono::steady_clock::time_point start)
    {
        const auto elapsed = std::chrono::steady_clock::now() - start;
        return std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() / 1000000.0;
    }
} // namespace

TEST(HairSorting, SortsFarToNearAndWritesTablePositions)
{
    HairStrandSortTable table;
    table.clear(1);

    table.addStrand(10, 1.0f, 0.5f);
    table.addStrand(20, 10.0f, 0.5f);
    table.addStrand(30, 5.0f, 0.5f);

    HairSortConfig config;
    const HairSortReport report = table.sortFrame(config);

    EXPECT_TRUE(report.stable) << report.describe();
    EXPECT_EQ(report.strandCount, 3u);
    EXPECT_EQ(orderedStrandIds(table), (std::vector<uint32_t>{20, 30, 10}));
    EXPECT_EQ(table.row(0).orderIndex, 2u);
    EXPECT_EQ(table.row(1).orderIndex, 0u);
    EXPECT_EQ(table.row(2).orderIndex, 1u);

    const HairStrandSortRow& farRow = table.row(table.sortedOrder()[0]);
    const HairStrandSortRow& middleRow = table.row(table.sortedOrder()[1]);
    const HairStrandSortRow& nearRow = table.row(table.sortedOrder()[2]);
    EXPECT_FLOAT_EQ(farRow.cumulativeCoverage, 0.5f);
    EXPECT_FLOAT_EQ(middleRow.cumulativeCoverage, 0.75f);
    EXPECT_FLOAT_EQ(nearRow.cumulativeCoverage, 0.875f);
    EXPECT_FLOAT_EQ(farRow.remainingTransmittance, 0.5f);
    EXPECT_FLOAT_EQ(middleRow.remainingTransmittance, 0.25f);
    EXPECT_FLOAT_EQ(nearRow.remainingTransmittance, 0.125f);
}

TEST(HairSorting, EqualDepthPreservesDeterministicSourceOrder)
{
    HairStrandSortTable sourceOrderTable;
    sourceOrderTable.clear(2);
    sourceOrderTable.addStrand(3, 4.0f, 0.25f);
    sourceOrderTable.addStrand(1, 4.0f, 0.25f);
    sourceOrderTable.addStrand(2, 4.0f, 0.25f);

    HairSortConfig sourceConfig;
    sourceConfig.tieBreak = HairTieBreak::SourceOrder;
    const HairSortReport sourceReport = sourceOrderTable.sortFrame(sourceConfig);

    EXPECT_TRUE(sourceReport.stable) << sourceReport.describe();
    const HairSortReport sourceValidation = sourceOrderTable.validate(sourceConfig);
    EXPECT_TRUE(sourceValidation.stable) << sourceValidation.describe();
    EXPECT_EQ(sourceValidation.equalDepthGroupCount, 1u);
    EXPECT_EQ(sourceValidation.equalDepthPairCount, 3u);
    EXPECT_EQ(orderedStrandIds(sourceOrderTable), (std::vector<uint32_t>{3, 1, 2}));

    HairSortStabilityValidator validator;
    HairSortReport repeatedReport;
    EXPECT_TRUE(validator.checkRepeatedSortStable(sourceOrderTable, sourceConfig,
                                                  repeatedReport))
        << repeatedReport.describe();

    HairStrandSortTable strandIdTable;
    strandIdTable.clear(3);
    strandIdTable.addStrand(3, 4.0f, 0.25f);
    strandIdTable.addStrand(1, 4.0f, 0.25f);
    strandIdTable.addStrand(2, 4.0f, 0.25f);

    HairSortConfig strandConfig;
    strandConfig.tieBreak = HairTieBreak::StrandId;
    const HairSortReport idReport = strandIdTable.sortFrame(strandConfig);
    EXPECT_TRUE(idReport.stable) << idReport.describe();
    EXPECT_EQ(orderedStrandIds(strandIdTable), (std::vector<uint32_t>{1, 2, 3}));
}

TEST(HairSorting, IntersectingStrandsAreDetectedAndRemainStable)
{
    const HairCameraView camera = makeCameraView(0, 0, 1);
    const std::vector<HairStrandSegment> segments = {
        {HairVec3(-2, 0, 10), HairVec3(2, 0, 10)},
        {HairVec3(0, -2, 10), HairVec3(0, 2, 10)}};

    std::vector<HairSegmentIntersection> intersections;
    const size_t intersectionCount = HairSortGeometry::findSegmentIntersections(
        segments, camera, 1e-4f, intersections);
    ASSERT_EQ(intersectionCount, 1u);
    EXPECT_EQ(intersections[0].firstRow, 0u);
    EXPECT_EQ(intersections[0].secondRow, 1u);
    EXPECT_NEAR(intersections[0].separation, 0.0f, 1e-6f);
    EXPECT_NEAR(intersections[0].depth, 10.0f, 1e-5f);
    EXPECT_NEAR(intersections[0].point.x, 0.0f, 1e-5f);
    EXPECT_NEAR(intersections[0].point.y, 0.0f, 1e-5f);
    EXPECT_NEAR(intersections[0].point.z, 10.0f, 1e-5f);

    HairStrandSortTable table(2);
    for (uint32_t i = 0; i < segments.size(); ++i)
    {
        uint32_t geometryFlags = 0;
        const Real depth = HairSortGeometry::resolveSegmentDepth(
            segments[i], camera, HairDepthMode::Axial, &geometryFlags);
        table.addStrand(i + 1, depth, 0.6f, i);
        EXPECT_EQ(geometryFlags & HSF_CAMERA_PLANE_CROSSED, 0u);
    }

    table.row(0).depth = intersections[0].depth;
    table.row(1).depth = intersections[0].depth;
    table.markIntersections(intersections);

    HairSortConfig config;
    const HairSortReport report = table.sortFrame(config);
    EXPECT_TRUE(report.stable) << report.describe();
    EXPECT_EQ(report.intersectingPairCount, 1u);
    EXPECT_TRUE(report.hasIssue(HairSortIssueCode::IntersectingStrands));
    EXPECT_NE(table.row(0).flags & HSF_INTERSECTS, 0u);
    EXPECT_NE(table.row(1).flags & HSF_INTERSECTS, 0u);
    EXPECT_EQ(table.sortedOrder(), (std::vector<uint32_t>{0, 1}));

    HairSortStabilityValidator validator;
    HairSortReport stabilityReport;
    EXPECT_TRUE(validator.checkRepeatedSortStable(table, config, stabilityReport))
        << stabilityReport.describe();

    const std::vector<HairStrandSegment> parallelSegments = {
        {HairVec3(0, 0, 10), HairVec3(1, 0, 10)},
        {HairVec3(0, 1, 10), HairVec3(1, 1, 10)}};
    std::vector<HairSegmentIntersection> noIntersections;
    EXPECT_EQ(HairSortGeometry::findSegmentIntersections(
                  parallelSegments, camera, 1e-4f, noIntersections),
              0u);
}

TEST(HairSorting, CoverageSaturationClampsAndAccumulatesToOpaque)
{
    HairStrandSortTable table;
    table.clear(4);

    table.addStrand(1, 10.0f, 1.5f);
    table.addStrand(2, 5.0f, 0.5f);
    table.addStrand(3, 1.0f, -0.25f);

    HairSortConfig config;
    const HairSortReport report = table.sortFrame(config);

    EXPECT_TRUE(report.stable) << report.describe();
    EXPECT_EQ(report.saturatedCoverageCount, 1u);
    EXPECT_EQ(report.zeroCoverageCount, 1u);
    EXPECT_TRUE(report.hasIssue(HairSortIssueCode::CoverageSaturated));
    EXPECT_EQ(table.row(0).coverage, 1.0f);
    EXPECT_EQ(table.row(2).coverage, 0.0f);

    const HairStrandSortRow& saturated = table.row(table.sortedOrder()[0]);
    EXPECT_FLOAT_EQ(saturated.coverage, 1.0f);
    EXPECT_FLOAT_EQ(saturated.cumulativeCoverage, 1.0f);
    EXPECT_FLOAT_EQ(saturated.remainingTransmittance, 0.0f);
    EXPECT_FLOAT_EQ(saturated.coverageIncrement, 1.0f);

    const HairStrandSortRow& middle = table.row(table.sortedOrder()[1]);
    EXPECT_FLOAT_EQ(middle.cumulativeCoverage, 1.0f);
    EXPECT_FLOAT_EQ(middle.remainingTransmittance, 0.0f);

    EXPECT_FLOAT_EQ(HairCoverageAccumulator::combineCoverage(0.5f, 0.5f), 0.75f);
    EXPECT_FLOAT_EQ(HairCoverageAccumulator::combineCoverage(1.0f, 0.2f), 1.0f);
    EXPECT_FLOAT_EQ(HairCoverageAccumulator::combineCoverage(-0.1f, 2.0f), 1.0f);
}

TEST(HairSorting, CameraInsideHairProducesFiniteOrderingAndVolumeFlag)
{
    const HairCameraView camera = makeCameraView(0, 0, 1);
    const HairVec3 boundsMin(-2, -2, -2);
    const HairVec3 boundsMax(2, 2, 2);

    EXPECT_TRUE(HairSortGeometry::cameraInsideBounds(
        camera.position, boundsMin, boundsMax, 0.0f));
    EXPECT_FALSE(HairSortGeometry::cameraInsideBounds(
        HairVec3(3, 0, 0), boundsMin, boundsMax, 0.0f));

    const std::vector<HairStrandSegment> strands = {
        {HairVec3(-1.5f, 0, 1), HairVec3(1.5f, 0, 1)},
        {HairVec3(0, -1.5f, -1), HairVec3(0, 1.5f, -1)},
        {HairVec3(-1, 0, 0), HairVec3(1, 0, 0)}};

    HairStrandSortTable table(strands.size());
    for (uint32_t i = 0; i < strands.size(); ++i)
    {
        uint32_t flags = 0;
        const Real depth = HairSortGeometry::resolveSegmentDepth(
            strands[i], camera, HairDepthMode::Euclidean, &flags);
        HairStrandSortRow& row = table.addStrand(i + 1, depth, 0.7f, i);
        row.flags |= flags | HSF_CAMERA_INSIDE;
        EXPECT_TRUE(std::isfinite(row.depth));
    }
    table.setCameraInsideHair(true, static_cast<uint32_t>(strands.size()));

    HairSortConfig config;
    const HairSortReport report = table.sortFrame(config);
    EXPECT_TRUE(report.stable) << report.describe();
    EXPECT_TRUE(report.cameraInsideHair);
    EXPECT_EQ(report.cameraInsideStrandCount, 3u);
    EXPECT_TRUE(report.hasIssue(HairSortIssueCode::CameraInsideHair));
    EXPECT_EQ(table.sortedOrder(), (std::vector<uint32_t>{0, 1, 2}));

    HairSortStabilityValidator validator;
    HairSortReport stabilityReport;
    EXPECT_TRUE(validator.checkRepeatedSortStable(table, config, stabilityReport))
        << stabilityReport.describe();
}

TEST(HairSorting, OgreCameraAdapterBuildsValidView)
{
    Root root("");
    Camera camera("HairSortingAdapterCamera", nullptr);
    const HairCameraView view = HairSortAdapter::makeCameraView(camera);

    EXPECT_TRUE(view.valid);
    EXPECT_FLOAT_EQ(view.position.x, 0.0f);
    EXPECT_FLOAT_EQ(view.position.y, 0.0f);
    EXPECT_FLOAT_EQ(view.position.z, 0.0f);
    EXPECT_NEAR(view.forward.x, 0.0f, 1e-6f);
    EXPECT_NEAR(view.forward.y, 0.0f, 1e-6f);
    EXPECT_NEAR(view.forward.z, -1.0f, 1e-6f);
    EXPECT_GT(view.nearClip, 0.0f);
    EXPECT_GT(view.farClip, view.nearClip);
}

TEST(HairSorting, RejectsEmptyAndCorruptOrder)
{
    HairStrandSortTable emptyTable;
    HairSortConfig config;
    const HairSortReport emptyReport = emptyTable.sortFrame(config);
    EXPECT_FALSE(emptyReport.stable);
    EXPECT_TRUE(emptyReport.hasIssue(HairSortIssueCode::EmptyTable));

    HairStrandSortTable table;
    table.addStrand(1, 1.0f, 0.5f);
    table.addStrand(2, 2.0f, 0.5f);
    table.sortFrame(config);

    table.sortedOrder()[0] = 12345u;
    const HairSortReport corruptReport = table.validate(config);
    EXPECT_FALSE(corruptReport.stable);
    EXPECT_TRUE(corruptReport.hasIssue(HairSortIssueCode::OrderPermutationMismatch) ||
                corruptReport.hasIssue(HairSortIssueCode::MissingSortEntry));
}

TEST(HairSorting, HundredThousandStrandsSortWithinFourMilliseconds)
{
    constexpr uint32_t strandCount = 100000;
    constexpr int frameCount = 21;

    HairStrandSortTable table(strandCount);
    HairSortConfig config;
    config.budgetNanoseconds = 4000000;

    std::mt19937 random(72995u);
    std::uniform_real_distribution<float> depthDistribution(-80.0f, 80.0f);
    std::uniform_real_distribution<float> coverageDistribution(0.05f, 1.0f);

    std::vector<double> wallMilliseconds;
    std::vector<double> internalMilliseconds;
    wallMilliseconds.reserve(frameCount);
    internalMilliseconds.reserve(frameCount);
    double totalWallMilliseconds = 0.0;

    for (int frame = 0; frame < frameCount; ++frame)
    {
        table.clear(static_cast<uint64>(frame + 1));
        for (uint32_t i = 0; i < strandCount; ++i)
        {
            const Real depth = static_cast<Real>(depthDistribution(random));
            const Real coverage = static_cast<Real>(coverageDistribution(random));
            table.addStrand(i + 1, depth, coverage, i);
        }

        const auto start = std::chrono::steady_clock::now();
        const HairSortReport report = table.sortFrame(config);
        const double elapsedMilliseconds = millisecondsSince(start);
        const double internalSortMilliseconds =
            static_cast<double>(report.keyBuildNanoseconds + report.sortNanoseconds) /
            1000000.0;

        ASSERT_TRUE(report.stable) << report.describe();
        ASSERT_EQ(table.sortedOrder().size(), strandCount);

        wallMilliseconds.push_back(elapsedMilliseconds);
        internalMilliseconds.push_back(internalSortMilliseconds);
        totalWallMilliseconds += elapsedMilliseconds;
    }

    std::sort(internalMilliseconds.begin(), internalMilliseconds.end());
    const double bestWallMilliseconds =
        *std::min_element(wallMilliseconds.begin(), wallMilliseconds.end());
    const double averageWallMilliseconds = totalWallMilliseconds / frameCount;
    const double bestInternalMilliseconds = internalMilliseconds.front();
    const double medianInternalMilliseconds = internalMilliseconds[frameCount / 2];

    std::cout << "[HairSorting] 100000 strands: best=" << std::fixed << std::setprecision(3)
              << bestWallMilliseconds << " ms wall, average=" << averageWallMilliseconds
              << " ms wall; internal best=" << bestInternalMilliseconds
              << " ms, median=" << medianInternalMilliseconds
              << " ms; budget=4.000 ms" << std::endl;

    EXPECT_LT(bestWallMilliseconds, 4.0);
    EXPECT_LT(bestInternalMilliseconds, 4.0);
    EXPECT_LT(medianInternalMilliseconds, 4.0);
}
