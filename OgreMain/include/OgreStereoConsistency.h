/*
 * Stereo rendering consistency table and per-frame validator for Ogre.
 */
#ifndef __StereoConsistency_H__
#define __StereoConsistency_H__

#include "OgrePrerequisites.h"
#include "OgreMatrix4.h"
#include "OgreVector3.h"
#include "OgreVector2.h"
#include "OgreQuaternion.h"
#include "OgrePlane.h"
#include "OgrePixelFormat.h"
#include "OgreFrustum.h"
#include "OgreHeaderPrefix.h"

#include <cstdint>

namespace Ogre
{
    class Texture;

    /** Identifies one physical eye in a stereo frame. */
    enum class StereoEye : uint8
    {
        Left = 0,
        Right = 1
    };

    /** Rendering topology observed by the consistency table. */
    enum class StereoMode : uint8
    {
        Stereo = 0,
        MonocularFallback = 1
    };

    /** Severity of a consistency finding. */
    enum class StereoIssueSeverity : uint8
    {
        Error = 0,
        Warning = 1
    };

    /** Machine-readable consistency failure codes. */
    enum class StereoIssueCode : uint16
    {
        None = 0,
        NoActiveEye,
        InvalidEyeId,
        InvalidProjection,
        ProjectionMirrorMismatch,
        ProjectionParameterMismatch,
        EyeOrientationMismatch,
        IpdMismatch,
        InvalidCullVolume,
        CullVolumeNotShared,
        SharedCullDoesNotContainEye,
        ShadowMapMissing,
        ShadowResolutionMismatch,
        ShadowFormatMismatch,
        ShadowCameraMatrixMismatch,
        ShadowFrameDesynchronised,
        ShadowMapNotUpdated,
        FrameIdMismatch,
        MonocularFallback,
        MonocularFallbackNotAllowed
    };

    /** One bounded diagnostic entry. No heap allocation is required. */
    struct _OgreExport StereoIssue
    {
        StereoIssueCode code = StereoIssueCode::None;
        StereoEye eye = StereoEye::Left;
        StereoIssueSeverity severity = StereoIssueSeverity::Error;
        Real expected = 0;
        Real actual = 0;
        const char* detail = "";
    };

    /** Snapshot of the projection matrix and the parameters that generated it. */
    struct _OgreExport StereoProjectionSnapshot
    {
        Matrix4 projectionMatrix = Matrix4::IDENTITY;
        ProjectionType projectionType = PT_PERSPECTIVE;
        Real nearClip = 0;
        Real farClip = 0;
        Real aspect = 1.0;
        Real fovYRadians = 0;
        Real focalLength = 1.0;
        Vector2 frustumOffset = Vector2::ZERO;
        bool valid = false;
    };

    /**
     * Snapshot of a world-space clipping body.
     *
     * The planes use Ogre's positive-inside convention. The eight corners are
     * stored so validation can test containment without touching scene graph
     * or render-system state.
     */
    struct _OgreExport StereoCullFrustumSnapshot
    {
        const Frustum* source = nullptr;
        Plane planes[6];
        Vector3 corners[8];
        uint64 revision = 0;
        bool valid = false;
    };

    /** Snapshot of one eye's shadow map and its light-space transform. */
    struct _OgreExport StereoShadowMapSnapshot
    {
        const Texture* texture = nullptr;
        String name;
        uint32 width = 0;
        uint32 height = 0;
        PixelFormat format = PF_UNKNOWN;
        uint64 frameId = 0;
        Matrix4 shadowViewProjection = Matrix4::IDENTITY;
        bool valid = false;
        bool renderedForFrame = false;
    };

    /**
     * One row of the required eye table:
     * eye -> projection matrix -> cull frustum -> shadow map.
     */
    struct _OgreExport StereoEyeBinding
    {
        StereoEye eye = StereoEye::Left;
        bool active = false;
        uint64 frameId = 0;
        Vector3 eyePosition = Vector3::ZERO;
        Quaternion eyeOrientation = Quaternion::IDENTITY;
        StereoProjectionSnapshot projection;
        StereoCullFrustumSnapshot cullFrustum;
        StereoShadowMapSnapshot shadowMap;
    };

    /** Fixed two-eye frame table with one optional shared cull volume. */
    class _OgreExport StereoEyeBindingTable
    {
    public:
        static constexpr size_t MAX_EYES = 2;

        StereoEyeBindingTable();

        void clear(uint64 frameId = 0);

        StereoEyeBinding& binding(StereoEye eye);
        const StereoEyeBinding& binding(StereoEye eye) const;

        StereoEyeBinding& leftEye();
        StereoEyeBinding& rightEye();
        const StereoEyeBinding& leftEye() const;
        const StereoEyeBinding& rightEye() const;

        void setSharedCullFrustum(const StereoCullFrustumSnapshot& cullFrustum);
        const StereoCullFrustumSnapshot& getSharedCullFrustum() const;

        size_t activeEyeCount() const;
        StereoMode inferMode() const;

        uint64 frameId = 0;

