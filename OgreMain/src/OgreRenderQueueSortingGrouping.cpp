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
#include "OgreStableHeaders.h"
#include "OgreRenderQueueSortingGrouping.h"
#include <algorithm>
#include <cstring>
#include <typeinfo>

namespace Ogre {
namespace {
    uint32 hashString(uint32 hash, const String& value)
    {
        return value.empty() ? hash : FastHash(value.data(), value.size(), hash);
    }

    /// Stable key for renderables that cannot be separated by camera depth.
    uint32 buildStableSortKey(const RenderablePass& entry,
                              const Matrix4* transforms, size_t transformCount)
    {
        uint32 key = entry.renderable->getTransparentSortKey();
        key = HashCombine(key, entry.pass->getHash());
        key = HashCombine(key, entry.pass->getIndex());
        key = hashString(key, entry.pass->getName());

        const Technique* technique = entry.pass->getParent();
        if (technique && technique->getParent())
            key = hashString(key, technique->getParent()->getName());

        key = FastHash(typeid(*entry.renderable).name(),
                       strlen(typeid(*entry.renderable).name()), key);
        for (size_t i = 0; i < transformCount; ++i)
        {
            for (size_t row = 0; row < 4; ++row)
                for (size_t column = 0; column < 4; ++column)
                    key = HashCombine(key, transforms[i][row][column]);
        }
        return key;
    }

    Real computeCameraAxisDepth(const Renderable* renderable, const Camera* camera,
                                const Matrix4& transform)
    {
        const Vector3 position = transform.getTrans();
        if (renderable->getUseIdentityView())
            return -position.z;

        const Vector3 relative = position - camera->getDerivedPosition();
        return camera->getDerivedDirection().dotProduct(relative);
    }

    /// Comparator to order objects by descending camera-axis depth
    struct DistanceSortDescendingLess
    {
        bool operator()(const RenderablePass& a, const RenderablePass& b) const
        {
            // Primary key: camera-axis depth, DESCENDING (far objects first).
            // Unlike euclidean distance this matches the depth buffer ordering
            // and therefore remains correct while the camera is rotated.
            if (a.sortDepth != b.sortDepth)
                return a.sortDepth > b.sortDepth;

            // Equal depth: group by pass to reduce state changes, then use a
            // content-derived key. Neither pass pointers nor insertion order
            // can make the result differ between two application runs.
            const uint32 ahash = a.pass->getHash();
            const uint32 bhash = b.pass->getHash();
            if (ahash != bhash)
                return ahash < bhash;
            return a.stableSortKey < b.stableSortKey;
        }
    };

    /// Functor for accessing the precomputed stable tie-break key
    struct RadixSortFunctorStableKey
    {
        uint32 operator()(const RenderablePass& p) const
        {
            return p.stableSortKey;
        }
    };

    /// Functor for accessing sort value 1 for radix sort (Pass)
    struct RadixSortFunctorPass
    {
        uint32 operator()(const RenderablePass& p) const
        {
            return p.pass->getHash();
        }
    };

