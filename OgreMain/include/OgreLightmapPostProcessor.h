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
#ifndef OGRE_LIGHTMAP_POST_PROCESSOR_H
#define OGRE_LIGHTMAP_POST_PROCESSOR_H

#include "OgrePrerequisites.h"
#include "OgreImage.h"
#include "OgreVector.h"
#include <map>
#include <vector>

namespace Ogre
{
/** A UV triangle belonging to one lightmap island.
    @remarks islandId must be > 0. UVs are in the usual [0, 1] texture space;
    coordinates outside that range are clamped to the texture border instead
    of wrapping.
*/
struct LightmapUVTriangle
{
    Vector2 uv[3];
    uint32 islandId;
};

/** Island id map over the lightmap texels. 0 means background (no island). */
struct LightmapIslandMap
{
    uint32 width = 0;
    uint32 height = 0;
    std::vector<uint32> islandIds;
    /// islandId -> texels that island lost to a previously rasterised island
    /// because of overlapping UVs
    std::map<uint32, uint32> overlapTexels;
};

/** One dilated (filled) background texel and where its colour came from. */
struct LightmapFillSource
{
    uint16 x = 0, y = 0;             ///< filled boundary texel
    uint16 sourceX = 0, sourceY = 0; ///< island texel the colour was copied from
    uint16 distance = 0;             ///< dilation distance in texels from the island edge
};

/** Per-island row of the boundary table. */
struct LightmapIslandBoundary
{
    uint32 islandId = 0;
    /// boundary texels filled around this island, each with its fill source
    std::vector<LightmapFillSource> boundaryPixels;
    /// total length (in texel edges) of the island border where the colour
    /// jump to a neighbouring island exceeds the discontinuity threshold
    float discontinuityLength = 0;
    /// texels this island lost to UV overlap during rasterisation
    uint32 overlapTexels = 0;
    /// texels covered by the island itself
    uint32 interiorTexels = 0;
};

/** Island - boundary pixel - fill source - discontinuity length table,
    produced by the lightmap bake post-processing.
*/
struct LightmapBoundaryTable
{
    std::vector<LightmapIslandBoundary> islands;
    /// total number of background texels filled by the dilation
    uint32 filledTexels = 0;
    /// measured dilation (boundary fill) time. The performance budget for a
    /// 4096x4096 lightmap is 200 ms.
    double fillTimeMs = 0;
};

/** Post-processing for baked lightmaps.

    Fixes the bright seams that appear at UV island borders by dilating the
    island colours into the surrounding background (texel bleeding) and
    detects remaining colour discontinuities between adjacent islands.

    Usage:
    @code
    auto map = LightmapPostProcessor::buildIslandMap(size, size, triangles);
    auto table = LightmapPostProcessor::process(lightmap, map);
    @endcode
*/
class _OgreExport LightmapPostProcessor
{
public:
    struct Options
    {
        /// how far (in texels) island colours are spread into the background
        uint16 dilationRadius = 8;
        /// mean per-channel colour difference (0..1) above which a texel edge
        /// between two islands counts as a discontinuity
        float discontinuityThreshold = 16.f / 255.f;
    };

    /** Rasterise UV triangles into an island map.

        The first island covering a texel wins; further islands overlapping
        that texel are counted in LightmapIslandMap::overlapTexels. Triangles
        reaching past the texture border are clipped, UVs never wrap.
    */
    static LightmapIslandMap buildIslandMap(uint32 width, uint32 height,
                                            const std::vector<LightmapUVTriangle>& triangles);

    /** Run the bake post-processing: dilate island borders into the
        background and detect colour discontinuities between adjacent
        islands.

        @param lightmap the baked lightmap, modified in place
        @param map island map matching the lightmap dimensions
        @return the island - boundary pixel - fill source - discontinuity
            length table
    */
    static LightmapBoundaryTable process(Image& lightmap, const LightmapIslandMap& map,
                                         const Options& opts);

    /// @overload uses the default Options
    static LightmapBoundaryTable process(Image& lightmap, const LightmapIslandMap& map)
    {
        return process(lightmap, map, Options());
    }
};
} // namespace Ogre

#endif
