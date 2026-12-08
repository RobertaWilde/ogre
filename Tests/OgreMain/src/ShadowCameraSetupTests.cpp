/*
-----------------------------------------------------------------------------
This source file is part of OGRE
(Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org/

Copyright (c) 2000-2014 Torus Knot Software Ltd

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
-----------------------------------------------------------------------------
*/
#include <gtest/gtest.h>

#include "OgreRoot.h"
#include "OgreSceneManager.h"
#include "OgreLight.h"
#include "OgreShadowCameraSetupFocused.h"
#include "RootWithoutRenderSystemFixture.h"

#include <cmath>

using namespace Ogre;

namespace
{
    /// Exposes the protected texel snapping routine for unit testing.
    class TestableFocusedShadowCameraSetup : public FocusedShadowCameraSetup
    {
    public:
        using FocusedShadowCameraSetup::snapToTexelGrid;

        /// Builds a square bodyB centred at (centreX, centreY) in light view
        /// space. The x/y extents stay constant, mimicking a camera changing
        /// its distance (the focus region slides but keeps its size).
        static PointListBody makeBody(Real centreX, Real centreY, Real extent = 200.0f)
        {
            PointListBody body;
            const Real half = extent * 0.5f;
            body.addPoint(Vector3(centreX - half, centreY - half, -500.0f));
            body.addPoint(Vector3(centreX - half, centreY + half, -500.0f));
            body.addPoint(Vector3(centreX + half, centreY - half, -500.0f));
            body.addPoint(Vector3(centreX + half, centreY + half, -500.0f));
            body.addPoint(Vector3(centreX - half, centreY - half, -100.0f));
            body.addPoint(Vector3(centreX - half, centreY + half, -100.0f));
            body.addPoint(Vector3(centreX + half, centreY - half, -100.0f));
            body.addPoint(Vector3(centreX + half, centreY + half, -100.0f));
            return body;
        }
    };

    class ShadowTexelSnapTest : public RootWithoutRenderSystemFixture
    {
    protected:
        enum : uint32 { kShadowMapSize = 256 };

        SceneManager* mSceneManager = nullptr;
        Light* mLight = nullptr;

        void SetUp() override
        {
            RootWithoutRenderSystemFixture::SetUp();

            mSceneManager = mRoot->createSceneManager();
            mLight = mSceneManager->createLight("dirLight");
            mLight->setType(Light::LT_DIRECTIONAL);
        }

        void TearDown() override
        {
            mRoot->destroySceneManager(mSceneManager);
            RootWithoutRenderSystemFixture::TearDown();
        }

        /// Orthographic projection mapping the given light view space region to
        /// the unit cube on x/y and [-1, 1] on z.
        static Matrix4 makeOrthoProjection(Real minX, Real maxX, Real minY, Real maxY,
            Real minZ, Real maxZ)
        {
            Matrix4 proj = Matrix4::IDENTITY;
            proj[0][0] = 2.0f / (maxX - minX);
            proj[1][1] = 2.0f / (maxY - minY);
            proj[2][2] = 2.0f / (maxZ - minZ);
            proj[0][3] = -(maxX + minX) / (maxX - minX);
            proj[1][3] = -(maxY + minY) / (maxY - minY);
            proj[2][3] = -(maxZ + minZ) / (maxZ - minZ);
            return proj;
        }

        static Vector3 projectXY(const Matrix4& proj, const Vector3& point)
        {
            return proj * point;
        }
    };

