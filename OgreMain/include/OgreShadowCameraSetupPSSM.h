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
#ifndef __ShadowCameraSetupPSSM_H__
#define __ShadowCameraSetupPSSM_H__

#include "OgrePrerequisites.h"
#include "OgreShadowCameraSetupLiSPSM.h"
#include "OgreHeaderPrefix.h"

namespace Ogre
{

    /** \addtogroup Core
    *  @{
    */
    /** \addtogroup Scene
    *  @{
    */
    /** Parallel Split Shadow Map (PSSM) shadow camera setup. 

        A PSSM shadow system uses multiple shadow maps per light and maps each
        texture into a region of space, progressing away from the camera. As such
        it is most appropriate for directional light setups. This particular version
        also uses LiSPSM projection for each split to maximise the quality. 
    @note
        Because PSSM uses multiple shadow maps per light, you will need to increase
        the number of shadow textures available (via SceneManager) to match the 
        number of shadow maps required (default is 3 per light). 
    */
    class _OgreExport PSSMShadowCameraSetup : public LiSPSMShadowCameraSetup
    {
        using LiSPSMShadowCameraSetup::setOptimalAdjustFactor;
    public:
        typedef std::vector<Real> SplitPointList;
        typedef std::vector<Real> OptimalAdjustFactorList;

        /** State of a cascade for the current frame. */
        enum CascadeSwitchState
        {
            /// Camera is stationary; the cascade is not moving or blending.
            CASCADE_STABLE,
            /// The cascade is following camera motion.
            CASCADE_MOVING,
            /// The cascade is cross-fading due to camera motion or a split change.
            CASCADE_BLENDING,
            /// The split count or split points changed; the table was rebuilt.
            CASCADE_REBUILT
        };

        /** One row of the per-frame cascade state table.

            The table maps a cascade to its camera-space coverage, its shadow map
            and its transition state. It is rebuilt at least once per frame and is
            intentionally kept small so that a 4-cascade update stays well below
            the 1 ms budget.
        */
        struct CascadeInfo
        {
            /// Cascade index / shadow map layer.
            size_t cascadeIndex;
            /// Near distance of the receiver coverage (including split padding).
            Real coverageNear;
            /// Far distance of the receiver coverage (including split padding).
            Real coverageFar;
            /// Shadow texture (array layer) used by this cascade.
            size_t shadowMapIndex;
            /// Current cascade transition state.
            CascadeSwitchState switchState;
            /// Start of the overlap band around the cascade far boundary.
            Real transitionStart;
            /// End of the overlap band around the cascade far boundary.
            Real transitionEnd;
            /// Boundary shared with the next cascade. 0 for the last cascade.
            Real boundaryDepth;
            /// Weight of the new (moving) coverage, in [0, 1].
            Real transitionWeight;
            /// True when the overlap band is centred on the shared split point.
            bool boundaryAligned;

            CascadeInfo()
                : cascadeIndex(0), coverageNear(0), coverageFar(0), shadowMapIndex(0),
                  switchState(CASCADE_STABLE), transitionStart(0), transitionEnd(0),
                  boundaryDepth(0), transitionWeight(0), boundaryAligned(false)
            {
            }
        };

        typedef std::vector<CascadeInfo> CascadeInfoList;

    private:
        uint mSplitCount;
        SplitPointList mSplitPoints;
        OptimalAdjustFactorList mOptimalAdjustFactors;
        Real mSplitPadding;

        /// Per-frame cascade -> coverage -> shadow map -> switch state table.
        mutable CascadeInfoList mCascadeTable;
        /// Camera position used by the last table update.
        mutable Vector3 mLastCascadeCameraPosition;
        /// Smoothed camera position used by the transition weights.
        mutable Vector3 mSmoothedCascadeCameraPosition;
        /// Camera direction used by the last table update.
        mutable Vector3 mLastCascadeCameraDirection;
        /// True once at least one table update has been performed.
        mutable bool mCascadeTableValid;
        /// Split count used by the current table.
        mutable uint mCascadeTableSplitCount;
        /// Split points used by the current table.
        mutable SplitPointList mCascadeTableSplitPoints;
        /// Render frame that produced the current table.
        mutable unsigned long mLastCascadeTableFrame;

        /// Camera movement below this distance is treated as stationary.
        Real mCascadeStableThreshold;
        /// Per-frame damping factor for moving cascades (0 = frozen, 1 = snap).
        Real mCascadeMotionSmoothing;
        /// Relative width of the cross-fade band around an internal split.
        Real mCascadeBoundaryBlend;
        /// Optional upper bound for the per-frame table update, in milliseconds.
        Real mCascadeUpdateBudget;
        /// Duration of the most recent table update, in milliseconds.
        mutable Real mLastCascadeUpdateMs;

        mutable std::vector<Affine3> mCascadeViewMatrices;
        mutable std::vector<Matrix4> mCascadeProjectionMatrices;
        mutable std::vector<bool> mCascadeMatrixValid;

        mutable size_t mCurrentIteration;

        void invalidateCascadeTable() const;
        void updateCascadeTable(const Vector3& cameraPosition, const Vector3& cameraDirection,
                               Real deltaTime) const;
        void rebuildCascadeTable() const;
        void blendCascadeMatrix(size_t cascadeIndex, Camera* texCam) const;

