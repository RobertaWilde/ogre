/*
-----------------------------------------------------------------------------
This source file is part of OGRE
(Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org/

Copyright (c) 2000-2014 Torus Knot Software Ltd
Copyright (c) 2006 Matthias Fink, netAllied GmbH <matthias.fink@web.de>                             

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

#include "OgreStableHeaders.h"
#include "OgreShadowCameraSetupPSSM.h"
#include "OgreCamera.h"
#include "OgreRoot.h"

#include <algorithm>
#include <chrono>

namespace Ogre
{
    //---------------------------------------------------------------------
    PSSMShadowCameraSetup::PSSMShadowCameraSetup()
        : mSplitPadding(1.0f)
        , mCascadeTableValid(false)
        , mCascadeTableSplitCount(0)
        , mLastCascadeTableFrame(~0ul)
        , mCascadeStableThreshold(0.001f)
        , mCascadeMotionSmoothing(0.25f)
        , mCascadeBoundaryBlend(0.08f)
        , mCascadeUpdateBudget(1.0f)
        , mLastCascadeUpdateMs(0.0f)
        , mCurrentIteration(0)
    {
        calculateSplitPoints(3, 100, 100000);
        setOptimalAdjustFactor(0, 5);
        setOptimalAdjustFactor(1, 1);
        setOptimalAdjustFactor(2, 0);


    }
    //---------------------------------------------------------------------
    PSSMShadowCameraSetup::~PSSMShadowCameraSetup()
    {
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::calculateSplitPoints(uint splitCount, Real nearDist, Real farDist, Real lambda)
    {
        if (splitCount < 2)
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "Cannot specify less than 2 splits", 
            "PSSMShadowCameraSetup::calculateSplitPoints");

        mSplitPoints.resize(splitCount + 1);
        mOptimalAdjustFactors.resize(splitCount);
        mSplitCount = splitCount;

        mSplitPoints[0] = nearDist;
        for (size_t i = 1; i < mSplitCount; i++)
        {
            Real fraction = (Real)i / (Real)mSplitCount;
            Real splitPoint = lambda * nearDist * Math::Pow(farDist / nearDist, fraction) +
                (1.0f - lambda) * (nearDist + fraction * (farDist - nearDist));

            mSplitPoints[i] = splitPoint;
        }
        mSplitPoints[splitCount] = farDist;

        invalidateCascadeTable();
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::setSplitPoints(const SplitPointList& newSplitPoints)
    {
        if (newSplitPoints.size() < 3) // 3, not 2 since splits + 1 points
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "Cannot specify less than 2 splits", 
            "PSSMShadowCameraSetup::setSplitPoints");
        mSplitCount = static_cast<uint>(newSplitPoints.size() - 1);
        mSplitPoints = newSplitPoints;
        mOptimalAdjustFactors.resize(mSplitCount);
        invalidateCascadeTable();
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::setOptimalAdjustFactor(size_t splitIndex, Real factor)
    {
        if (splitIndex >= mOptimalAdjustFactors.size())
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "Split index out of range", 
            "PSSMShadowCameraSetup::setOptimalAdjustFactor");
        mOptimalAdjustFactors[splitIndex] = factor;
        
    }
    //---------------------------------------------------------------------
    Real PSSMShadowCameraSetup::getOptimalAdjustFactor() const
    {
        // simplifies the overriding of the LiSPSM opt adjust factor use
        return mOptimalAdjustFactors[mCurrentIteration];
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::invalidateCascadeTable() const
    {
        mCascadeTableValid = false;
        mCascadeTable.clear();
        mCascadeViewMatrices.clear();
        mCascadeProjectionMatrices.clear();
        mCascadeMatrixValid.clear();
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::rebuildCascadeTable() const
    {
        mCascadeTable.resize(mSplitCount);
        mCascadeViewMatrices.resize(mSplitCount, Affine3::IDENTITY);
        mCascadeProjectionMatrices.resize(mSplitCount, Matrix4::IDENTITY);
        mCascadeMatrixValid.assign(mSplitCount, false);
        mCascadeTableSplitCount = mSplitCount;
        mCascadeTableSplitPoints = mSplitPoints;

        const Real epsilon =
            std::max(static_cast<Real>(1e-5), mCascadeStableThreshold * static_cast<Real>(0.5));

        for (size_t i = 0; i < mCascadeTable.size(); ++i)
        {
            CascadeInfo& info = mCascadeTable[i];
            info.cascadeIndex = i;
            info.shadowMapIndex = i;
            info.coverageNear = mSplitPoints[i];
            info.coverageFar = mSplitPoints[i + 1];

            if (i > 0)
                info.coverageNear -= mSplitPadding;
            if (i + 1 < mCascadeTable.size())
                info.coverageFar += mSplitPadding;

            if (i + 1 < mCascadeTable.size())
            {
                const Real lowerRange = mSplitPoints[i + 1] - mSplitPoints[i];
                const Real upperRange = mSplitPoints[i + 2] - mSplitPoints[i + 1];
                const Real halfBand =
                    std::max(static_cast<Real>(0), std::min(lowerRange, upperRange)) *
                    mCascadeBoundaryBlend * static_cast<Real>(0.5);

                info.boundaryDepth = mSplitPoints[i + 1];
                info.transitionStart = info.boundaryDepth - halfBand;
                info.transitionEnd = info.boundaryDepth + halfBand;
                // Keep the band centred on the shared split. Expanding coverage
                // instead of clipping the band guarantees both neighbouring rows
                // report the same boundary and never leave a gap between maps.
                info.coverageFar = std::max(info.coverageFar, info.transitionEnd);
                const Real centre = (info.transitionStart + info.transitionEnd) * static_cast<Real>(0.5);
                info.boundaryAligned = Math::Abs(centre - info.boundaryDepth) <= epsilon;
            }
            else
            {
                info.boundaryDepth = 0;
                info.transitionStart = info.coverageFar;
                info.transitionEnd = info.coverageFar;
                info.boundaryAligned = true;
            }

            info.switchState = CASCADE_REBUILT;
            info.transitionWeight = 1.0f;
        }

        for (size_t i = 0; i + 1 < mCascadeTable.size(); ++i)
            mCascadeTable[i + 1].coverageNear =
                std::min(mCascadeTable[i + 1].coverageNear, mCascadeTable[i].transitionStart);
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::updateCascadeTable(const Vector3& cameraPosition,
                                                   const Vector3& cameraDirection,
                                                   Real deltaTime) const
    {
        auto start = std::chrono::high_resolution_clock::now();

        const bool geometryChanged =
            !mCascadeTableValid || mCascadeTableSplitCount != mSplitCount ||
            mCascadeTableSplitPoints != mSplitPoints;

        if (geometryChanged)
        {
            rebuildCascadeTable();
            mLastCascadeCameraPosition = cameraPosition;
            mSmoothedCascadeCameraPosition = cameraPosition;
            mLastCascadeCameraDirection = cameraDirection;
            mCascadeTableValid = true;
        }
        else
        {
            const Real motion = (cameraPosition - mLastCascadeCameraPosition).length();
            if (motion <= mCascadeStableThreshold)
            {
                for (CascadeInfo& info : mCascadeTable)
                {
                    info.switchState = CASCADE_STABLE;
                    info.transitionWeight = 0.0f;
                }
            }
            else
            {
                // Treat the damping factor as a 60 Hz frame coefficient so the
                // result stays consistent when the frame time changes.
                const Real baseAlpha =
                    Math::Clamp(mCascadeMotionSmoothing, static_cast<Real>(0.01), static_cast<Real>(1));
                const Real frameScale =
                    deltaTime > 0 ? std::max(static_cast<Real>(1), deltaTime * static_cast<Real>(60))
                                  : static_cast<Real>(1);
                const Real dampedAlpha =
                    static_cast<Real>(1) -
                    Math::Pow(static_cast<Real>(1) - baseAlpha, frameScale);

                // A large camera step should catch up quickly, but still use the
                // damped value instead of snapping to the new coverage.
                const Real firstCoverage =
                    std::max(mCascadeTable.front().coverageFar - mCascadeTable.front().coverageNear,
                             static_cast<Real>(1));
                const Real motionRatio = Math::Clamp(motion / firstCoverage, static_cast<Real>(0),
                                                     static_cast<Real>(1));
                const Real alpha =
                    Math::Clamp(dampedAlpha + motionRatio * (static_cast<Real>(1) - dampedAlpha),
                                static_cast<Real>(0), static_cast<Real>(1));

                mSmoothedCascadeCameraPosition +=
                    (cameraPosition - mSmoothedCascadeCameraPosition) * alpha;

                for (size_t i = 0; i < mCascadeTable.size(); ++i)
                {
                    CascadeInfo& info = mCascadeTable[i];
                    const bool hasBoundary = i + 1 < mCascadeTable.size();
                    info.switchState =
                        hasBoundary && alpha < static_cast<Real>(1) ? CASCADE_BLENDING : CASCADE_MOVING;
                    info.transitionWeight = alpha;
                }
            }

            mLastCascadeCameraPosition = cameraPosition;
            mLastCascadeCameraDirection = cameraDirection;
        }

        auto end = std::chrono::high_resolution_clock::now();
        mLastCascadeUpdateMs =
            std::chrono::duration<Real, std::milli>(end - start).count();
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::beginCascadeFrame(const Camera* cam, Real deltaTime) const
    {
        OgreAssert(cam != NULL, "Camera is NULL");
        beginCascadeFrame(cam->getDerivedPosition(), cam->getDerivedDirection(), deltaTime);
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::beginCascadeFrame(const Vector3& cameraPosition,
                                                  const Vector3& cameraDirection,
                                                  Real deltaTime) const
    {
        updateCascadeTable(cameraPosition, cameraDirection, deltaTime);
        if (Root::getSingletonPtr())
            mLastCascadeTableFrame = Root::getSingleton().getNextFrameNumber();
    }
    //---------------------------------------------------------------------
    bool PSSMShadowCameraSetup::getCascadeTransition(Real viewDepth, size_t& lowerCascade,
                                                     size_t& upperCascade, Real& weight) const
    {
        for (size_t i = 0; i + 1 < mCascadeTable.size(); ++i)
        {
            const CascadeInfo& info = mCascadeTable[i];
            const Real width = info.transitionEnd - info.transitionStart;
            if (width <= 0)
                continue;

            if (viewDepth >= info.transitionStart && viewDepth <= info.transitionEnd)
            {
                Real t = (viewDepth - info.transitionStart) / width;
                t = Math::Clamp(t, static_cast<Real>(0), static_cast<Real>(1));
                // Smoothstep keeps the derivative zero at both ends of the band.
                lowerCascade = i;
                upperCascade = i + 1;
                weight = t * t * (static_cast<Real>(3) - static_cast<Real>(2) * t);
                return true;
            }
        }
        return false;
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::blendCascadeMatrix(size_t cascadeIndex, Camera* texCam) const
    {
        if (cascadeIndex >= mCascadeMatrixValid.size() || !mCascadeMatrixValid[cascadeIndex] ||
            cascadeIndex >= mCascadeTable.size())
        {
            return;
        }

        const Real weight =
            Math::Clamp(mCascadeTable[cascadeIndex].transitionWeight, static_cast<Real>(0),
                        static_cast<Real>(1));
        if (weight >= static_cast<Real>(1) || weight <= 0)
            return;

        const Affine3 targetView = texCam->getViewMatrix();
        const Matrix4 targetProjection = texCam->getProjectionMatrix();
        Affine3 view = mCascadeViewMatrices[cascadeIndex];
        Matrix4 projection = mCascadeProjectionMatrices[cascadeIndex];

        for (size_t row = 0; row < 4; ++row)
        {
            for (size_t column = 0; column < 4; ++column)
            {
                view[row][column] =
                    view[row][column] +
                    (targetView[row][column] - view[row][column]) * weight;
                projection[row][column] =
                    projection[row][column] +
                    (targetProjection[row][column] - projection[row][column]) * weight;
            }
        }

        texCam->setCustomViewMatrix(true, view);
        texCam->setCustomProjectionMatrix(true, projection);
    }
    //---------------------------------------------------------------------
    void PSSMShadowCameraSetup::getShadowCamera(const Ogre::SceneManager *sm, const Ogre::Camera *cam,
        const Ogre::Viewport *vp, const Ogre::Light *light, Ogre::Camera *texCam, size_t iteration) const
    {
        if (iteration == 0)
        {
            const unsigned long frame = Root::getSingleton().getNextFrameNumber();
            if (frame != mLastCascadeTableFrame)
            {
                beginCascadeFrame(cam);
                mLastCascadeTableFrame = frame;
            }
        }

        // apply the right clip distance.
        Real nearDist = mSplitPoints[iteration];
        Real farDist = mSplitPoints[iteration + 1];

        // Add a padding factor to internal distances so that the connecting split point will not have bad artifacts.
        if (iteration > 0)
        {
            nearDist -= mSplitPadding;
        }
        if (iteration < mSplitCount - 1)
        {
            farDist += mSplitPadding;
        }

        mCurrentIteration = iteration;

        // Ouch, I know this is hacky, but it's the easiest way to re-use LiSPSM / Focused
        // functionality right now without major changes
        Camera* _cam = const_cast<Camera*>(cam);
        Real oldNear = _cam->getNearClipDistance();
        Real oldFar = _cam->getFarClipDistance();
        Frustum* oldCull = _cam->getCullingFrustum();
        _cam->setNearClipDistance(nearDist);
        _cam->setFarClipDistance(farDist);
        _cam->setCullingFrustum(NULL);

        LiSPSMShadowCameraSetup::getShadowCamera(sm, cam, vp, light, texCam, iteration);

        if (iteration < mCascadeTable.size())
        {
            const CascadeInfo& info = mCascadeTable[iteration];
            if (info.transitionWeight > 0 && info.transitionWeight < 1)
                blendCascadeMatrix(iteration, texCam);

            mCascadeViewMatrices[iteration] = texCam->getViewMatrix();
            mCascadeProjectionMatrices[iteration] = texCam->getProjectionMatrix();
            mCascadeMatrixValid[iteration] = true;
        }

        // restore near/far
        _cam->setNearClipDistance(oldNear);
        _cam->setFarClipDistance(oldFar);
        _cam->setCullingFrustum(oldCull);

    }
}
