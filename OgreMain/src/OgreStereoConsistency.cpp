#include "OgreStereoConsistency.h"

#include "OgreFrustum.h"
#include "OgreTexture.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>

namespace Ogre
{
    namespace
    {
        bool isFiniteReal(Real value)
        {
            return std::isfinite(value);
        }

        bool scalarNearlyEqual(Real expected, Real actual, Real epsilon)
        {
            const Real scale = std::max<Real>(Real(1),
                                              std::max(std::fabs(expected), std::fabs(actual)));
            return std::fabs(expected - actual) <= epsilon * scale;
        }

        bool matrixFinite(const Matrix4& matrix)
        {
            for (int row = 0; row < 4; ++row)
            {
                for (int column = 0; column < 4; ++column)
                {
                    if (!isFiniteReal(matrix[row][column]))
                        return false;
                }
            }
            return true;
        }

        Real matrixDelta(const Matrix4& first, const Matrix4& second)
        {
            Real delta = 0;
            for (int row = 0; row < 4; ++row)
            {
                for (int column = 0; column < 4; ++column)
                    delta = std::max(delta, std::fabs(first[row][column] - second[row][column]));
            }
            return delta;
        }

        bool matrixNearlyEqual(const Matrix4& first, const Matrix4& second, Real epsilon)
        {
            Real scale = 1;
            for (int row = 0; row < 4; ++row)
            {
                for (int column = 0; column < 4; ++column)
                {
                    scale = std::max(scale, std::fabs(first[row][column]));
                    scale = std::max(scale, std::fabs(second[row][column]));
                }
            }
            return matrixDelta(first, second) <= epsilon * scale;
        }

        void addIssue(StereoConsistencyReport& report, StereoIssueCode code, StereoEye eye,
                      StereoIssueSeverity severity, Real expected = 0, Real actual = 0,
                      const char* detail = "")
        {
            if (report.issueCount >= StereoConsistencyReport::MAX_ISSUES)
                return;

            StereoIssue issue;
            issue.code = code;
            issue.eye = eye;
            issue.severity = severity;
            issue.expected = expected;
            issue.actual = actual;
            issue.detail = detail;
            report.issues[report.issueCount++] = issue;

            if (severity == StereoIssueSeverity::Error)
                ++report.errorCount;
            else
                ++report.warningCount;
        }

        void checkSharedContainment(StereoConsistencyReport& report,
                                    const StereoCullFrustumSnapshot& shared,
                                    const StereoCullFrustumSnapshot& eyeVolume,
                                    const StereoConsistencyConfig& config, StereoEye eye)
        {
            Real coordinateScale = 1;
            for (const Vector3& corner : eyeVolume.corners)
            {
                coordinateScale = std::max(coordinateScale, std::fabs(corner.x));
                coordinateScale = std::max(coordinateScale, std::fabs(corner.y));
                coordinateScale = std::max(coordinateScale, std::fabs(corner.z));
            }
            const Real tolerance = config.containmentEpsilon * coordinateScale;

            for (size_t cornerIndex = 0; cornerIndex < 8; ++cornerIndex)
            {
                for (size_t planeIndex = 0; planeIndex < 6; ++planeIndex)
                {
                    const Real distance =
                        shared.planes[planeIndex].getDistance(eyeVolume.corners[cornerIndex]);
                    if (distance < -tolerance)
                    {
                        addIssue(report, StereoIssueCode::SharedCullDoesNotContainEye, eye,
                                 StereoIssueSeverity::Error, 0, distance,
                                 "eye frustum corner is outside the shared cull volume");
                        return;
                    }
                }
            }
        }

        bool validateProjectionState(const StereoProjectionSnapshot& projection,
                                     StereoConsistencyReport& report, StereoEye eye,
                                     const StereoConsistencyConfig& config)
        {
            bool valid = true;
            if (!projection.valid || !matrixFinite(projection.projectionMatrix))
            {
                addIssue(report, StereoIssueCode::InvalidProjection, eye,
                         StereoIssueSeverity::Error, 0, 0, "projection snapshot is invalid");
                valid = false;
            }

            if (!(projection.nearClip > 0) || projection.farClip < 0 ||
                !(projection.aspect > 0) || !(projection.fovYRadians > 0) ||
                !(projection.focalLength > 0) ||
                !isFiniteReal(projection.nearClip) || !isFiniteReal(projection.farClip) ||
                !isFiniteReal(projection.aspect) || !isFiniteReal(projection.fovYRadians) ||
                !isFiniteReal(projection.focalLength))
            {
                addIssue(report, StereoIssueCode::InvalidProjection, eye,
                         StereoIssueSeverity::Error, 0, 0,
                         "projection parameters are outside the valid range");
                valid = false;
            }

            (void)config;
            return valid;
        }

