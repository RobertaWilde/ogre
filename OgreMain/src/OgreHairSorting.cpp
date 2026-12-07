#include "OgreHairSorting.h"

#include "OgreCamera.h"

#include <chrono>
#include <sstream>
#include <unordered_map>

namespace Ogre
{
    namespace
    {
        uint64 nowNanoseconds()
        {
            const auto duration = std::chrono::steady_clock::now().time_since_epoch();
            return static_cast<uint64>(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
        }

        Real clampUnit(Real value)
        {
            return std::max<Real>(Real(0), std::min<Real>(Real(1), value));
        }

        uint32 encodeFloatOrder(float value)
        {
            uint32 bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));

            // Map IEEE-754 float bits to an unsigned integer whose order matches
            // the numeric order, including negative values and infinities.
            if (bits & 0x80000000u)
                return ~bits;
            return bits | 0x80000000u;
        }

        void addReportIssue(HairSortReport& report, HairSortIssueCode code, uint32 rowIndex,
                            uint32 strandId, Real expected, Real actual, const char* detail)
        {
            if (report.issueCount >= HairSortReport::MAX_ISSUES)
                return;

            HairSortIssue issue;
            issue.code = code;
            issue.rowIndex = rowIndex;
            issue.strandId = strandId;
            issue.expected = expected;
            issue.actual = actual;
            issue.detail = detail;
            report.issues[report.issueCount++] = issue;
        }
    } // namespace

    const char* hairSortIssueCodeToString(HairSortIssueCode code)
    {
        switch (code)
        {
        case HairSortIssueCode::None:
            return "None";
        case HairSortIssueCode::EmptyTable:
            return "EmptyTable";
        case HairSortIssueCode::InvalidStrandId:
            return "InvalidStrandId";
        case HairSortIssueCode::DuplicateStrandId:
            return "DuplicateStrandId";
        case HairSortIssueCode::InvalidCoverage:
            return "InvalidCoverage";
        case HairSortIssueCode::NonFiniteDepth:
            return "NonFiniteDepth";
        case HairSortIssueCode::InvalidSortKey:
            return "InvalidSortKey";
        case HairSortIssueCode::MissingSortEntry:
            return "MissingSortEntry";
        case HairSortIssueCode::OrderPermutationMismatch:
            return "OrderPermutationMismatch";
        case HairSortIssueCode::SortOrderViolation:
            return "SortOrderViolation";
        case HairSortIssueCode::StableOrderChanged:
            return "StableOrderChanged";
        case HairSortIssueCode::IntersectingStrands:
            return "IntersectingStrands";
        case HairSortIssueCode::CameraInsideHair:
            return "CameraInsideHair";
        case HairSortIssueCode::CoverageSaturated:
            return "CoverageSaturated";
        case HairSortIssueCode::SortTimeExceeded:
            return "SortTimeExceeded";
        default:
            return "UnknownHairSortIssue";
        }
    }

    bool HairSortReport::hasIssue(HairSortIssueCode code) const
    {
        return findIssue(code) != 0;
    }

    const HairSortIssue* HairSortReport::findIssue(HairSortIssueCode code) const
    {
        for (size_t i = 0; i < issueCount; ++i)
        {
            if (issues[i].code == code)
                return &issues[i];
        }
        return 0;
    }

    String HairSortReport::describe() const
    {
        std::ostringstream stream;
        stream << "HairSort frame=" << frameId
               << " strands=" << strandCount
               << " stable=" << (stable ? "true" : "false")
               << " budgetOk=" << (withinBudget ? "true" : "false")
               << " sortNs=" << sortNanoseconds
               << " totalNs=" << totalNanoseconds
               << " equalDepthGroups=" << equalDepthGroupCount
               << " equalDepthPairs=" << equalDepthPairCount
               << " intersectingPairs=" << intersectingPairCount
               << " saturatedCoverage=" << saturatedCoverageCount
               << " cameraInsideHair=" << (cameraInsideHair ? "true" : "false")
               << " issues=" << issueCount;

        for (size_t i = 0; i < issueCount; ++i)
        {
            const HairSortIssue& issue = issues[i];
            stream << "\n  - " << hairSortIssueCodeToString(issue.code)
                   << " row=" << issue.rowIndex
                   << " strand=" << issue.strandId
                   << " expected=" << issue.expected
                   << " actual=" << issue.actual;
            if (issue.detail && issue.detail[0] != '\0')
                stream << " detail=" << issue.detail;
        }
        return stream.str();
    }

    HairVec3 HairSortGeometry::subtract(const HairVec3& a, const HairVec3& b)
    {
        return a - b;
    }

    HairVec3 HairSortGeometry::add(const HairVec3& a, const HairVec3& b)
    {
        return a + b;
    }

    HairVec3 HairSortGeometry::scale(const HairVec3& value, Real scale)
    {
        return value * scale;
    }

    Real HairSortGeometry::dot(const HairVec3& a, const HairVec3& b)
    {
        return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    Real HairSortGeometry::lengthSquared(const HairVec3& value)
    {
        return dot(value, value);
    }

    Real HairSortGeometry::length(const HairVec3& value)
    {
        return std::sqrt(lengthSquared(value));
    }

    HairVec3 HairSortGeometry::normalized(const HairVec3& value)
    {
        const Real lengthValue = length(value);
        if (lengthValue <= std::numeric_limits<Real>::epsilon())
            return HairVec3();
        return value * (Real(1) / lengthValue);
    }

    Real HairSortGeometry::axialDepth(const HairVec3& point, const HairCameraView& camera)
    {
        HairVec3 axis = camera.forward;
        if (lengthSquared(axis) <= std::numeric_limits<Real>::epsilon())
            axis = HairVec3(0, 0, 1);
        else
            axis = normalized(axis);

        return dot(point - camera.position, axis);
    }

    Real HairSortGeometry::resolveSegmentDepth(const HairStrandSegment& segment,
                                               const HairCameraView& camera,
                                               HairDepthMode depthMode, uint32* flags)
    {
        HairVec3 axis = camera.forward;
        if (lengthSquared(axis) <= std::numeric_limits<Real>::epsilon())
            axis = HairVec3(0, 0, 1);
        else
            axis = normalized(axis);

        const HairVec3 direction = segment.end - segment.start;
        const HairVec3 cameraToStart = camera.position - segment.start;
        const Real directionLengthSquared = lengthSquared(direction);

        Real parameter = 0;
        if (directionLengthSquared > std::numeric_limits<Real>::epsilon())
        {
            parameter = dot(cameraToStart, direction) / directionLengthSquared;
            parameter = std::max(Real(0), std::min(Real(1), parameter));
        }

        const HairVec3 closestPoint = segment.start + direction * parameter;
        const HairVec3 cameraToClosest = closestPoint - camera.position;
        const Real axial = dot(cameraToClosest, axis);
        const Real euclidean = length(cameraToClosest);

        if (flags)
        {
            const Real startDepth = dot(segment.start - camera.position, axis);
            const Real endDepth = dot(segment.end - camera.position, axis);
            if ((startDepth < Real(0) && endDepth > Real(0)) ||
                (startDepth > Real(0) && endDepth < Real(0)) ||
                startDepth == Real(0) || endDepth == Real(0))
            {
                *flags |= HSF_CAMERA_PLANE_CROSSED;
            }
        }

        return depthMode == HairDepthMode::Euclidean ? euclidean : axial;
    }

    bool HairSortGeometry::cameraInsideBounds(const HairVec3& camera,
                                              const HairVec3& boundsMin,
                                              const HairVec3& boundsMax, Real margin)
    {
        return camera.x >= boundsMin.x - margin && camera.x <= boundsMax.x + margin &&
               camera.y >= boundsMin.y - margin && camera.y <= boundsMax.y + margin &&
               camera.z >= boundsMin.z - margin && camera.z <= boundsMax.z + margin;
    }

    Real HairSortGeometry::closestSegmentPoints(const HairVec3& startA, const HairVec3& endA,
                                               const HairVec3& startB, const HairVec3& endB,
                                               HairVec3& closestA, HairVec3& closestB)
    {
        const HairVec3 directionA = endA - startA;
        const HairVec3 directionB = endB - startB;
        const HairVec3 offset = startA - startB;

        const Real a = dot(directionA, directionA);
        const Real e = dot(directionB, directionB);
        const Real f = dot(directionB, offset);
        const Real epsilon = std::numeric_limits<Real>::epsilon();

        Real parameterA = 0;
        Real parameterB = 0;

        if (a <= epsilon && e <= epsilon)
        {
            parameterA = 0;
            parameterB = 0;
        }
        else if (a <= epsilon)
        {
            parameterA = 0;
            parameterB = std::max(Real(0), std::min(Real(1), f / e));
        }
        else if (e <= epsilon)
        {
            parameterB = 0;
            const Real c = dot(directionA, offset);
            parameterA = std::max(Real(0), std::min(Real(1), -c / a));
        }
        else
        {
            const Real b = dot(directionA, directionB);
            const Real c = dot(directionA, offset);
            const Real denominator = a * e - b * b;

            if (denominator != Real(0))
                parameterA = std::max(Real(0),
                                      std::min(Real(1), (b * f - c * e) / denominator));
            else
                parameterA = 0;

            parameterB = (b * parameterA + f) / e;
            if (parameterB < Real(0))
            {
                parameterB = 0;
                parameterA = std::max(Real(0), std::min(Real(1), -c / a));
            }
            else if (parameterB > Real(1))
            {
                parameterB = 1;
                parameterA = std::max(Real(0), std::min(Real(1), (b - c) / a));
            }
        }

        closestA = startA + directionA * parameterA;
        closestB = startB + directionB * parameterB;
        return length(closestA - closestB);
    }

    size_t HairSortGeometry::findSegmentIntersections(
        const std::vector<HairStrandSegment>& segments,
        const HairCameraView& camera, Real epsilon,
        std::vector<HairSegmentIntersection>& intersections)
    {
        intersections.clear();

        for (uint32_t first = 0; first < segments.size(); ++first)
        {
            for (uint32_t second = first + 1; second < segments.size(); ++second)
            {
                HairVec3 closestA;
                HairVec3 closestB;
                const Real separation = closestSegmentPoints(
                    segments[first].start, segments[first].end,
                    segments[second].start, segments[second].end,
                    closestA, closestB);

                if (separation <= epsilon)
                {
                    HairSegmentIntersection intersection;
                    intersection.firstRow = first;
                    intersection.secondRow = second;
                    intersection.point = scale(add(closestA, closestB), Real(0.5));
                    intersection.separation = separation;
                    intersection.depth = axialDepth(intersection.point, camera);
                    intersections.push_back(intersection);
                }
            }
        }

        return intersections.size();
    }

    Real HairCoverageAccumulator::combineCoverage(Real first, Real second)
    {
        first = clampUnit(first);
        second = clampUnit(second);
        return first + second - first * second;
    }

    void HairCoverageAccumulator::accumulate(HairStrandSortTable& table)
    {
        table.accumulateCoverage();
    }

    HairCameraView HairSortAdapter::makeCameraView(const Camera& camera)
    {
        HairCameraView view;
        const Vector3& position = camera.getDerivedPosition();
        const Vector3 direction = camera.getDerivedDirection();

        view.position = HairVec3(static_cast<Real>(position.x),
                                 static_cast<Real>(position.y),
                                 static_cast<Real>(position.z));
        view.forward = HairVec3(static_cast<Real>(direction.x),
                                static_cast<Real>(direction.y),
                                static_cast<Real>(direction.z));
        view.nearClip = static_cast<Real>(camera.getNearClipDistance());
        view.farClip = static_cast<Real>(camera.getFarClipDistance());
        view.valid = HairSortGeometry::lengthSquared(view.forward) >
                     std::numeric_limits<Real>::epsilon();
        return view;
    }

    void HairSortAdapter::updateRowDepth(HairStrandSortRow& row, const Camera& camera,
                                         const HairStrandSegment& segment,
                                         HairDepthMode depthMode)
    {
        const HairCameraView view = makeCameraView(camera);
        uint32_t geometryFlags = 0;
        row.depth = HairSortGeometry::resolveSegmentDepth(segment, view, depthMode,
                                                          &geometryFlags);
        row.flags &= ~HSF_CAMERA_PLANE_CROSSED;
        row.flags |= geometryFlags;
    }

    void HairSortAdapter::applyCameraSegments(HairStrandSortTable& table, const Camera& camera,
                                              const std::vector<HairStrandSegment>& segments,
                                              const HairVec3* boundsMin,
                                              const HairVec3* boundsMax,
                                              HairDepthMode depthMode)
    {
        const HairCameraView view = makeCameraView(camera);
        const bool hasBounds = boundsMin != 0 && boundsMax != 0;
        const bool cameraInsideBounds = hasBounds &&
            HairSortGeometry::cameraInsideBounds(view.position, *boundsMin, *boundsMax);
        uint32_t insideCount = 0;

        const size_t count = std::min(table.size(), segments.size());
        for (size_t i = 0; i < count; ++i)
        {
            HairStrandSortRow& row = table.row(i);
            uint32_t geometryFlags = 0;
            row.depth = HairSortGeometry::resolveSegmentDepth(segments[i], view, depthMode,
                                                              &geometryFlags);
            row.flags &= ~(HSF_CAMERA_PLANE_CROSSED | HSF_CAMERA_INSIDE);
            row.flags |= geometryFlags;

            if (cameraInsideBounds)
            {
                row.flags |= HSF_CAMERA_INSIDE;
                ++insideCount;
            }
        }

        table.setCameraInsideHair(cameraInsideBounds, insideCount);
    }

    HairStrandSortTable::HairStrandSortTable()
        : mFrameId(0), mCameraInsideHair(false), mCameraInsideStrandCount(0),
          mIntersectingPairCount(0)
    {
        mRadixCounts.resize(65536);
    }

    HairStrandSortTable::HairStrandSortTable(size_t capacity)
        : mFrameId(0), mCameraInsideHair(false), mCameraInsideStrandCount(0),
          mIntersectingPairCount(0)
    {
        reserve(capacity);
        mRadixCounts.resize(65536);
    }

    void HairStrandSortTable::clear(uint64 frameId)
    {
        mRows.clear();
        mOrder.clear();
        mEntries.clear();
        mTempEntries.clear();
        mFrameId = frameId;
        mCameraInsideHair = false;
        mCameraInsideStrandCount = 0;
        mIntersectingPairCount = 0;
    }

    void HairStrandSortTable::reserve(size_t capacity)
    {
        mRows.reserve(capacity);
        mOrder.reserve(capacity);
        mEntries.reserve(capacity);
        mTempEntries.reserve(capacity);
    }

    HairStrandSortRow& HairStrandSortTable::addStrand(
        uint32 strandId, Real depth, Real coverage, uint32 renderableIndex, uint64 sortKey)
    {
        HairStrandSortRow row;
        row.strandId = strandId;
        row.renderableIndex = renderableIndex;
        row.sourceIndex = static_cast<uint32_t>(mRows.size());
        row.depth = depth;
        row.coverage = coverage;
        row.sortKey = sortKey;
        mRows.push_back(row);
        return mRows.back();
    }

    HairStrandSortRow& HairStrandSortTable::addRow(const HairStrandSortRow& input)
    {
        HairStrandSortRow row = input;
        row.sourceIndex = static_cast<uint32_t>(mRows.size());
        mRows.push_back(row);
        return mRows.back();
    }

    void HairStrandSortTable::setCameraInsideHair(bool inside, uint32 insideStrandCount)
    {
        mCameraInsideHair = inside;
        mCameraInsideStrandCount = insideStrandCount;
    }

    void HairStrandSortTable::markIntersections(
        const std::vector<HairSegmentIntersection>& intersections)
    {
        for (const HairSegmentIntersection& intersection : intersections)
        {
            if (intersection.firstRow < mRows.size() &&
                intersection.secondRow < mRows.size())
            {
                mRows[intersection.firstRow].flags |= HSF_INTERSECTS;
                mRows[intersection.secondRow].flags |= HSF_INTERSECTS;
                ++mIntersectingPairCount;
            }
        }
    }

    uint64 HairStrandSortTable::makeSortKey(Real depth, uint32 tieOrdinal,
                                            HairTieBreak tieBreak, uint32 strandId)
    {
        const float depthAsFloat = static_cast<float>(depth);
        const uint32 ascendingDepth = encodeFloatOrder(depthAsFloat);
        const uint32 farToNearRank = ~ascendingDepth;
        const uint32 tieValue = tieBreak == HairTieBreak::StrandId ? strandId : tieOrdinal;
        return (static_cast<uint64>(farToNearRank) << 32) | static_cast<uint64>(tieValue);
    }

    void HairStrandSortTable::normalizeRowsAndBuildKeys(const HairSortConfig& config)
    {
        const size_t count = mRows.size();
        mEntries.resize(count);

        for (size_t i = 0; i < count; ++i)
        {
            HairStrandSortRow& row = mRows[i];
            row.sourceIndex = static_cast<uint32_t>(i);
            row.orderIndex = std::numeric_limits<uint32_t>::max();

            if (!std::isfinite(row.coverage))
            {
                row.coverage = Real(0);
                row.flags |= HSF_INVALID | HSF_COVERAGE_CLAMPED;
            }
            else if (row.coverage < Real(0) || row.coverage > Real(1))
            {
                row.coverage = clampUnit(row.coverage);
                row.flags |= HSF_COVERAGE_CLAMPED;
            }

            if (row.coverage >= Real(1))
                row.flags |= HSF_COVERAGE_SATURATED;
            else if (row.coverage <= Real(0))
                row.flags |= HSF_COVERAGE_ZERO;

            if (!std::isfinite(row.depth))
            {
                row.depth = std::numeric_limits<Real>::infinity();
                row.flags |= HSF_INVALID | HSF_DEPTH_NORMALIZED;
            }

            row.sortKey = makeSortKey(row.depth, row.sourceIndex, config.tieBreak,
                                      row.strandId);
            mEntries[i].key = row.sortKey;
            mEntries[i].rowIndex = static_cast<uint32_t>(i);
        }
    }

    void HairStrandSortTable::radixSortEntries()
    {
        const size_t count = mEntries.size();
        if (count <= 1)
            return;

        if (mTempEntries.size() != count)
            mTempEntries.resize(count);
        if (mRadixCounts.size() != 65536)
            mRadixCounts.assign(65536, 0);

        for (int shift = 0; shift < 64; shift += 16)
        {
            std::fill(mRadixCounts.begin(), mRadixCounts.end(), 0u);

            for (size_t i = 0; i < count; ++i)
            {
                const uint32 digit = static_cast<uint32_t>(
                    (mEntries[i].key >> shift) & 0xFFFFu);
                ++mRadixCounts[digit];
            }

            uint32 offset = 0;
            for (uint32 digit = 0; digit < 65536; ++digit)
            {
                const uint32 bucketCount = mRadixCounts[digit];
                mRadixCounts[digit] = offset;
                offset += bucketCount;
            }

            for (size_t i = 0; i < count; ++i)
            {
                const uint32 digit = static_cast<uint32_t>(
                    (mEntries[i].key >> shift) & 0xFFFFu);
                mTempEntries[mRadixCounts[digit]++] = mEntries[i];
            }

            mEntries.swap(mTempEntries);
        }
    }

    void HairStrandSortTable::writeOrder()
    {
        const size_t count = mEntries.size();
        mOrder.resize(count);
        for (uint32 position = 0; position < count; ++position)
        {
            const uint32 rowIndex = mEntries[position].rowIndex;
            mOrder[position] = rowIndex;
            mRows[rowIndex].orderIndex = position;
        }
    }

    void HairStrandSortTable::accumulateCoverageIntoRows()
    {
        Real transmittance = Real(1);
        for (uint32 position = 0; position < mOrder.size(); ++position)
        {
            HairStrandSortRow& row = mRows[mOrder[position]];
            const Real coverage = clampUnit(row.coverage);
            row.coverageIncrement = coverage * transmittance;
            transmittance *= Real(1) - coverage;
            row.remainingTransmittance = transmittance;
            row.cumulativeCoverage = Real(1) - transmittance;
        }
    }

    void HairStrandSortTable::accumulateCoverage()
    {
        if (!mOrder.empty() && mOrder.size() == mRows.size())
            accumulateCoverageIntoRows();
    }

    HairSortReport HairStrandSortTable::sortFrame(const HairSortConfig& config)
    {
        const uint64 start = nowNanoseconds();
        normalizeRowsAndBuildKeys(config);
        const uint64 keysFinished = nowNanoseconds();

        radixSortEntries();
        writeOrder();
        const uint64 sortFinished = nowNanoseconds();

        if (config.accumulateCoverage)
            accumulateCoverageIntoRows();
        const uint64 finished = nowNanoseconds();

        HairSortReport report;
        report.frameId = mFrameId;
        report.strandCount = static_cast<uint32_t>(mRows.size());
        report.cameraInsideHair = mCameraInsideHair;
        report.cameraInsideStrandCount = mCameraInsideStrandCount;
        report.intersectingPairCount = mIntersectingPairCount;
        report.keyBuildNanoseconds = keysFinished - start;
        report.sortNanoseconds = sortFinished - keysFinished;
        report.totalNanoseconds = finished - start;
        report.withinBudget =
            report.keyBuildNanoseconds + report.sortNanoseconds <= config.budgetNanoseconds;

        if (mRows.empty())
        {
            report.stable = false;
            appendIssue(report, HairSortIssueCode::EmptyTable, 0, 0, 0,
                        "hair strand table is empty");
            return report;
        }

        uint32 saturatedCount = 0;
        uint32 zeroCount = 0;
        uint32 cameraInsideCount = 0;
        bool invalidRow = false;
        for (size_t i = 0; i < mRows.size(); ++i)
        {
            const HairStrandSortRow& row = mRows[i];
            if (row.coverage >= Real(1))
                ++saturatedCount;
            if (row.coverage <= Real(0))
                ++zeroCount;
            if ((row.flags & HSF_CAMERA_INSIDE) != 0)
                ++cameraInsideCount;
            if ((row.flags & HSF_INVALID) != 0)
                invalidRow = true;
        }
        report.saturatedCoverageCount = saturatedCount;
        report.zeroCoverageCount = zeroCount;
        report.cameraInsideStrandCount = cameraInsideCount;
        if (mCameraInsideHair || cameraInsideCount > 0)
            report.cameraInsideHair = true;

        bool orderValid = true;
        if (mOrder.size() != mRows.size())
        {
            orderValid = false;
            appendIssue(report, HairSortIssueCode::MissingSortEntry,
                        static_cast<uint32_t>(mOrder.size()),
                        static_cast<Real>(mRows.size()),
                        static_cast<Real>(mOrder.size()),
                        "sorted order size does not match row count");
        }
        else
        {
            for (uint32_t position = 0; position < mOrder.size(); ++position)
            {
                const uint32 rowIndex = mOrder[position];
                if (rowIndex >= mRows.size() || mRows[rowIndex].orderIndex != position)
                {
                    orderValid = false;
                    appendIssue(report, HairSortIssueCode::OrderPermutationMismatch,
                                position, static_cast<Real>(position),
                                static_cast<Real>(rowIndex),
                                "radix output did not write a unique draw position");
                    break;
                }
            }

            if (orderValid)
            {
                for (uint32_t position = 1; position < mOrder.size(); ++position)
                {
                    const HairStrandSortRow& previous = mRows[mOrder[position - 1]];
                    const HairStrandSortRow& current = mRows[mOrder[position]];
                    if (previous.sortKey > current.sortKey)
                    {
                        orderValid = false;
                        appendIssue(report, HairSortIssueCode::SortOrderViolation,
                                    mOrder[position],
                                    static_cast<Real>(previous.sortKey),
                                    static_cast<Real>(current.sortKey),
                                    "far-to-near sort key is not nondecreasing");
                        break;
                    }
                }
            }
        }
        report.stable = orderValid;

        if (saturatedCount > 0)
            appendIssue(report, HairSortIssueCode::CoverageSaturated, 0, Real(1),
                        static_cast<Real>(saturatedCount),
                        "coverage reached the saturated clamp");
        if (report.cameraInsideHair)
            appendIssue(report, HairSortIssueCode::CameraInsideHair, 0, 0,
                        static_cast<Real>(cameraInsideCount),
                        "camera is inside the hair volume");
        if (mIntersectingPairCount > 0)
            appendIssue(report, HairSortIssueCode::IntersectingStrands, 0, 0,
                        static_cast<Real>(mIntersectingPairCount),
                        "intersecting strand contacts were marked");
        if (invalidRow)
            appendIssue(report, HairSortIssueCode::NonFiniteDepth, 0, 0, 0,
                        "one or more depth/coverage values were invalid and normalized");
        if (!report.withinBudget)
        {
            addReportIssue(report, HairSortIssueCode::SortTimeExceeded,
                           static_cast<uint32_t>(mRows.size()), 0,
                           static_cast<Real>(config.budgetNanoseconds),
                           static_cast<Real>(report.keyBuildNanoseconds +
                                             report.sortNanoseconds),
                           "sort pipeline exceeded the per-frame budget");
        }

        return report;
    }

    HairSortReport HairStrandSortTable::validate(const HairSortConfig& config) const
    {
        return buildReport(config, false);
    }

    void HairStrandSortTable::appendIssue(HairSortReport& report,
                                          HairSortIssueCode code, uint32 rowIndex,
                                          Real expected, Real actual,
                                          const char* detail) const
    {
        addReportIssue(report, code, rowIndex,
                       rowIndex < mRows.size() ? mRows[rowIndex].strandId : 0,
                       expected, actual, detail);
    }

    HairSortReport HairStrandSortTable::buildReport(const HairSortConfig& config,
                                                    bool /*measure*/) const
    {
        HairSortReport report;
        report.frameId = mFrameId;
        report.strandCount = static_cast<uint32_t>(mRows.size());
        report.cameraInsideHair = mCameraInsideHair;
        report.cameraInsideStrandCount = mCameraInsideStrandCount;
        report.intersectingPairCount = mIntersectingPairCount;

        const size_t count = mRows.size();
        if (count == 0)
        {
            report.stable = false;
            appendIssue(report, HairSortIssueCode::EmptyTable, 0, 0, 0,
                        "hair strand table is empty");
            return report;
        }

        std::unordered_map<uint32_t, uint32_t> strandIdCounts;
        strandIdCounts.reserve(count * 2);

        uint32 saturatedCount = 0;
        uint32 zeroCount = 0;
        uint32 cameraInsideCount = 0;
        bool invalidRow = false;

        for (size_t i = 0; i < count; ++i)
        {
            const HairStrandSortRow& row = mRows[i];
            ++strandIdCounts[row.strandId];

            if (row.coverage >= Real(1))
                ++saturatedCount;
            if (row.coverage <= Real(0))
                ++zeroCount;
            if ((row.flags & HSF_CAMERA_INSIDE) != 0)
                ++cameraInsideCount;
            if ((row.flags & HSF_INVALID) != 0)
                invalidRow = true;

            const uint64 expectedKey = makeSortKey(row.depth, row.sourceIndex,
                                                   config.tieBreak, row.strandId);
            if (row.sortKey != expectedKey)
                appendIssue(report, HairSortIssueCode::InvalidSortKey,
                            static_cast<uint32_t>(i),
                            static_cast<Real>(expectedKey),
                            static_cast<Real>(row.sortKey),
                            "row sort key does not match depth/tie packing");
        }

        report.saturatedCoverageCount = saturatedCount;
        report.zeroCoverageCount = zeroCount;
        report.cameraInsideStrandCount = cameraInsideCount;

        uint32 duplicateExtraRows = 0;
        for (const auto& entry : strandIdCounts)
        {
            if (entry.second > 1)
                duplicateExtraRows += entry.second - 1;
        }
        report.duplicateStrandIdCount = duplicateExtraRows;
        if (duplicateExtraRows > 0)
        {
            appendIssue(report, HairSortIssueCode::DuplicateStrandId, 0,
                        static_cast<Real>(0), static_cast<Real>(duplicateExtraRows),
                        "duplicate strand ids remain source-stable");
        }

        if (saturatedCount > 0)
        {
            appendIssue(report, HairSortIssueCode::CoverageSaturated, 0,
                        Real(1), static_cast<Real>(saturatedCount),
                        "coverage reached the saturated clamp");
        }
        if (mCameraInsideHair || cameraInsideCount > 0)
        {
            report.cameraInsideHair = true;
            appendIssue(report, HairSortIssueCode::CameraInsideHair, 0,
                        0, static_cast<Real>(cameraInsideCount),
                        "camera is inside the hair volume");
        }
        if (mIntersectingPairCount > 0)
        {
            appendIssue(report, HairSortIssueCode::IntersectingStrands, 0,
                        0, static_cast<Real>(mIntersectingPairCount),
                        "intersecting strand contacts were marked");
        }
        if (invalidRow)
        {
            appendIssue(report, HairSortIssueCode::NonFiniteDepth, 0, 0, 0,
                        "one or more depth/coverage values were invalid and normalized");
        }

        std::vector<uint32_t> depthOrder(count);
        for (uint32_t i = 0; i < count; ++i)
            depthOrder[i] = i;
        std::sort(depthOrder.begin(), depthOrder.end(),
                  [this](uint32_t first, uint32_t second)
                  {
                      return mRows[first].depth < mRows[second].depth;
                  });

        for (size_t i = 0; i < depthOrder.size();)
        {
            size_t j = i + 1;
            while (j < depthOrder.size() &&
                   mRows[depthOrder[j]].depth == mRows[depthOrder[i]].depth)
            {
                ++j;
            }
            const uint64 groupSize = static_cast<uint64>(j - i);
            if (groupSize > 1)
            {
                ++report.equalDepthGroupCount;
                report.equalDepthPairCount += groupSize * (groupSize - 1) / 2;
            }
            i = j;
        }

        bool orderValid = true;
        if (mOrder.size() != count)
        {
            orderValid = false;
            appendIssue(report, HairSortIssueCode::MissingSortEntry,
                        static_cast<uint32_t>(mOrder.size()),
                        static_cast<Real>(count), static_cast<Real>(mOrder.size()),
                        "sorted order size does not match row count");
        }
        else
        {
            std::vector<unsigned char> seen(count, 0);
            uint32 firstViolationRow = 0;
            bool permutationValid = true;

            for (uint32 position = 0; position < count; ++position)
            {
                const uint32 rowIndex = mOrder[position];
                if (rowIndex >= count || seen[rowIndex] != 0)
                {
                    permutationValid = false;
                    orderValid = false;
                    firstViolationRow = position;
                    appendIssue(report, HairSortIssueCode::OrderPermutationMismatch,
                                position, static_cast<Real>(count),
                                static_cast<Real>(rowIndex),
                                "sorted order is not a unique permutation");
                    break;
                }
                seen[rowIndex] = 1;

                if (mRows[rowIndex].orderIndex != position)
                {
                    permutationValid = false;
                    orderValid = false;
                    appendIssue(report, HairSortIssueCode::OrderPermutationMismatch,
                                rowIndex, static_cast<Real>(position),
                                static_cast<Real>(mRows[rowIndex].orderIndex),
                                "row draw position was not written");
                }
            }

            if (permutationValid)
            {
                for (uint32 position = 1; position < count; ++position)
                {
                    const HairStrandSortRow& previous = mRows[mOrder[position - 1]];
                    const HairStrandSortRow& current = mRows[mOrder[position]];
                    if (previous.sortKey > current.sortKey)
                    {
                        orderValid = false;
                        firstViolationRow = mOrder[position];
                        appendIssue(report, HairSortIssueCode::SortOrderViolation,
                                   firstViolationRow,
                                   static_cast<Real>(previous.sortKey),
                                   static_cast<Real>(current.sortKey),
                                   "far-to-near sort key is not nondecreasing");
                        break;
                    }
                }
            }
        }

        report.stable = orderValid;
        return report;
    }

    HairSortReport HairSortStabilityValidator::validate(
        const HairStrandSortTable& table, const HairSortConfig& config) const
    {
        return table.validate(config);
    }

    bool HairSortStabilityValidator::checkRepeatedSortStable(
        const HairStrandSortTable& table, const HairSortConfig& config,
        HairSortReport& report) const
    {
        report = table.validate(config);

        HairStrandSortTable repeatedTable = table;
        const HairSortReport repeatedReport = repeatedTable.sortFrame(config);

        const bool orderMatches = table.sortedOrder() == repeatedTable.sortedOrder();
        const bool stable = report.stable && repeatedReport.stable && orderMatches;
        if (!stable && report.issueCount < HairSortReport::MAX_ISSUES)
        {
            addReportIssue(report, HairSortIssueCode::StableOrderChanged,
                           static_cast<uint32_t>(table.size()), 0, 1,
                           orderMatches ? 0 : 1,
                           "repeated per-frame sort produced a different order");
            report.stable = false;
        }
        return stable;
    }

} // namespace Ogre
