#include <gtest/gtest.h>

#include "OgreCamera.h"
#include "OgreRoot.h"
#include "OgreTexture.h"
#include "OgreStereoConsistency.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>

using namespace Ogre;

namespace
{
    class TestShadowTexture : public Texture
    {
    public:
        TestShadowTexture(const String& name, ResourceHandle handle)
            : Texture(nullptr, name, handle, RGN_INTERNAL)
        {
        }

        void createInternalResourcesImpl() override {}
        void freeInternalResourcesImpl() override {}
    };

    StereoRig::RigConfig makeRigConfig(Real ipd = 0.064f, Real convergenceDistance = 2.0f)
    {
        StereoRig::RigConfig rig;
        rig.interpupillaryDistance = ipd;
        rig.convergenceDistance = convergenceDistance;
        rig.fovY = Radian(Degree(45.0f));
        rig.aspectRatio = 16.0f / 9.0f;
        rig.nearClip = 0.1f;
        rig.farClip = 100.0f;
        return rig;
    }

    StereoShadowMapSnapshot makeShadowSnapshot(uint32 width, uint32 height, uint64 frameId,
                                               const Matrix4& shadowViewProjection,
                                               const Texture* textureId, const String& name)
    {
        StereoShadowMapSnapshot shadow;
        shadow.texture = textureId;
        shadow.name = name;
        shadow.width = width;
        shadow.height = height;
        shadow.format = PF_R8G8B8A8;
        shadow.frameId = frameId;
        shadow.shadowViewProjection = shadowViewProjection;
        shadow.valid = true;
        shadow.renderedForFrame = true;
        return shadow;
    }

    struct CanonicalStereoFrame
    {
        std::unique_ptr<Root> root;
        std::unique_ptr<Frustum> leftFrustum;
        std::unique_ptr<Frustum> rightFrustum;
        StereoEyeBindingTable table;
        Matrix4 shadowViewProjection;
    };

    CanonicalStereoFrame makeCanonicalFrame(
        const StereoRig::RigConfig& rig = makeRigConfig(), uint32 leftShadowSize = 1024,
        uint32 rightShadowSize = 1024, bool sharedShadowTexture = true)
    {
        CanonicalStereoFrame frame;
        frame.root.reset(new Root(""));
        frame.leftFrustum.reset(new Frustum("StereoLeftFrustum"));
        frame.rightFrustum.reset(new Frustum("StereoRightFrustum"));
        frame.shadowViewProjection =
            Math::makePerspectiveMatrix(-2.0f, 2.0f, -2.0f, 2.0f, 0.5f, 50.0f);

        StereoRig::configureEyeProjection(*frame.leftFrustum, StereoEye::Left, rig);
        StereoRig::configureEyeProjection(*frame.rightFrustum, StereoEye::Right, rig);

        const Vector3 leftPosition(-rig.interpupillaryDistance * Real(0.5f), 0, 0);
        const Vector3 rightPosition(rig.interpupillaryDistance * Real(0.5f), 0, 0);
        frame.leftFrustum->setCustomViewMatrix(
            true, Math::makeViewMatrix(leftPosition, Quaternion::IDENTITY));
        frame.rightFrustum->setCustomViewMatrix(
            true, Math::makeViewMatrix(rightPosition, Quaternion::IDENTITY));

        constexpr uint64 frameId = 77;
        frame.table.clear(frameId);

        StereoEyeBinding& left = frame.table.leftEye();
        left.active = true;
        left.frameId = frameId;
        left.eyePosition = leftPosition;
        left.eyeOrientation = Quaternion::IDENTITY;
        left.projection = StereoRig::makeProjectionSnapshot(*frame.leftFrustum);
        left.cullFrustum = StereoRig::makeCullSnapshot(*frame.leftFrustum);
        left.cullFrustum.source = nullptr;
        const Texture* leftTexture = reinterpret_cast<const Texture*>(0x1000);
        left.shadowMap = makeShadowSnapshot(leftShadowSize, leftShadowSize, frameId,
                                            frame.shadowViewProjection, leftTexture,
                                            "LeftShadowMap");

        StereoEyeBinding& right = frame.table.rightEye();
        right.active = true;
        right.frameId = frameId;
        right.eyePosition = rightPosition;
        right.eyeOrientation = Quaternion::IDENTITY;
        right.projection = StereoRig::makeProjectionSnapshot(*frame.rightFrustum);
        right.cullFrustum = StereoRig::makeCullSnapshot(*frame.rightFrustum);
        right.cullFrustum.source = nullptr;
        const Texture* rightTexture = sharedShadowTexture
                                          ? leftTexture
                                          : reinterpret_cast<const Texture*>(0x2000);
        right.shadowMap = makeShadowSnapshot(rightShadowSize, rightShadowSize, frameId,
                                              frame.shadowViewProjection, rightTexture,
                                              "RightShadowMap");

        frame.table.setSharedCullFrustum(
            StereoRig::makeSharedCullSnapshot(rig, Quaternion::IDENTITY, Vector3::ZERO));
        return frame;
    }