        bool validateCullState(const StereoCullFrustumSnapshot& cullFrustum,
                               StereoConsistencyReport& report, StereoEye eye)
        {
            if (cullFrustum.valid)
                return true;

            addIssue(report, StereoIssueCode::InvalidCullVolume, eye,
                     StereoIssueSeverity::Error, 0, 0, "cull frustum snapshot is invalid");
            return false;
        }

        bool validateShadowState(const StereoShadowMapSnapshot& shadowMap,
                                 StereoConsistencyReport& report, StereoEye eye)
        {
            if (!shadowMap.valid || shadowMap.width == 0 || shadowMap.height == 0 ||
                shadowMap.format == PF_UNKNOWN || !matrixFinite(shadowMap.shadowViewProjection))
            {
                addIssue(report, StereoIssueCode::ShadowMapMissing, eye,
                         StereoIssueSeverity::Error, 0, 0, "shadow map snapshot is incomplete");
                return false;
            }
            return true;
        }
    } // namespace

    StereoEyeBindingTable::StereoEyeBindingTable()
    {
        clear();
    }

    void StereoEyeBindingTable::clear(uint64_t newFrameId)
    {
        this->frameId = newFrameId;
        for (size_t index = 0; index < MAX_EYES; ++index)
        {
            mBindings[index] = StereoEyeBinding();
            mBindings[index].eye = static_cast<StereoEye>(index);
        }
        mSharedCullFrustum = StereoCullFrustumSnapshot();
    }

    StereoEyeBinding& StereoEyeBindingTable::binding(StereoEye eye)
    {
        return mBindings[static_cast<size_t>(eye)];
    }

    const StereoEyeBinding& StereoEyeBindingTable::binding(StereoEye eye) const
    {
        return mBindings[static_cast<size_t>(eye)];
    }

    StereoEyeBinding& StereoEyeBindingTable::leftEye()
    {
        return mBindings[static_cast<size_t>(StereoEye::Left)];
    }

    StereoEyeBinding& StereoEyeBindingTable::rightEye()
    {
        return mBindings[static_cast<size_t>(StereoEye::Right)];
    }

    const StereoEyeBinding& StereoEyeBindingTable::leftEye() const
    {
        return mBindings[static_cast<size_t>(StereoEye::Left)];
    }

    const StereoEyeBinding& StereoEyeBindingTable::rightEye() const
    {
        return mBindings[static_cast<size_t>(StereoEye::Right)];
    }

    void StereoEyeBindingTable::setSharedCullFrustum(const StereoCullFrustumSnapshot& cullFrustum)
    {
        mSharedCullFrustum = cullFrustum;
    }

    const StereoCullFrustumSnapshot& StereoEyeBindingTable::getSharedCullFrustum() const
    {
        return mSharedCullFrustum;
    }

    size_t StereoEyeBindingTable::activeEyeCount() const
    {
        size_t count = 0;
        for (const StereoEyeBinding& binding : mBindings)
        {
            if (binding.active)
                ++count;
        }
        return count;
    }

    StereoMode StereoEyeBindingTable::inferMode() const
    {
        return activeEyeCount() == MAX_EYES ? StereoMode::Stereo
                                             : StereoMode::MonocularFallback;
    }

    bool StereoConsistencyReport::hasIssue(StereoIssueCode code) const
    {
        return findIssue(code) != nullptr;
    }

    const StereoIssue* StereoConsistencyReport::findIssue(StereoIssueCode code) const
    {
        for (size_t index = 0; index < issueCount; ++index)
        {
            if (issues[index].code == code)
                return &issues[index];
        }
        return nullptr;
    }