    private:
        StereoEyeBinding mBindings[MAX_EYES];
        StereoCullFrustumSnapshot mSharedCullFrustum;
    };

    /** Tolerances and policy for one frame validation. */
    struct _OgreExport StereoConsistencyConfig
    {
        Real matrixEpsilon = 1e-5f;
        Real parameterEpsilon = 1e-5f;
        Real poseEpsilon = 1e-5f;
        Real planeEpsilon = 1e-4f;
        Real containmentEpsilon = 1e-4f;

        /** Negative means do not compare measured IPD against a fixed value. */
        Real expectedIpd = -1.0f;
        Real ipdEpsilon = 1e-5f;

        bool requireSymmetricProjection = true;
        bool requireParallelEyePoses = true;
        bool requireSharedCullVolume = true;
        bool requireShadowState = true;
        bool requireEqualShadowResolution = true;
        bool requireEqualShadowFormat = true;
        bool requireSynchronizedShadowMatrix = true;
        bool requireMatchingShadowFrame = true;
        bool requireShadowRenderedThisFrame = true;
        bool allowMonocularFallback = true;
    };

    /** Result of validating one complete stereo frame. */
    struct _OgreExport StereoConsistencyReport
    {
        static constexpr size_t MAX_ISSUES = 24;

        bool consistent = false;
        StereoMode mode = StereoMode::Stereo;
        uint64 frameId = 0;
        uint64 validationTimeNanoseconds = 0;
        size_t checkedEyes = 0;
        size_t errorCount = 0;
        size_t warningCount = 0;
        Real measuredIpd = 0;
        Real maxProjectionMirrorDelta = 0;
        Real maxEyeOrientationDelta = 0;
        Real maxShadowMatrixDelta = 0;
        uint32 shadowWidthDelta = 0;
        uint32 shadowHeightDelta = 0;
        StereoIssue issues[MAX_ISSUES];
        size_t issueCount = 0;

        bool hasErrors() const { return errorCount != 0; }
        bool hasIssue(StereoIssueCode code) const;
        const StereoIssue* findIssue(StereoIssueCode code) const;

        String describe() const;
    };

    /**
     * Stateless per-frame validator.
     *
     * The hot path uses fixed-size records and scalar matrix/plane checks; it
     * does not allocate when the frame is consistent.
     */
    class _OgreExport StereoConsistencyValidator
    {
    public:
        StereoConsistencyValidator();
        explicit StereoConsistencyValidator(const StereoConsistencyConfig& config);

        const StereoConsistencyConfig& getConfig() const { return mConfig; }
        void setConfig(const StereoConsistencyConfig& config) { mConfig = config; }

        StereoConsistencyReport validate(const StereoEyeBindingTable& table) const;
        bool validateFrame(const StereoEyeBindingTable& table,
                           StereoConsistencyReport& report) const;

        static uint64 nowNanoseconds();
        static Matrix4 mirrorHorizontalMatrix(const Matrix4& projection,
                                               ProjectionType projectionType);
        static Real maximumMatrixDelta(const Matrix4& first, const Matrix4& second);

    private:
        StereoConsistencyConfig mConfig;
    };

    /** Adapter helpers for Ogre Frustum/Camera/Texture objects. */
    namespace StereoRig
    {
        /** Parameters used to build a symmetric parallel-axis off-axis rig. */
        struct RigConfig
        {
            Real interpupillaryDistance = 0.064f;
            Real convergenceDistance = 1.0f;
            Radian fovY = Radian(Math::PI / 4.0f);
            Real aspectRatio = 1.3333333333f;
            Real nearClip = 0.1f;
            Real farClip = 100.0f;
            Real verticalOffset = 0.0f;
            ProjectionType projectionType = PT_PERSPECTIVE;
        };

        /**
         * Configure one eye frustum. The left offset is +IPD/2 and the right
         * offset is -IPD/2 in Ogre's focal-plane convention.
         */
        _OgreExport void configureEyeProjection(Frustum& eyeFrustum, StereoEye eye,
                                                 const RigConfig& rig);

        _OgreExport StereoProjectionSnapshot makeProjectionSnapshot(const Frustum& frustum);
        _OgreExport StereoCullFrustumSnapshot makeCullSnapshot(const Frustum& frustum);
        _OgreExport StereoShadowMapSnapshot makeShadowSnapshot(
            const Texture& shadowTexture, const Matrix4& shadowViewProjection,
            uint64 frameId, bool renderedForFrame = true);
        _OgreExport StereoShadowMapSnapshot makeShadowSnapshot(
            const Texture& shadowTexture, const Frustum& shadowCamera, uint64 frameId,
            bool renderedForFrame = true);

        /**
         * Build a conservative centered cull body that contains both configured
         * eye frusta for parallel eyes.
         */
        _OgreExport StereoCullFrustumSnapshot makeSharedCullSnapshot(
            const RigConfig& rig, const Quaternion& orientation,
            const Vector3& centerPosition);
    }

    _OgreExport const char* stereoIssueCodeToString(StereoIssueCode code);
}

#include "OgreHeaderSuffix.h"

#endif