    StereoConsistencyReport validateCanonical(const StereoEyeBindingTable& table,
                                               const StereoConsistencyConfig& config = {})
    {
        StereoConsistencyValidator validator(config);
        return validator.validate(table);
    }
} // namespace

TEST(StereoConsistency, AsymmetricOffAxisFrustumPairIsMirrorConsistent)
{
    CanonicalStereoFrame frame = makeCanonicalFrame();
    const Matrix4& leftProjection = frame.table.leftEye().projection.projectionMatrix;
    const Matrix4& rightProjection = frame.table.rightEye().projection.projectionMatrix;

    EXPECT_NE(leftProjection[0][2], 0.0f);
    EXPECT_GT(std::fabs(leftProjection[0][2]), 1e-4f);
    EXPECT_NE(leftProjection[0][2], rightProjection[0][2]);
    EXPECT_NEAR(leftProjection[0][2], -rightProjection[0][2], 1e-6f);

    StereoConsistencyValidator validator;
    StereoConsistencyReport report;
    EXPECT_TRUE(validator.validateFrame(frame.table, report)) << report.describe();
    EXPECT_TRUE(report.consistent) << report.describe();
    EXPECT_EQ(report.mode, StereoMode::Stereo);
    EXPECT_EQ(report.checkedEyes, 2u);
    EXPECT_EQ(report.errorCount, 0u);
    EXPECT_LT(report.maxProjectionMirrorDelta, 1e-5f);
    EXPECT_LT(report.maxShadowMatrixDelta, 1e-6f);
}

TEST(StereoConsistency, IpdZeroProducesIdenticalSymmetricProjections)
{
    CanonicalStereoFrame frame = makeCanonicalFrame(makeRigConfig(0.0f, 2.0f));
    StereoConsistencyConfig config;
    config.expectedIpd = 0.0f;

    const StereoConsistencyReport report = validateCanonical(frame.table, config);
    EXPECT_TRUE(report.consistent) << report.describe();
    EXPECT_EQ(report.mode, StereoMode::Stereo);
    EXPECT_FLOAT_EQ(report.measuredIpd, 0.0f);
    EXPECT_TRUE(frame.table.leftEye().projection.projectionMatrix ==
                frame.table.rightEye().projection.projectionMatrix);
    EXPECT_NEAR(frame.table.leftEye().projection.projectionMatrix[0][2], 0.0f, 1e-7f);
}

TEST(StereoConsistency, MonocularFallbackIsAcceptedWithOneActiveEye)
{
    CanonicalStereoFrame frame = makeCanonicalFrame();
    frame.table.rightEye().active = false;

    const StereoConsistencyReport report = validateCanonical(frame.table);
    EXPECT_TRUE(report.consistent) << report.describe();
    EXPECT_EQ(report.mode, StereoMode::MonocularFallback);
    EXPECT_EQ(report.checkedEyes, 1u);
    EXPECT_EQ(report.errorCount, 0u);
    EXPECT_TRUE(report.hasIssue(StereoIssueCode::MonocularFallback));

    StereoConsistencyConfig strictConfig;
    strictConfig.allowMonocularFallback = false;
    const StereoConsistencyReport strictReport = validateCanonical(frame.table, strictConfig);
    EXPECT_FALSE(strictReport.consistent);
    EXPECT_TRUE(strictReport.hasIssue(StereoIssueCode::MonocularFallbackNotAllowed));
}