    String StereoConsistencyReport::describe() const
    {
        std::ostringstream stream;
        stream << "Stereo consistency: " << (consistent ? "OK" : "FAILED")
               << ", mode=" << (mode == StereoMode::Stereo ? "stereo" : "monocular-fallback")
               << ", frame=" << frameId << ", eyes=" << checkedEyes
               << ", validation=" << validationTimeNanoseconds << "ns"
               << ", errors=" << errorCount << ", warnings=" << warningCount;

        for (size_t index = 0; index < issueCount; ++index)
        {
            const StereoIssue& issue = issues[index];
            stream << "\n  - [" << stereoIssueCodeToString(issue.code) << "] eye="
                   << static_cast<int>(issue.eye) << " expected=" << issue.expected
                   << " actual=" << issue.actual;
            if (issue.detail && issue.detail[0] != '\0')
                stream << " (" << issue.detail << ')';
        }
        return stream.str();
    }

    StereoConsistencyValidator::StereoConsistencyValidator() = default;

    StereoConsistencyValidator::StereoConsistencyValidator(const StereoConsistencyConfig& config)
        : mConfig(config)
    {
    }

    uint64 StereoConsistencyValidator::nowNanoseconds()
    {
        return static_cast<uint64>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

    Matrix4 StereoConsistencyValidator::mirrorHorizontalMatrix(const Matrix4& projection,
                                                                ProjectionType projectionType)
    {
        (void)projectionType;

        // S * P * S with S = diag(-1, 1, 1, 1) mirrors the horizontal lens shift.
        Matrix4 mirrored = projection;
        for (int column = 0; column < 4; ++column)
            mirrored[0][column] = -mirrored[0][column];
        for (int row = 0; row < 4; ++row)
            mirrored[row][0] = -mirrored[row][0];
        return mirrored;
    }

    Real StereoConsistencyValidator::maximumMatrixDelta(const Matrix4& first,
                                                         const Matrix4& second)
    {
        return matrixDelta(first, second);
    }

    bool StereoConsistencyValidator::validateFrame(const StereoEyeBindingTable& table,
                                                     StereoConsistencyReport& report) const
    {
        report = validate(table);
        return report.consistent;
    }

    StereoConsistencyReport StereoConsistencyValidator::validate(
        const StereoEyeBindingTable& table) const
    {
        const uint64_t startNanoseconds = nowNanoseconds();
        StereoConsistencyReport report;
        report.frameId = table.frameId;
        report.mode = table.inferMode();

        const size_t activeCount = table.activeEyeCount();
        if (activeCount == 0)
        {
            addIssue(report, StereoIssueCode::NoActiveEye, StereoEye::Left,
                     StereoIssueSeverity::Error, 1, 0, "at least one eye binding is required");
            report.validationTimeNanoseconds = nowNanoseconds() - startNanoseconds;
            report.consistent = false;
            return report;
        }

        const StereoEyeBinding& left = table.leftEye();
        const StereoEyeBinding& right = table.rightEye();
        const StereoCullFrustumSnapshot& sharedCull = table.getSharedCullFrustum();

        if (table.frameId != 0)
        {
            for (const StereoEyeBinding* binding : { &left, &right })
            {
                if (binding->active && binding->frameId != 0 &&
                    binding->frameId != table.frameId)
                {
                    addIssue(report, StereoIssueCode::FrameIdMismatch, binding->eye,
                             StereoIssueSeverity::Error, static_cast<Real>(table.frameId),
                             static_cast<Real>(binding->frameId),
                             "eye binding belongs to a different frame");
                }
            }
        }

        auto validateCommonEye = [&](const StereoEyeBinding& binding) {
            const bool projectionOk =
                validateProjectionState(binding.projection, report, binding.eye, mConfig);
            const bool cullOk = validateCullState(binding.cullFrustum, report, binding.eye);
            bool shadowOk = true;
            if (mConfig.requireShadowState)
                shadowOk = validateShadowState(binding.shadowMap, report, binding.eye);

            if (mConfig.requireShadowRenderedThisFrame && binding.shadowMap.valid &&
                !binding.shadowMap.renderedForFrame)
            {
                addIssue(report, StereoIssueCode::ShadowMapNotUpdated, binding.eye,
                         StereoIssueSeverity::Error, 1, 0,
                         "shadow map was not rendered for this frame");
                shadowOk = false;
            }

            if (binding.frameId != 0 && binding.shadowMap.frameId != 0 &&
                binding.shadowMap.frameId != binding.frameId)
            {
                addIssue(report, StereoIssueCode::ShadowFrameDesynchronised, binding.eye,
                         StereoIssueSeverity::Error, static_cast<Real>(binding.frameId),
                         static_cast<Real>(binding.shadowMap.frameId),
                         "shadow map frame does not match eye frame");
                shadowOk = false;
            }

            return projectionOk && cullOk && shadowOk;
        };

        if (activeCount == 1)
        {
            const StereoEyeBinding& active = left.active ? left : right;
            report.checkedEyes = 1;
            validateCommonEye(active);

            addIssue(report, StereoIssueCode::MonocularFallback, active.eye,
                     StereoIssueSeverity::Warning, 2, 1,
                     "stereo pair is unavailable; validating the single active eye");

            if (!mConfig.allowMonocularFallback)
            {
                addIssue(report, StereoIssueCode::MonocularFallbackNotAllowed, active.eye,
                         StereoIssueSeverity::Error, 2, 1,
                         "configuration requires two active eyes");
            }

            if (sharedCull.valid && active.cullFrustum.valid)
                checkSharedContainment(report, sharedCull, active.cullFrustum, mConfig, active.eye);

            report.validationTimeNanoseconds = nowNanoseconds() - startNanoseconds;
            report.consistent = report.errorCount == 0;
            return report;
        }

        report.checkedEyes = 2;
        if (left.eye != StereoEye::Left)
        {
            addIssue(report, StereoIssueCode::InvalidEyeId, StereoEye::Left,
                     StereoIssueSeverity::Error, static_cast<Real>(StereoEye::Left),
                     static_cast<Real>(left.eye), "left table row has the wrong eye id");
        }
        if (right.eye != StereoEye::Right)
        {
            addIssue(report, StereoIssueCode::InvalidEyeId, StereoEye::Right,
                     StereoIssueSeverity::Error, static_cast<Real>(StereoEye::Right),
                     static_cast<Real>(right.eye), "right table row has the wrong eye id");
        }

        validateCommonEye(left);
        validateCommonEye(right);

        const Real ipd = left.eyePosition.distance(right.eyePosition);
        report.measuredIpd = ipd;
        if (mConfig.expectedIpd >= 0 &&
            !scalarNearlyEqual(mConfig.expectedIpd, ipd, mConfig.ipdEpsilon))
        {
            addIssue(report, StereoIssueCode::IpdMismatch, StereoEye::Left,
                     StereoIssueSeverity::Error, mConfig.expectedIpd, ipd,
                     "measured interpupillary distance differs from configuration");
        }

        const Real orientationDot = std::fabs(left.eyeOrientation.Dot(right.eyeOrientation));
        report.maxEyeOrientationDelta = std::max(Real(0), Real(1) - orientationDot);
        if (mConfig.requireParallelEyePoses &&
            report.maxEyeOrientationDelta > mConfig.poseEpsilon)
        {
            addIssue(report, StereoIssueCode::EyeOrientationMismatch, StereoEye::Left,
                     StereoIssueSeverity::Error, 0, report.maxEyeOrientationDelta,
                     "eye orientations are not parallel");
        }

        if (ipd > mConfig.poseEpsilon)
        {
            const Vector3 baseline = right.eyePosition - left.eyePosition;
            const Vector3 leftRightAxis = left.eyeOrientation.xAxis();
            const Real alignment = baseline.normalisedCopy().dotProduct(leftRightAxis);
            if (alignment < Real(1) - mConfig.poseEpsilon)
            {
                addIssue(report, StereoIssueCode::IpdMismatch, StereoEye::Left,
                         StereoIssueSeverity::Error, 1, alignment,
                         "right eye is not displaced along the left eye right axis");
            }
        }

        if (mConfig.requireSymmetricProjection && left.projection.valid && right.projection.valid)
        {
            const Matrix4 mirroredRight = mirrorHorizontalMatrix(
                left.projection.projectionMatrix, left.projection.projectionType);
            report.maxProjectionMirrorDelta =
                matrixDelta(right.projection.projectionMatrix, mirroredRight);

            if (!matrixNearlyEqual(right.projection.projectionMatrix, mirroredRight,
                                   mConfig.matrixEpsilon))
            {
                addIssue(report, StereoIssueCode::ProjectionMirrorMismatch, StereoEye::Right,
                         StereoIssueSeverity::Error, 0, report.maxProjectionMirrorDelta,
                         "right projection is not the horizontal mirror of the left");
            }

            const StereoProjectionSnapshot& lp = left.projection;
            const StereoProjectionSnapshot& rp = right.projection;
            if (lp.projectionType != rp.projectionType ||
                !scalarNearlyEqual(lp.nearClip, rp.nearClip, mConfig.parameterEpsilon) ||
                !scalarNearlyEqual(lp.farClip, rp.farClip, mConfig.parameterEpsilon) ||
                !scalarNearlyEqual(lp.aspect, rp.aspect, mConfig.parameterEpsilon) ||
                !scalarNearlyEqual(lp.fovYRadians, rp.fovYRadians, mConfig.parameterEpsilon) ||
                !scalarNearlyEqual(lp.focalLength, rp.focalLength, mConfig.parameterEpsilon))
            {
                addIssue(report, StereoIssueCode::ProjectionParameterMismatch,
                         StereoEye::Right, StereoIssueSeverity::Error, 0, 0,
                         "shared projection parameters differ between eyes");
            }

            const Real horizontalOffsetSum = lp.frustumOffset.x + rp.frustumOffset.x;
            const Real verticalOffsetDelta = lp.frustumOffset.y - rp.frustumOffset.y;
            if (!scalarNearlyEqual(0, horizontalOffsetSum, mConfig.parameterEpsilon) ||
                !scalarNearlyEqual(0, verticalOffsetDelta, mConfig.parameterEpsilon))
            {
                addIssue(report, StereoIssueCode::ProjectionParameterMismatch,
                         StereoEye::Right, StereoIssueSeverity::Error, 0, horizontalOffsetSum,
                         "horizontal offsets must be opposite and vertical offsets equal");
            }
        }

        if (mConfig.requireSharedCullVolume)
        {
            if (!sharedCull.valid)
            {
                addIssue(report, StereoIssueCode::CullVolumeNotShared, StereoEye::Left,
                         StereoIssueSeverity::Error, 1, 0,
                         "table has no shared cull frustum");
            }
            else
            {
                for (const StereoEyeBinding* binding : { &left, &right })
                {
                    if (!binding->cullFrustum.valid)
                        continue; // reported by validateCommonEye

                    const bool sameSource = sharedCull.source != nullptr &&
                                           binding->cullFrustum.source != nullptr &&
                                           sharedCull.source == binding->cullFrustum.source;
                    if (!sameSource)
                        checkSharedContainment(report, sharedCull, binding->cullFrustum,
                                               mConfig, binding->eye);
                }
            }
        }

        const StereoShadowMapSnapshot& leftShadow = left.shadowMap;
        const StereoShadowMapSnapshot& rightShadow = right.shadowMap;
        if (leftShadow.valid && rightShadow.valid)
        {
            if (mConfig.requireEqualShadowResolution &&
                (leftShadow.width != rightShadow.width ||
                 leftShadow.height != rightShadow.height))
            {
                report.shadowWidthDelta =
                    leftShadow.width > rightShadow.width
                        ? leftShadow.width - rightShadow.width
                        : rightShadow.width - leftShadow.width;
                report.shadowHeightDelta =
                    leftShadow.height > rightShadow.height
                        ? leftShadow.height - rightShadow.height
                        : rightShadow.height - leftShadow.height;
                addIssue(report, StereoIssueCode::ShadowResolutionMismatch, StereoEye::Right,
                         StereoIssueSeverity::Error,
                         static_cast<Real>(leftShadow.width * 100000 + leftShadow.height),
                         static_cast<Real>(rightShadow.width * 100000 + rightShadow.height),
                         "eye shadow maps have different resolutions");
            }

            if (mConfig.requireEqualShadowFormat && leftShadow.format != rightShadow.format)
            {
                addIssue(report, StereoIssueCode::ShadowFormatMismatch, StereoEye::Right,
                         StereoIssueSeverity::Error,
                         static_cast<Real>(leftShadow.format),
                         static_cast<Real>(rightShadow.format),
                         "eye shadow maps use different pixel formats");
            }

            if (mConfig.requireSynchronizedShadowMatrix)
            {
                report.maxShadowMatrixDelta =
                    matrixDelta(leftShadow.shadowViewProjection,
                                rightShadow.shadowViewProjection);
                if (!matrixNearlyEqual(leftShadow.shadowViewProjection,
                                      rightShadow.shadowViewProjection, mConfig.matrixEpsilon))
                {
                    addIssue(report, StereoIssueCode::ShadowCameraMatrixMismatch,
                             StereoEye::Right, StereoIssueSeverity::Error, 0,
                             report.maxShadowMatrixDelta,
                             "shadow camera view-projection matrices are not synchronized");
                }
            }

            if (mConfig.requireMatchingShadowFrame &&
                leftShadow.frameId != 0 && rightShadow.frameId != 0 &&
                leftShadow.frameId != rightShadow.frameId)
            {
                addIssue(report, StereoIssueCode::ShadowFrameDesynchronised, StereoEye::Right,
                         StereoIssueSeverity::Error,
                         static_cast<Real>(leftShadow.frameId),
                         static_cast<Real>(rightShadow.frameId),
                         "eye shadow maps were generated for different frames");
            }
        }

        report.validationTimeNanoseconds = nowNanoseconds() - startNanoseconds;
        report.consistent = report.errorCount == 0;
        return report;
    }

    namespace StereoRig
    {
        void configureEyeProjection(Frustum& eyeFrustum, StereoEye eye, const RigConfig& rig)
        {
            OgreAssert(rig.nearClip > 0, "Stereo rig near clip must be positive");
            OgreAssert(rig.farClip >= 0, "Stereo rig far clip must be non-negative");
            OgreAssert(rig.convergenceDistance > 0,
                       "Stereo rig convergence distance must be positive");
            OgreAssert(rig.interpupillaryDistance >= 0,
                       "Stereo rig IPD must be non-negative");

            eyeFrustum.setProjectionType(rig.projectionType);
            eyeFrustum.setFOVy(rig.fovY);
            eyeFrustum.setAspectRatio(rig.aspectRatio);
            eyeFrustum.setNearClipDistance(rig.nearClip);
            eyeFrustum.setFarClipDistance(rig.farClip);
            eyeFrustum.setFocalLength(rig.convergenceDistance);

            const Real horizontalOffset = eye == StereoEye::Left
                                              ? rig.interpupillaryDistance * Real(0.5)
                                              : -rig.interpupillaryDistance * Real(0.5);
            eyeFrustum.setFrustumOffset(horizontalOffset, rig.verticalOffset);
        }

        StereoProjectionSnapshot makeProjectionSnapshot(const Frustum& frustum)
        {
            StereoProjectionSnapshot snapshot;
            snapshot.projectionMatrix = frustum.getProjectionMatrix();
            snapshot.projectionType = frustum.getProjectionType();
            snapshot.nearClip = frustum.getNearClipDistance();
            snapshot.farClip = frustum.getFarClipDistance();
            snapshot.aspect = frustum.getAspectRatio();
            snapshot.fovYRadians = frustum.getFOVy().valueRadians();
            snapshot.focalLength = frustum.getFocalLength();
            snapshot.frustumOffset = frustum.getFrustumOffset();
            snapshot.valid = true;
            return snapshot;
        }

        StereoCullFrustumSnapshot makeCullSnapshot(const Frustum& frustum)
        {
            StereoCullFrustumSnapshot snapshot;
            snapshot.source = &frustum;
            for (unsigned short planeIndex = 0; planeIndex < 6; ++planeIndex)
                snapshot.planes[planeIndex] = frustum.getFrustumPlane(planeIndex);

            const Frustum::Corners& corners = frustum.getWorldSpaceCorners();
            for (size_t cornerIndex = 0; cornerIndex < 8; ++cornerIndex)
                snapshot.corners[cornerIndex] = corners[cornerIndex];

            snapshot.valid = true;
            return snapshot;
        }

        StereoShadowMapSnapshot makeShadowSnapshot(const Texture& shadowTexture,
                                                    const Matrix4& shadowViewProjection,
                                                    uint64 frameId, bool renderedForFrame)
        {
            StereoShadowMapSnapshot snapshot;
            snapshot.texture = &shadowTexture;
            snapshot.name = shadowTexture.getName();
            snapshot.width = shadowTexture.getWidth();
            snapshot.height = shadowTexture.getHeight();
            snapshot.format = shadowTexture.getFormat();
            snapshot.frameId = frameId;
            snapshot.shadowViewProjection = shadowViewProjection;
            snapshot.valid = true;
            snapshot.renderedForFrame = renderedForFrame;
            return snapshot;
        }

        StereoShadowMapSnapshot makeShadowSnapshot(const Texture& shadowTexture,
                                                   const Frustum& shadowCamera,
                                                   uint64 frameId, bool renderedForFrame)
        {
            const Matrix4 shadowViewProjection =
                shadowCamera.getProjectionMatrix() * shadowCamera.getViewMatrix();
            return makeShadowSnapshot(shadowTexture, shadowViewProjection, frameId,
                                      renderedForFrame);
        }

        StereoCullFrustumSnapshot makeSharedCullSnapshot(const RigConfig& rig,
                                                          const Quaternion& orientation,
                                                          const Vector3& centerPosition)
        {
            const Real tanHalfFovY = Math::Tan(rig.fovY * Real(0.5));
            const Real tanHalfFovX = tanHalfFovY * rig.aspectRatio;
            const Real configuredEyeOffset =
                std::fabs(rig.interpupillaryDistance) * Real(0.5);
            const Real horizontalNearShift =
                configuredEyeOffset * rig.nearClip / rig.convergenceDistance;
            const Real verticalNearShift =
                std::fabs(rig.verticalOffset) * rig.nearClip / rig.convergenceDistance;

            const Real halfWidth =
                tanHalfFovX * rig.nearClip + horizontalNearShift + configuredEyeOffset;
            const Real halfHeight = tanHalfFovY * rig.nearClip + verticalNearShift;

            Frustum sharedFrustum("StereoSharedCullFrustum");
            sharedFrustum.setProjectionType(rig.projectionType);
            sharedFrustum.setFOVy(rig.fovY);
            sharedFrustum.setAspectRatio(rig.aspectRatio);
            sharedFrustum.setNearClipDistance(rig.nearClip);
            sharedFrustum.setFarClipDistance(rig.farClip);
            sharedFrustum.setFrustumExtents(-halfWidth, halfWidth, halfHeight, -halfHeight);
            sharedFrustum.setCustomViewMatrix(
                true, Math::makeViewMatrix(centerPosition, orientation));

            StereoCullFrustumSnapshot snapshot = makeCullSnapshot(sharedFrustum);
            snapshot.source = nullptr;
            snapshot.revision = 0;
            return snapshot;
        }
    } // namespace StereoRig

    const char* stereoIssueCodeToString(StereoIssueCode code)
    {
        switch (code)
        {
        case StereoIssueCode::None: return "None";
        case StereoIssueCode::NoActiveEye: return "NoActiveEye";
        case StereoIssueCode::InvalidEyeId: return "InvalidEyeId";
        case StereoIssueCode::InvalidProjection: return "InvalidProjection";
        case StereoIssueCode::ProjectionMirrorMismatch: return "ProjectionMirrorMismatch";
        case StereoIssueCode::ProjectionParameterMismatch:
            return "ProjectionParameterMismatch";
        case StereoIssueCode::EyeOrientationMismatch: return "EyeOrientationMismatch";
        case StereoIssueCode::IpdMismatch: return "IpdMismatch";
        case StereoIssueCode::InvalidCullVolume: return "InvalidCullVolume";
        case StereoIssueCode::CullVolumeNotShared: return "CullVolumeNotShared";
        case StereoIssueCode::SharedCullDoesNotContainEye:
            return "SharedCullDoesNotContainEye";
        case StereoIssueCode::ShadowMapMissing: return "ShadowMapMissing";
        case StereoIssueCode::ShadowResolutionMismatch:
            return "ShadowResolutionMismatch";
        case StereoIssueCode::ShadowFormatMismatch: return "ShadowFormatMismatch";
        case StereoIssueCode::ShadowCameraMatrixMismatch:
            return "ShadowCameraMatrixMismatch";
        case StereoIssueCode::ShadowFrameDesynchronised: return "ShadowFrameDesynchronised";
        case StereoIssueCode::ShadowMapNotUpdated: return "ShadowMapNotUpdated";
        case StereoIssueCode::FrameIdMismatch: return "FrameIdMismatch";
        case StereoIssueCode::MonocularFallback: return "MonocularFallback";
        case StereoIssueCode::MonocularFallbackNotAllowed:
            return "MonocularFallbackNotAllowed";
        default: return "UnknownStereoIssue";
        }
    }
} // namespace Ogre