    /// Functor for descending sort value 2 for radix sort (distance)
    struct RadixSortFunctorDistance
    {
        float operator()(const RenderablePass& p) const
        {
            // Sort DESCENDING by depth (ie far objects first), use negative depth
            // here because radix sorter always dealing with accessing sort
            return static_cast<float>(-p.sortDepth);
        }
    };
}
    //-----------------------------------------------------------------------
    RenderPriorityGroup::RenderPriorityGroup(RenderQueueGroup* parent, 
            bool splitPassesByLightingType,
            bool splitNoShadowPasses, 
            bool shadowCastersNotReceivers)
        : mParent(parent)
        , mSplitPassesByLightingType(splitPassesByLightingType)
        , mSplitNoShadowPasses(splitNoShadowPasses)
        , mShadowCastersNotReceivers(shadowCastersNotReceivers)
    {
        // Initialise collection sorting options
        // this can become dynamic according to invocation later
        defaultOrganisationMode();

        // Transparents will always be sorted this way
        mTransparents.addOrganisationMode(QueuedRenderableCollection::OM_SORT_DESCENDING);

        
    }
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::resetOrganisationModes(void)
    {
        mSolidsBasic.resetOrganisationModes();
        mSolidsDiffuseSpecular.resetOrganisationModes();
        mSolidsDecal.resetOrganisationModes();
        mSolidsNoShadowReceive.resetOrganisationModes();
        mTransparentsUnsorted.resetOrganisationModes();
    }
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::addOrganisationMode(QueuedRenderableCollection::OrganisationMode om)
    {
        mSolidsBasic.addOrganisationMode(om);
        mSolidsDiffuseSpecular.addOrganisationMode(om);
        mSolidsDecal.addOrganisationMode(om);
        mSolidsNoShadowReceive.addOrganisationMode(om);
        mTransparentsUnsorted.addOrganisationMode(om);
    }
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::defaultOrganisationMode(void)
    {
        resetOrganisationModes();
        addOrganisationMode(QueuedRenderableCollection::OM_PASS_GROUP);
    }
    //-----------------------------------------------------------------------
    //-----------------------------------------------------------------------
    static void addPassesTo(QueuedRenderableCollection& collection, Technique* pTech, Renderable* rend)
    {
        for (auto* p : pTech->getPasses())
        {
            collection.addRenderable(p, rend);
        }
    }
    void RenderPriorityGroup::addRenderable(Renderable* rend, Technique* pTech)
    {
        // Transparent and depth/colour settings mean depth sorting is required?
        // Note: colour write disabled with depth check/write enabled means
        //       setup depth buffer for other passes use.
        if (pTech->isTransparentSortingForced() || 
            (pTech->isTransparent() && 
            (!pTech->isDepthWriteEnabled() ||
             !pTech->isDepthCheckEnabled() ||
             pTech->hasColourWriteDisabled())))
        {
            if (pTech->isTransparentSortingEnabled())
                addPassesTo(mTransparents, pTech, rend);
            else
                addPassesTo(mTransparentsUnsorted, pTech, rend);
        }
        else
        {
            if (mSplitNoShadowPasses &&
                mParent->getShadowsEnabled() &&
                (!pTech->getParent()->getReceiveShadows() ||
                 (rend->getCastsShadows() && mShadowCastersNotReceivers)))
            {
                // Add solid renderable and add passes to no-shadow group
                addPassesTo(mSolidsNoShadowReceive, pTech, rend);
            }
            else
            {
                if (mSplitPassesByLightingType && mParent->getShadowsEnabled())
                {
                    addSolidRenderableSplitByLightType(pTech, rend);
                }
                else
                {
                    addPassesTo(mSolidsBasic, pTech, rend);
                }
            }
        }

    }
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::addSolidRenderableSplitByLightType(Technique* pTech,
        Renderable* rend)
    {
        // Divide the passes into the 3 categories
        const IlluminationPassList& passes = pTech->getIlluminationPasses();

        for(auto p : passes)
        {
            // Insert into solid list
            QueuedRenderableCollection* collection = NULL;
            switch(p->stage)
            {
            case IS_AMBIENT:
                collection = &mSolidsBasic;
                break;
            case IS_PER_LIGHT:
                collection = &mSolidsDiffuseSpecular;
                break;
            case IS_DECAL:
                collection = &mSolidsDecal;
                break;
            default:
                assert(false); // should never happen
            };

            collection->addRenderable(p->pass, rend);
        }
    }
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::removePassEntry(Pass* p)
    {
        mSolidsBasic.removePassGroup(p);
        mSolidsDiffuseSpecular.removePassGroup(p);
        mSolidsNoShadowReceive.removePassGroup(p);
        mSolidsDecal.removePassGroup(p);
        mTransparentsUnsorted.removePassGroup(p);
        mTransparents.removePassGroup(p); // shouldn't be any, but for completeness
    }   
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::clear(void)
    {
        // Delete queue groups which are using passes which are to be
        // deleted, we won't need these any more and they clutter up 
        // the list and can cause problems with future clones
        {
            // Hmm, a bit hacky but least obtrusive for now
                    OGRE_LOCK_MUTEX(Pass::msPassGraveyardMutex);
            const Pass::PassSet& graveyardList = Pass::getPassGraveyard();
            for (auto* p : graveyardList)
            {
                removePassEntry(p);
            }
        }

        // Now remove any dirty passes, these will have their hashes recalculated
        // by the parent queue after all groups have been processed
        // If we don't do this, the std::map will become inconsistent for new insterts
        {
            // Hmm, a bit hacky but least obtrusive for now
                    OGRE_LOCK_MUTEX(Pass::msDirtyHashListMutex);
            const Pass::PassSet& dirtyList = Pass::getDirtyHashList();
            for (auto* p : dirtyList)
            {
                removePassEntry(p);
            }
        }
        // NB we do NOT clear the graveyard or the dirty list here, because 
        // it needs to be acted on for all groups, the parent queue takes 
        // care of this afterwards

        // Now empty the remaining collections
        // Note that groups don't get deleted, just emptied hence the difference
        // between the pass groups which are removed above, and clearing done
        // here
        mSolidsBasic.clear();
        mSolidsDecal.clear();
        mSolidsDiffuseSpecular.clear();
        mSolidsNoShadowReceive.clear();
        mTransparentsUnsorted.clear();
        mTransparents.clear();

    }
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::sort(const Camera* cam)
    {
        mSolidsBasic.sort(cam);
        mSolidsDecal.sort(cam);
        mSolidsDiffuseSpecular.sort(cam);
        mSolidsNoShadowReceive.sort(cam);
        mTransparentsUnsorted.sort(cam);
        mTransparents.sort(cam);
    }
    //-----------------------------------------------------------------------
    void RenderPriorityGroup::merge( const RenderPriorityGroup* rhs )
    {
        mSolidsBasic.merge( rhs->mSolidsBasic );
        mSolidsDecal.merge( rhs->mSolidsDecal );
        mSolidsDiffuseSpecular.merge( rhs->mSolidsDiffuseSpecular );
        mSolidsNoShadowReceive.merge( rhs->mSolidsNoShadowReceive );
        mTransparentsUnsorted.merge( rhs->mTransparentsUnsorted );
        mTransparents.merge( rhs->mTransparents );
    }
    //-----------------------------------------------------------------------
    QueuedRenderableCollection::QueuedRenderableCollection(void)
        :mOrganisationMode(0)
    {
    }

    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::clear(void)
    {
        for (auto& i : mGrouped)
        {
            // Clear the list associated with this pass, but leave the pass entry
            i.second.clear();
        }

        // Clear sorted list
        mSortedDescending.clear();
    }
    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::removePassGroup(Pass* p)
    {
        PassGroupRenderableMap::iterator i;

        i = mGrouped.find(p);
        if (i != mGrouped.end())
        {
            // erase from map
            mGrouped.erase(i);
        }
    }
    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::sort(const Camera* cam)
    {
        /// Radix sorter for accessing sort value 0 (stable tie-break)
        static RadixSort<RenderablePassList, RenderablePass, uint32> msRadixSorter0;
        /// Radix sorter for accessing sort value 1 (Pass)
        static RadixSort<RenderablePassList, RenderablePass, uint32> msRadixSorter1;
        /// Radix sorter for sort value 2 (distance)
        static RadixSort<RenderablePassList, RenderablePass, float> msRadixSorter2;

        // ascending and descending sort both set bit 1
        // We always sort descending, because the only difference is in the
        // acceptVisitor method, where we iterate in reverse in ascending mode
        if (mOrganisationMode & OM_SORT_DESCENDING)
        {
            std::vector<Matrix4> transforms;
            for (auto& entry : mSortedDescending)
            {
                const size_t count = std::max<size_t>(
                    1, entry.renderable->getNumWorldTransforms());
                if (transforms.size() < count)
                    transforms.resize(count);

                entry.renderable->getWorldTransforms(transforms.data());
                entry.sortDepth = computeCameraAxisDepth(
                    entry.renderable, cam, transforms.front());
                entry.stableSortKey = buildStableSortKey(
                    entry, transforms.data(), count);
            }

            // We can either use a stable_sort and the 'less' implementation,
            // or a 2-pass radix sort (once by pass, then by distance, since
            // radix sorting is inherently stable this will work)
            // We use stable_sort if the number of items is 512 or less, since
            // the complexity of the radix sort is approximately O(10N), since 
            // each sort is O(5N) (1 pass histograms, 4 passes sort)
            // Since stable_sort has a worst-case performance of O(N(logN)^2)
            // the performance tipping point is from about 1500 items, but in
            // stable_sorts best-case scenario O(NlogN) it would be much higher.
            // Take a stab at 2000 items.
            
            if (mSortedDescending.size() > 2000)
            {
                // sort by stable key
                msRadixSorter0.sort(mSortedDescending, RadixSortFunctorStableKey());
                // sort by pass
                msRadixSorter1.sort(mSortedDescending, RadixSortFunctorPass());
                // sort by depth
                msRadixSorter2.sort(mSortedDescending, RadixSortFunctorDistance());
            }
            else
            {
                std::stable_sort(
                    mSortedDescending.begin(), mSortedDescending.end(), 
                    DistanceSortDescendingLess());
            }
        }
        else if (mOrganisationMode & OM_PASS_GROUP)
        {
            // cluster by submesh
            for(auto& it : mGrouped)
            {
                auto instanced = it.first->hasVertexProgram() && it.first->getVertexProgram()->isInstancingIncluded();
                if (!instanced)
                    continue;

                // a sort instead of a map of lists, which allocated per SubMesh every frame
                std::vector<std::pair<SubMesh*, Renderable*>> bySubMesh;
                bySubMesh.reserve(it.second.size());
                for (auto* rend : it.second)
                {
                    // as dynamic_cast, without walking the class hierarchy: SubEntity is never derived from
                    auto subEntity = typeid(*rend) == typeid(SubEntity) ? static_cast<SubEntity*>(rend) : nullptr;
                    bySubMesh.emplace_back(subEntity ? subEntity->getSubMesh() : 0, rend);
                }
                std::stable_sort(bySubMesh.begin(), bySubMesh.end(),
                                 [](const std::pair<SubMesh*, Renderable*>& a,
                                    const std::pair<SubMesh*, Renderable*>& b) { return a.first < b.first; });
                for (size_t i = 0; i < bySubMesh.size(); i++)
                    it.second[i] = bySubMesh[i].second;
            }
        }
    }

    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::addRenderable(Pass* pass, Renderable* rend)
    {
        // ascending and descending sort both set bit 1
        if (mOrganisationMode & OM_SORT_DESCENDING)
        {
            mSortedDescending.push_back(RenderablePass(rend, pass));
        }

        if (mOrganisationMode & OM_PASS_GROUP)
        {
            // Optionally create new pass entry, build a new list
            // Note that this pass and list are never destroyed until the
            // engine shuts down, or a pass is destroyed or has it's hash
            // recalculated, although the lists will be cleared
            // look up first: emplace allocates a node even if the pass is already there
            PassGroupRenderableMap::iterator i = mGrouped.find(pass);
            if (i == mGrouped.end())
                i = mGrouped.emplace(pass, RenderableList()).first;

            // Insert renderable
            i->second.push_back(rend);
            
        }
        
    }
    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::acceptVisitor(
        QueuedRenderableVisitor* visitor, OrganisationMode om) const
    {
        if ((om & mOrganisationMode) == 0)
        {
            // try to fall back
            if (OM_PASS_GROUP & mOrganisationMode)
                om = OM_PASS_GROUP;
            else if (OM_SORT_ASCENDING & mOrganisationMode)
                om = OM_SORT_ASCENDING;
            else if (OM_SORT_DESCENDING & mOrganisationMode)
                om = OM_SORT_DESCENDING;
            else
                OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, 
                    "Organisation mode requested in acceptVistor was not notified "
                    "to this class ahead of time, therefore may not be supported.", 
                    "QueuedRenderableCollection::acceptVisitor");
        }