    // The world-space texel size is constant (it only depends on the fixed
    // focus extent, not the camera distance), the grid lines are multiples of
    // that texel size, and the projection never drifts by more than one texel.
    TEST_F(ShadowTexelSnapTest, GridUsesConstantWorldTexelSize)
    {
        TestableFocusedShadowCameraSetup setup;

        const Real extent = 200.0f;
        const Real baseTexel = extent / kShadowMapSize;
        const Real expectedWorldTexel =
            (extent + 2.0f * baseTexel) / kShadowMapSize;
        Real previousScaleX = 0.0f;
        bool havePrevious = false;

        for (Real centre : {0.0f, 37.3f, -84.7f, 512.9f, -1001.25f})
        {
            auto body = TestableFocusedShadowCameraSetup::makeBody(centre, centre, extent);
            Matrix4 proj = makeOrthoProjection(
                centre - extent / 2, centre + extent / 2,
                centre - extent / 2, centre + extent / 2, -500.0f, -100.0f);

            Matrix4 snapped =
                setup.snapToTexelGrid(*mLight, kShadowMapSize, kShadowMapSize,
                body, proj, Affine3::IDENTITY);

            // The projected scale encodes a constant world-space texel size.
            const Real worldTexelX = 2.0f / (snapped[0][0] * kShadowMapSize);
            const Real worldTexelY = 2.0f / (snapped[1][1] * kShadowMapSize);
            EXPECT_NEAR(worldTexelX, expectedWorldTexel, 1e-5f);
            EXPECT_NEAR(worldTexelY, expectedWorldTexel, 1e-5f);

            // The scale is identical at every camera distance: the shadow
            // offset cannot grow with distance.
            if (havePrevious)
            {
                EXPECT_NEAR(snapped[0][0], previousScaleX, 1e-6f);
                EXPECT_NEAR(snapped[1][1], previousScaleX, 1e-6f);
            }
            previousScaleX = snapped[0][0];
            havePrevious = true;

            // The mapped lower boundary lies on a global texel grid line.
            const Real mappedMinX =
                (-1.0f - snapped[0][3]) / snapped[0][0];
            const Real mappedMinY =
                (-1.0f - snapped[1][3]) / snapped[1][1];
            const Real gridX = mappedMinX / expectedWorldTexel;
            const Real gridY = mappedMinY / expectedWorldTexel;
            EXPECT_NEAR(gridX, std::round(gridX), 2e-3f) << "centre=" << centre;
            EXPECT_NEAR(gridY, std::round(gridY), 2e-3f) << "centre=" << centre;

            // Snapping moves the projection by at most one texel, so there is
            // no unbounded, distance-dependent drift.
            const Vector3 regionPoint(centre - extent / 2, centre - extent / 2, -300.0f);
            const Real before = projectXY(proj, regionPoint).x;
            const Real after = projectXY(snapped, regionPoint).x;
            const Real shiftTexels = std::abs(after - before) * 0.5f * kShadowMapSize;
            EXPECT_LE(shiftTexels, 1.0f + 1e-4f) << "centre=" << centre;
        }
    }

    // Every corner of the original focus region must stay inside the shadow
    // map after snapping, so casters are never clipped and no shadows are lost.
    TEST_F(ShadowTexelSnapTest, CoverageNeverShrinks)
    {
        TestableFocusedShadowCameraSetup setup;

        const Real extent = 200.0f;
        const Real centre = 137.9f;
        auto body = TestableFocusedShadowCameraSetup::makeBody(centre, -53.1f, extent);
        Matrix4 proj = makeOrthoProjection(
            centre - extent / 2, centre + extent / 2,
            -53.1f - extent / 2, -53.1f + extent / 2, -500.0f, -100.0f);

        Matrix4 snapped =
            setup.snapToTexelGrid(*mLight, kShadowMapSize, kShadowMapSize,
                body, proj, Affine3::IDENTITY);

        for (size_t i = 0; i < body.getPointCount(); ++i)
        {
            const Vector3 ndc = projectXY(snapped, body.getPoint(i));
            // The one-texel margin means original region corners sit inside
            // the texture rather than exactly on its border.
            EXPECT_GE(ndc.x, -1.0f);
            EXPECT_LE(ndc.x, 1.0f);
            EXPECT_GE(ndc.y, -1.0f);
            EXPECT_LE(ndc.y, 1.0f);
        }
    }

