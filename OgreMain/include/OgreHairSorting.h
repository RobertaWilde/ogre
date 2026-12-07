/*
 * Hair strand depth table, coverage accumulation and sorting stability checks.
 */
#ifndef __OgreHairSorting_H__
#define __OgreHairSorting_H__

#include "OgrePrerequisites.h"
#include "OgreHeaderPrefix.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace Ogre
{
    /** Depth convention used when turning strand geometry into a sort depth. */
    enum class HairDepthMode : uint8
    {
        /// Signed distance along the camera forward axis; positive means in front.
        Axial = 0,
        /// Euclidean distance from the camera to the closest point on the strand.
        Euclidean = 1
    };

    /** Deterministic tie break for rows whose encoded depth is identical. */
    enum class HairTieBreak : uint8
    {
        /// Use the stable table insertion/source ordinal.
        SourceOrder = 0,
        /// Use the application strand id; equal ids remain source-stable.
        StrandId = 1
    };

    /** Machine-readable hair sorting validation codes. */
    enum class HairSortIssueCode : uint16
    {
        None = 0,
        EmptyTable,
        InvalidStrandId,
        DuplicateStrandId,
        InvalidCoverage,
        NonFiniteDepth,
        InvalidSortKey,
        MissingSortEntry,
        OrderPermutationMismatch,
        SortOrderViolation,
        StableOrderChanged,
        IntersectingStrands,
        CameraInsideHair,
        CoverageSaturated,
        SortTimeExceeded
    };

    /** Per-row diagnostic flags. */
    enum HairStrandFlag : uint32
    {
        HSF_NONE = 0,
        HSF_DEPTH_NORMALIZED = 1u << 0,
        HSF_COVERAGE_CLAMPED = 1u << 1,
        HSF_COVERAGE_SATURATED = 1u << 2,
        HSF_COVERAGE_ZERO = 1u << 3,
        HSF_CAMERA_PLANE_CROSSED = 1u << 4,
        HSF_CAMERA_INSIDE = 1u << 5,
        HSF_INTERSECTS = 1u << 6,
        HSF_INVALID = 1u << 31
    };

    /** Small world-space vector used by the geometry-only sorting helpers. */
    struct _OgreExport HairVec3
    {
        Real x = 0;
        Real y = 0;
        Real z = 0;

        HairVec3() = default;
        HairVec3(Real xValue, Real yValue, Real zValue)
            : x(xValue), y(yValue), z(zValue)
        {
        }

        HairVec3 operator+(const HairVec3& other) const
        {
            return HairVec3(x + other.x, y + other.y, z + other.z);
        }

        HairVec3 operator-(const HairVec3& other) const
        {
            return HairVec3(x - other.x, y - other.y, z - other.z);
        }

        HairVec3 operator*(Real scale) const
        {
            return HairVec3(x * scale, y * scale, z * scale);
        }

        HairVec3& operator+=(const HairVec3& other)
        {
            x += other.x;
            y += other.y;
            z += other.z;
            return *this;
        }

        HairVec3& operator-=(const HairVec3& other)
        {
            x -= other.x;
            y -= other.y;
            z -= other.z;
            return *this;
        }
    };

    /** Camera pose in the scalar form consumed by the hair depth helpers. */
    struct _OgreExport HairCameraView
    {
        HairVec3 position;
        HairVec3 forward;
        Real nearClip = Real(0.01);
        Real farClip = Real(1000.0);
        bool valid = false;
    };

    /** One straight segment approximation of a hair strand. */
    struct _OgreExport HairStrandSegment
    {
        HairVec3 start;
        HairVec3 end;
    };

    /** Closest-contact information for two intersecting or nearly intersecting strands. */
    struct _OgreExport HairSegmentIntersection
    {
        uint32 firstRow = 0;
        uint32 secondRow = 0;
        HairVec3 point;
        Real separation = 0;
        Real depth = 0;
    };

    /**
     * One row of the required strand table.
     *
     * The logical table key is the tuple (strand, depth, coverage, sort key).
     * `depth` is the camera-space ordering depth selected for the whole strand,
     * `coverage` is the clamped strand coverage/alpha in [0, 1], and `sortKey`
     * is the monotonic integer key used by the per-frame radix sort.
     */
    struct _OgreExport HairStrandSortRow
    {
        uint32 strandId = 0;
        uint32 renderableIndex = std::numeric_limits<uint32_t>::max();
        uint32 sourceIndex = 0;

        Real depth = 0;
        Real coverage = 1;
        uint64 sortKey = 0;

        uint32 flags = HSF_NONE;
        uint32 orderIndex = std::numeric_limits<uint32_t>::max();

        /// Cumulative coverage through this row in far-to-near draw order.
        Real cumulativeCoverage = 0;
        /// Product of (1 - coverage) through this row.
        Real remainingTransmittance = 1;
        /// coverage * previous remaining transmittance added by this row.
        Real coverageIncrement = 0;
    };

    /** Per-frame sorting policy and performance budget. */
    struct _OgreExport HairSortConfig
    {
        HairTieBreak tieBreak = HairTieBreak::SourceOrder;
        bool accumulateCoverage = true;
        bool validateOrder = true;
        uint64 budgetNanoseconds = 4000000;
        Real intersectionEpsilon = Real(1e-4);
    };

    /** One bounded diagnostic finding. */
    struct _OgreExport HairSortIssue
    {
        HairSortIssueCode code = HairSortIssueCode::None;
        uint32 strandId = 0;
        uint32 rowIndex = 0;
        Real expected = 0;
        Real actual = 0;
        const char* detail = "";
    };

    /** Result of one per-frame sort, accumulation and stability check. */
    struct _OgreExport HairSortReport
    {
        static const size_t MAX_ISSUES = 32;

        bool stable = false;
        bool withinBudget = false;
        uint64 frameId = 0;
        uint32 strandCount = 0;
        uint32 equalDepthGroupCount = 0;
        uint64 equalDepthPairCount = 0;
        uint32 duplicateStrandIdCount = 0;
        uint64 intersectingPairCount = 0;
        uint32 saturatedCoverageCount = 0;
        uint32 zeroCoverageCount = 0;
        uint32 cameraInsideStrandCount = 0;
        bool cameraInsideHair = false;

        uint64 keyBuildNanoseconds = 0;
        uint64 sortNanoseconds = 0;
        uint64 totalNanoseconds = 0;

        size_t issueCount = 0;
        HairSortIssue issues[MAX_ISSUES];

        bool hasIssue(HairSortIssueCode code) const;
        const HairSortIssue* findIssue(HairSortIssueCode code) const;
        String describe() const;
    };

    /**
     * Reusable per-frame table and sorting engine.
     *
     * The table owns compact POD rows, the output order, radix entries and
     * counting storage. Capacity is retained between frames so a 100k-strand
     * scene does not repeatedly allocate the hot arrays.
     */
    class _OgreExport HairStrandSortTable
    {
    public:
        HairStrandSortTable();
        explicit HairStrandSortTable(size_t capacity);

        void clear(uint64 frameId = 0);
        void reserve(size_t capacity);

        size_t size() const { return mRows.size(); }
        bool empty() const { return mRows.empty(); }
        uint64 frameId() const { return mFrameId; }
        void setFrameId(uint64 frameId) { mFrameId = frameId; }

        HairStrandSortRow& addStrand(uint32 strandId, Real depth, Real coverage,
                                     uint32 renderableIndex = std::numeric_limits<uint32_t>::max(),
                                     uint64 sortKey = 0);
        HairStrandSortRow& addRow(const HairStrandSortRow& row);

        HairStrandSortRow& row(size_t index) { return mRows[index]; }
        const HairStrandSortRow& row(size_t index) const { return mRows[index]; }

        std::vector<HairStrandSortRow>& rows() { return mRows; }
        const std::vector<HairStrandSortRow>& rows() const { return mRows; }

        /// Indices into rows(), ordered far-to-near for transparent blending.
        std::vector<uint32_t>& sortedOrder() { return mOrder; }
        const std::vector<uint32_t>& sortedOrder() const { return mOrder; }

        void setCameraInsideHair(bool inside, uint32 insideStrandCount = 0);
        void markIntersections(const std::vector<HairSegmentIntersection>& intersections);

        /** Build keys, radix-sort, write draw positions and accumulate coverage. */
        HairSortReport sortFrame(const HairSortConfig& config = HairSortConfig());

        /** Validate the current sorted order without rebuilding it. */
        HairSortReport validate(const HairSortConfig& config = HairSortConfig()) const;

        /** Recompute cumulative coverage for the current sorted order. */
        void accumulateCoverage();

        /** Pack a depth and deterministic tie ordinal into a monotonic sort key. */
        static uint64 makeSortKey(Real depth, uint32 tieOrdinal,
                                  HairTieBreak tieBreak = HairTieBreak::SourceOrder,
                                  uint32 strandId = 0);

    private:
        struct SortEntry
        {
            uint64 key;
            uint32 rowIndex;
        };

        HairSortReport buildReport(const HairSortConfig& config, bool measure) const;
        void normalizeRowsAndBuildKeys(const HairSortConfig& config);
        void radixSortEntries();
        void writeOrder();
        void accumulateCoverageIntoRows();
        void appendIssue(HairSortReport& report, HairSortIssueCode code, uint32 rowIndex,
                         Real expected = 0, Real actual = 0, const char* detail = "") const;

        std::vector<HairStrandSortRow> mRows;
        std::vector<uint32_t> mOrder;
        std::vector<SortEntry> mEntries;
        std::vector<SortEntry> mTempEntries;
        std::vector<uint32_t> mRadixCounts;

        uint64 mFrameId;
        bool mCameraInsideHair;
        uint32 mCameraInsideStrandCount;
        uint32 mIntersectingPairCount;
    };

    /** Pure scalar geometry and boundary detection for strand segments. */
    class _OgreExport HairSortGeometry
    {
    public:
        static HairVec3 subtract(const HairVec3& a, const HairVec3& b);
        static HairVec3 add(const HairVec3& a, const HairVec3& b);
        static HairVec3 scale(const HairVec3& value, Real scale);
        static Real dot(const HairVec3& a, const HairVec3& b);
        static Real lengthSquared(const HairVec3& value);
        static Real length(const HairVec3& value);
        static HairVec3 normalized(const HairVec3& value);

        static Real axialDepth(const HairVec3& point, const HairCameraView& camera);

        /**
         * Resolve one strand's representative depth.
         *
         * Axial mode uses the closest point on the segment to the camera and
         * projects it onto the camera forward axis. Euclidean mode returns the
         * closest-point distance. A segment crossing the camera plane sets
         * HSF_CAMERA_PLANE_CROSSED in the optional flags.
         */
        static Real resolveSegmentDepth(const HairStrandSegment& segment,
                                        const HairCameraView& camera,
                                        HairDepthMode depthMode,
                                        uint32* flags = 0);

        static bool cameraInsideBounds(const HairVec3& camera,
                                       const HairVec3& boundsMin,
                                       const HairVec3& boundsMax,
                                       Real margin = 0);

        /**
         * Find exact or epsilon-close segment contacts. This is intentionally
         * O(N^2) and is intended for small validation groups or offline probes;
         * the 100k-frame hot path uses the table's precomputed depth keys.
         */
        static size_t findSegmentIntersections(
            const std::vector<HairStrandSegment>& segments,
            const HairCameraView& camera, Real epsilon,
            std::vector<HairSegmentIntersection>& intersections);

        /** Closest points and separation between two finite segments. */
        static Real closestSegmentPoints(const HairVec3& startA, const HairVec3& endA,
                                         const HairVec3& startB, const HairVec3& endB,
                                         HairVec3& closestA, HairVec3& closestB);
    };

    /** Coverage compositing helpers. */
    class _OgreExport HairCoverageAccumulator
    {
    public:
        /** Union coverage of two independent [0,1] coverage values. */
        static Real combineCoverage(Real first, Real second);

        /** Fill cumulative/transmittance fields using the table's current order. */
        static void accumulate(HairStrandSortTable& table);
    };

    /** Adapter from Ogre Camera and world-space strand segments to the table. */
    class _OgreExport HairSortAdapter
    {
    public:
        static HairCameraView makeCameraView(const Camera& camera);

        /** Compute and assign a row depth from a world-space strand segment. */
        static void updateRowDepth(HairStrandSortRow& row, const Camera& camera,
                                   const HairStrandSegment& segment,
                                   HairDepthMode depthMode = HairDepthMode::Axial);

        /**
         * Populate depths and camera-inside state for rows and segments with
         * matching indices. Bounds are optional; when supplied they test the
         * camera position against the hair volume.
         */
        static void applyCameraSegments(HairStrandSortTable& table, const Camera& camera,
                                        const std::vector<HairStrandSegment>& segments,
                                        const HairVec3* boundsMin = 0,
                                        const HairVec3* boundsMax = 0,
                                        HairDepthMode depthMode = HairDepthMode::Axial);
    };

    /** Stateless checker used by tests and optional frame diagnostics. */
    class _OgreExport HairSortStabilityValidator
    {
    public:
        HairSortReport validate(const HairStrandSortTable& table,
                                const HairSortConfig& config = HairSortConfig()) const;

        /** Sort a reusable copy and compare its order signature with the table. */
        bool checkRepeatedSortStable(const HairStrandSortTable& table,
                                     const HairSortConfig& config,
                                     HairSortReport& report) const;
    };

    _OgreExport const char* hairSortIssueCodeToString(HairSortIssueCode code);

} // namespace Ogre

#include "OgreHeaderSuffix.h"

#endif