TEST(StereoConsistency, DifferentShadowMapResolutionsAreDetected)
{
    CanonicalStereoFrame frame = makeCanonicalFrame();

    TestShadowTexture leftShadowTexture("StereoShadowTextureLeft", 101);
    TestShadowTexture rightShadowTexture("StereoShadowTextureRight", 102);
    leftShadowTexture.setWidth(1024);
    leftShadowTexture.setHeight(1024);
    leftShadowTexture.setFormat(PF_R8G8B8A8);
    rightShadowTexture.setWidth(512);
    rightShadowTexture.setHeight(512);
    rightShadowTexture.setFormat(PF_R8G8B8A8);

    frame.table.leftEye().shadowMap = StereoRig::makeShadowSnapshot(
        leftShadowTexture, frame.shadowViewProjection, frame.table.frameId);
    frame.table.rightEye().shadowMap = StereoRig::makeShadowSnapshot(
        rightShadowTexture, frame.shadowViewProjection, frame.table.frameId);

    const StereoConsistencyReport report = validateCanonical(frame.table);
    EXPECT_FALSE(report.consistent);
    EXPECT_EQ(report.errorCount, 1u);
    ASSERT_NE(report.findIssue(StereoIssueCode::ShadowResolutionMismatch), nullptr);
    EXPECT_EQ(report.shadowWidthDelta, 512u);
    EXPECT_EQ(report.shadowHeightDelta, 512u);
    EXPECT_EQ(frame.table.leftEye().shadowMap.texture, &leftShadowTexture);
    EXPECT_EQ(frame.table.rightEye().shadowMap.texture, &rightShadowTexture);
}

TEST(StereoConsistency, ProjectionDriftIsDetected)
{
    CanonicalStereoFrame frame = makeCanonicalFrame();
    frame.table.rightEye().projection.projectionMatrix[0][2] += 0.15f;

    const StereoConsistencyReport report = validateCanonical(frame.table);
    EXPECT_FALSE(report.consistent);
    EXPECT_TRUE(report.hasIssue(StereoIssueCode::ProjectionMirrorMismatch));
    EXPECT_GT(report.maxProjectionMirrorDelta, 0.1f);
}

TEST(StereoConsistency, SharedCullVolumeBreachIsDetected)
{
    CanonicalStereoFrame frame = makeCanonicalFrame();
    Frustum tinyCull("TinySharedCull");
    tinyCull.setNearClipDistance(0.1f);
    tinyCull.setFarClipDistance(1.0f);
    tinyCull.setFrustumExtents(-0.01f, 0.01f, 0.01f, -0.01f);

    StereoCullFrustumSnapshot badShared = StereoRig::makeCullSnapshot(tinyCull);
    badShared.source = nullptr;
    frame.table.setSharedCullFrustum(badShared);

    const StereoConsistencyReport report = validateCanonical(frame.table);
    EXPECT_FALSE(report.consistent);
    EXPECT_TRUE(report.hasIssue(StereoIssueCode::SharedCullDoesNotContainEye));
}

TEST(StereoConsistency, ShadowMatrixAndFrameDesynchronisationAreDetected)
{
    {
        CanonicalStereoFrame matrixFrame = makeCanonicalFrame();
        matrixFrame.table.rightEye().shadowMap.shadowViewProjection[0][3] += 0.25f;
        const StereoConsistencyReport matrixReport = validateCanonical(matrixFrame.table);
        EXPECT_FALSE(matrixReport.consistent);
        EXPECT_TRUE(matrixReport.hasIssue(StereoIssueCode::ShadowCameraMatrixMismatch));
    }

    {
        CanonicalStereoFrame frameFrame = makeCanonicalFrame();
        frameFrame.table.rightEye().shadowMap.frameId = 999;
        const StereoConsistencyReport frameReport = validateCanonical(frameFrame.table);
        EXPECT_FALSE(frameReport.consistent);
        EXPECT_TRUE(frameReport.hasIssue(StereoIssueCode::ShadowFrameDesynchronised));
    }

    {
        CanonicalStereoFrame formatFrame = makeCanonicalFrame();
        formatFrame.table.rightEye().shadowMap.format = PF_DEPTH16;
        const StereoConsistencyReport formatReport = validateCanonical(formatFrame.table);
        EXPECT_FALSE(formatReport.consistent);
        EXPECT_TRUE(formatReport.hasIssue(StereoIssueCode::ShadowFormatMismatch));
    }
}