        switch(om)
        {
        case OM_PASS_GROUP:
            acceptVisitorGrouped(visitor);
            break;
        case OM_SORT_DESCENDING:
            acceptVisitorDescending(visitor);
            break;
        case OM_SORT_ASCENDING:
            acceptVisitorAscending(visitor);
            break;
        }
        
    }
    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::acceptVisitorGrouped(
        QueuedRenderableVisitor* visitor) const
    {
        for (auto& ipass : mGrouped)
        {
            // Fast bypass if this group is now empty
            if (ipass.second.empty()) continue;

            visitor->visit(ipass.first, const_cast<RenderableList&>(ipass.second));
        } 

    }
    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::acceptVisitorDescending(
        QueuedRenderableVisitor* visitor) const
    {
        // List is already in descending order, so iterate forward
        for (const auto& i : mSortedDescending)
        {
            visitor->visit(const_cast<RenderablePass*>(&i));
        }
    }
    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::acceptVisitorAscending(
        QueuedRenderableVisitor* visitor) const
    {
        // List is in descending order, so iterate in reverse
        RenderablePassList::const_reverse_iterator i, iend;

        iend = mSortedDescending.rend();
        for (i = mSortedDescending.rbegin(); i != iend; ++i)
        {
            visitor->visit(const_cast<RenderablePass*>(&(*i)));
        }

    }
    //-----------------------------------------------------------------------
    void QueuedRenderableCollection::merge( const QueuedRenderableCollection& rhs )
    {
        mSortedDescending.insert( mSortedDescending.end(), rhs.mSortedDescending.begin(), rhs.mSortedDescending.end() );

        for (const auto& srcGroup : rhs.mGrouped)
        {
            // Optionally create new pass entry, build a new list
            // Note that this pass and list are never destroyed until the
            // engine shuts down, or a pass is destroyed or has it's hash
            // recalculated, although the lists will be cleared
            PassGroupRenderableMap::iterator dstGroup = mGrouped.emplace(srcGroup.first, RenderableList()).first;

            // Insert renderable
            dstGroup->second.insert(dstGroup->second.end(), srcGroup.second.begin(), srcGroup.second.end() );
        }
    }
}