    public:
        /// @deprecated use create()
        PSSMShadowCameraSetup();
        virtual ~PSSMShadowCameraSetup();

        /// Constructor, defaults to 3 splits
        static ShadowCameraSetupPtr create()
        {
            return std::make_shared<PSSMShadowCameraSetup>();
        }

        /** Calculate a new splitting scheme.
        @param splitCount The number of splits to use
        @param nearDist The near plane to use for the first split
        @param farDist The far plane to use for the last split
        @param lambda Factor to use to reduce the split size 
        */
        void calculateSplitPoints(uint splitCount, Real nearDist, Real farDist, Real lambda = 0.95f);

        /** Manually configure a new splitting scheme.
        @param newSplitPoints A list which is splitCount + 1 entries long, containing the
            split points. The first value is the near point, the last value is the
            far point, and each value in between is both a far point of the previous
            split, and a near point for the next one.
        */
        void setSplitPoints(const SplitPointList& newSplitPoints);

        /** Set the LiSPSM optimal adjust factor for a given split (call after
            configuring splits).
        */
        void setOptimalAdjustFactor(size_t splitIndex, Real factor);

        /** Set the padding factor to apply to the near & far distances when matching up
            splits to one another, to avoid 'cracks'.
        */
        void setSplitPadding(Real pad) { mSplitPadding = pad; }

        /** Get the padding factor to apply to the near & far distances when matching up
            splits to one another, to avoid 'cracks'.
        */
        Real getSplitPadding() const { return mSplitPadding; }
        /// Get the number of splits. 
        uint getSplitCount() const { return mSplitCount; }

        /** Set the amount of camera movement that is still treated as stationary.

            Keeping a small dead zone prevents sub-texel camera motion from
            updating the cascade table and from re-introducing shadow swimming.
        */
        void setCascadeStableThreshold(Real distance) { mCascadeStableThreshold = distance; }
        Real getCascadeStableThreshold() const { return mCascadeStableThreshold; }

        /** Set the per-frame damping factor used when the camera moves.

            0 freezes the cascade matrices, 1 snaps immediately to the new
            coverage. Values around 0.25 provide a stable transition without
            adding noticeable lag.
        */
        void setCascadeMotionSmoothing(Real factor) { mCascadeMotionSmoothing = factor; }
        Real getCascadeMotionSmoothing() const { return mCascadeMotionSmoothing; }

        /** Set the relative width of the overlap band around internal splits.

            The band is aligned to the shared split point and is also used by the
            integrated PSSM shader when blending adjacent shadow maps.
        */
        void setCascadeBoundaryBlend(Real ratio) { mCascadeBoundaryBlend = ratio; }
        Real getCascadeBoundaryBlend() const { return mCascadeBoundaryBlend; }

        /** Set the per-frame cascade table update budget in milliseconds. */
        void setCascadeUpdateBudget(Real milliseconds) { mCascadeUpdateBudget = milliseconds; }
        Real getCascadeUpdateBudget() const { return mCascadeUpdateBudget; }

        /** Duration of the most recent cascade table update in milliseconds. */
        Real getLastCascadeUpdateTime() const { return mLastCascadeUpdateMs; }

        /** Update the cascade table once for the current frame.

            This is normally called automatically for iteration 0 by
            getShadowCamera(), but can also be called explicitly by a renderer
            that wants to update the table before traversing its lights.
        */
        void beginCascadeFrame(const Camera* cam, Real deltaTime = 0.0f) const;

        /** Update the cascade table from an explicit camera position and direction. */
        void beginCascadeFrame(const Vector3& cameraPosition, const Vector3& cameraDirection,
                               Real deltaTime = 0.0f) const;

        /** Return the current cascade state table. */
        const CascadeInfoList& getCascadeTable() const { return mCascadeTable; }

        /** Find the two cascades participating in a spatial transition.

            If @p viewDepth is inside an internal overlap band, @p lowerCascade and
            @p upperCascade identify the adjacent rows and @p weight is the blend
            weight of the upper cascade. At the exact split point the weight is
            0.5. A point outside every overlap band returns false.
        */
        bool getCascadeTransition(Real viewDepth, size_t& lowerCascade, size_t& upperCascade,
                                  Real& weight) const;

        /// Returns a LiSPSM shadow camera with PSSM splits base on iteration.
        void getShadowCamera(const Ogre::SceneManager *sm, const Ogre::Camera *cam,
            const Ogre::Viewport *vp, const Ogre::Light *light, Ogre::Camera *texCam, size_t iteration) const override;

        /// Returns the calculated split points.
        inline const SplitPointList& getSplitPoints() const
        { return mSplitPoints; }

        /// Returns the optimal adjust factor for a given split.
        inline Real getOptimalAdjustFactor(size_t splitIndex) const
        { return mOptimalAdjustFactors[splitIndex]; }

        /// Overridden, recommended internal use only since depends on current iteration
        Real getOptimalAdjustFactor() const override;

    };
    /** @} */
    /** @} */
}

#include "OgreHeaderSuffix.h"

#endif