TEST(StereoConsistency, CameraCullingFrustumPointerIsSharedByBothEyes)
{
    Root root("");
    Camera leftCamera("StereoLeftCamera", nullptr);
    Camera rightCamera("StereoRightCamera", nullptr);
    Camera sharedCullCamera("StereoSharedCullCamera", nullptr);

    const StereoRig::RigConfig rig = makeRigConfig();
    StereoRig::configureEyeProjection(leftCamera, StereoEye::Left, rig);
    StereoRig::configureEyeProjection(rightCamera, StereoEye::Right, rig);
    sharedCullCamera.setProjectionType(PT_PERSPECTIVE);
    sharedCullCamera.setFOVy(rig.fovY);
    sharedCullCamera.setAspectRatio(rig.aspectRatio);
    sharedCullCamera.setNearClipDistance(rig.nearClip);
    sharedCullCamera.setFarClipDistance(rig.farClip);
    sharedCullCamera.setFrustumExtents(-0.25f, 0.25f, 0.25f, -0.25f);

    leftCamera.setCullingFrustum(&sharedCullCamera);
    rightCamera.setCullingFrustum(&sharedCullCamera);

    constexpr uint64 frameId = 31;
    StereoEyeBindingTable table;
    table.clear(frameId);
    Matrix4 shadowVP = Math::makePerspectiveMatrix(-1, 1, -1, 1, 0.1f, 100.0f);

    StereoEyeBinding& left = table.leftEye();
    left.active = true;
    left.frameId = frameId;
    left.eyePosition = Vector3(-rig.interpupillaryDistance * 0.5f, 0, 0);
    left.eyeOrientation = Quaternion::IDENTITY;
    left.projection = StereoRig::makeProjectionSnapshot(leftCamera);
    left.cullFrustum = StereoRig::makeCullSnapshot(*leftCamera.getCullingFrustum());
    left.shadowMap = makeShadowSnapshot(2048, 2048, frameId, shadowVP,
                                        reinterpret_cast<const Texture*>(0x3000),
                                        "SharedShadow");

    StereoEyeBinding& right = table.rightEye();
    right.active = true;
    right.frameId = frameId;
    right.eyePosition = Vector3(rig.interpupillaryDistance * 0.5f, 0, 0);
    right.eyeOrientation = Quaternion::IDENTITY;
    right.projection = StereoRig::makeProjectionSnapshot(rightCamera);
    right.cullFrustum = StereoRig::makeCullSnapshot(*rightCamera.getCullingFrustum());
    right.shadowMap = left.shadowMap;

    table.setSharedCullFrustum(StereoRig::makeCullSnapshot(sharedCullCamera));

    const StereoConsistencyReport report = validateCanonical(table);
    EXPECT_TRUE(report.consistent) << report.describe();
    EXPECT_EQ(left.cullFrustum.source, table.getSharedCullFrustum().source);
    EXPECT_EQ(right.cullFrustum.source, table.getSharedCullFrustum().source);
}

TEST(StereoConsistency, EmptyTableIsRejected)
{
    StereoEyeBindingTable table;
    const StereoConsistencyReport report = validateCanonical(table);
    EXPECT_FALSE(report.consistent);
    EXPECT_TRUE(report.hasIssue(StereoIssueCode::NoActiveEye));
}

TEST(StereoConsistencyPerformance, TwoEyeFrameValidationIsBelowHalfMillisecond)
{
    CanonicalStereoFrame frame = makeCanonicalFrame();
    StereoConsistencyValidator validator;

    for (int warmup = 0; warmup < 1000; ++warmup)
    {
        StereoConsistencyReport warmupReport = validator.validate(frame.table);
        ASSERT_TRUE(warmupReport.consistent) << warmupReport.describe();
    }

    constexpr int iterations = 20000;
    const auto begin = std::chrono::steady_clock::now();
    for (int iteration = 0; iteration < iterations; ++iteration)
    {
        StereoConsistencyReport report = validator.validate(frame.table);
        EXPECT_TRUE(report.consistent) << report.describe();
    }
    const auto end = std::chrono::steady_clock::now();

    const uint64 totalNanoseconds =
        static_cast<uint64>(std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin)
                                 .count());
    const double averageNanoseconds =
        static_cast<double>(totalNanoseconds) / static_cast<double>(iterations);
    const StereoConsistencyReport measured = validator.validate(frame.table);

    std::cout << "[StereoConsistencyPerformance] average=" << averageNanoseconds << " ns/frame"
              << ", instrumented=" << measured.validationTimeNanoseconds << " ns\n";

    EXPECT_LT(averageNanoseconds, 500000.0);
    EXPECT_LT(measured.validationTimeNanoseconds, 500000u);
}