    // Two camera distances produce grids whose texel coordinates differ by
    // whole texels only: a given world point is sampled identically, so the
    // shadow keeps the same offset instead of swimming beside its caster.
    TEST_F(ShadowTexelSnapTest, GridsStayAlignedAcrossDistances)
    {
        TestableFocusedShadowCameraSetup setup;

        const Real extent = 200.0f;
        const Vector3 worldPoint(12.5f, -7.25f, -250.0f);

        Real previousTexelX = 0.0f, previousTexelY = 0.0f;
        bool havePrevious = false;

        for (Real centre : {0.0f, 41.0f, 168.0f, -256.0f})
        {
            auto body = TestableFocusedShadowCameraSetup::makeBody(centre, centre, extent);
            Matrix4 proj = makeOrthoProjection(
                centre - extent / 2, centre + extent / 2,
                centre - extent / 2, centre + extent / 2, -500.0f, -100.0f);

            Matrix4 snapped =
                setup.snapToTexelGrid(*mLight, kShadowMapSize, kShadowMapSize,
                body, proj, Affine3::IDENTITY);

            const Vector3 ndc = projectXY(snapped, worldPoint);
            const Real texelX = (ndc.x * 0.5f + 0.5f) * kShadowMapSize;
            const Real texelY = (ndc.y * 0.5f + 0.5f) * kShadowMapSize;

            if (havePrevious)
            {
                // Texel coordinates of a fixed world point differ by whole
                // texels only: the fractional sampling position never changes,
                // so the shadow stays glued to its caster.
                const Real diffX = std::abs(texelX - previousTexelX);
                const Real diffY = std::abs(texelY - previousTexelY);
                EXPECT_NEAR(diffX, std::round(diffX), 2e-3f);
                EXPECT_NEAR(diffY, std::round(diffY), 2e-3f);
            }

            previousTexelX = texelX;
            previousTexelY = texelY;
            havePrevious = true;
        }
    }

    // Point/spot lights use a perspective projection without a constant texel
    // size: the projection must be returned untouched.
    TEST_F(ShadowTexelSnapTest, PerspectiveLightsAreUnchanged)
    {
        TestableFocusedShadowCameraSetup setup;

        mLight->setType(Light::LT_POINT);
        auto body = TestableFocusedShadowCameraSetup::makeBody(0.0f, 0.0f);
        Matrix4 proj = makeOrthoProjection(-100.0f, 100.0f, -100.0f, 100.0f, -500.0f, -100.0f);

        Matrix4 result =
            setup.snapToTexelGrid(*mLight, kShadowMapSize, kShadowMapSize,
                body, proj, Affine3::IDENTITY);

        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col)
                EXPECT_FLOAT_EQ(result[row][col], proj[row][col]);
    }

    // Width and height are snapped independently, so non-square shadow maps
    // keep a constant, per-axis world-space texel size.
    TEST_F(ShadowTexelSnapTest, NonSquareMapSnapsPerAxis)
    {
        TestableFocusedShadowCameraSetup setup;

        const uint32 mapWidth = 512;
        const uint32 mapHeight = 256;
        const Real extent = 200.0f;

        Real previousScaleX = 0.0f, previousScaleY = 0.0f;
        bool havePrevious = false;

        for (Real centre : {10.0f, 234.5f, -470.25f})
        {
            auto body = TestableFocusedShadowCameraSetup::makeBody(centre, centre, extent);
            Matrix4 proj = makeOrthoProjection(
                centre - extent / 2, centre + extent / 2,
                centre - extent / 2, centre + extent / 2, -500.0f, -100.0f);

            Matrix4 snapped =
                setup.snapToTexelGrid(*mLight, mapWidth, mapHeight,
                    body, proj, Affine3::IDENTITY);

            const Real worldTexelX = 2.0f / (snapped[0][0] * mapWidth);
            const Real worldTexelY = 2.0f / (snapped[1][1] * mapHeight);

            // Constant across camera distance.
            if (havePrevious)
            {
                EXPECT_NEAR(snapped[0][0], previousScaleX, 1e-6f);
                EXPECT_NEAR(snapped[1][1], previousScaleY, 1e-6f);
            }
            previousScaleX = snapped[0][0];
            previousScaleY = snapped[1][1];
            havePrevious = true;

            // Each axis honours its own shadow-map resolution.
            EXPECT_GT(worldTexelX, 0.0f);
            EXPECT_GT(worldTexelY, 0.0f);
            // Both axes carry the same one-texel margin, so their ratio is the
            // resolution ratio adjusted by that margin.
            const Real expectedRatio =
                (static_cast<Real>(mapHeight) / mapWidth) *
                (1.0f + 2.0f / mapWidth) / (1.0f + 2.0f / mapHeight);
            EXPECT_NEAR(worldTexelX / worldTexelY, expectedRatio, 1e-4f);
        }
    }
}
