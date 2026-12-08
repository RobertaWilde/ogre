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

#include "OgreLightmapPostProcessor.h"
#include "OgreTimer.h"

#include <cstring>

using namespace Ogre;

namespace
{
void setPixel(Image& img, uint32 x, uint32 y, uint8 r, uint8 g, uint8 b)
{
    uchar* p = img.getData() + (size_t(y) * img.getWidth() + x) * 4;
    p[0] = r;
    p[1] = g;
    p[2] = b;
    p[3] = 255;
}

void getPixel(const Image& img, uint32 x, uint32 y, uint8 out[3])
{
    const uchar* p = img.getData() + (size_t(y) * img.getWidth() + x) * 4;
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
}

LightmapIslandMap makeIslandMap(uint32 w, uint32 h,
                                const std::vector<std::pair<uint32, uint32>>& island1,
                                const std::vector<std::pair<uint32, uint32>>& island2 = {})
{
    LightmapIslandMap map;
    map.width = w;
    map.height = h;
    map.islandIds.assign(size_t(w) * h, 0);
    for (auto& p : island1)
        map.islandIds[size_t(p.second) * w + p.first] = 1;
    for (auto& p : island2)
        map.islandIds[size_t(p.second) * w + p.first] = 2;
    return map;
}

const LightmapIslandBoundary* findIsland(const LightmapBoundaryTable& table, uint32 islandId)
{
    for (auto& row : table.islands)
        if (row.islandId == islandId)
            return &row;
    return nullptr;
}
} // namespace

// a single texel island must still dilate outwards in all directions
TEST(LightmapPostProcessorTests, SinglePixelIsland)
{
    Image img;
    img.create(PF_BYTE_RGBA, 8, 8);
    std::memset(img.getData(), 0, 8 * 8 * 4);
    setPixel(img, 3, 3, 200, 10, 20);

    auto map = makeIslandMap(8, 8, {{3, 3}});
    LightmapPostProcessor::Options opts;
    opts.dilationRadius = 2;
    auto table = LightmapPostProcessor::process(img, map, opts);

    // 4-connected rings 1 and 2 around the seed: 4 + 8 texels
    EXPECT_EQ(table.filledTexels, 12u);

    uint8 px[3];
    getPixel(img, 3, 5, px); // distance 2 below the seed
    EXPECT_EQ(px[0], 200);
    EXPECT_EQ(px[1], 10);
    EXPECT_EQ(px[2], 20);

    getPixel(img, 3, 6, px); // distance 3: outside the dilation radius
    EXPECT_EQ(px[0], 0);

    getPixel(img, 5, 5, px); // diagonal distance 4: not reached
    EXPECT_EQ(px[0], 0);

    const auto* island = findIsland(table, 1);
    ASSERT_TRUE(island != nullptr);
    EXPECT_EQ(island->interiorTexels, 1u);
    ASSERT_EQ(island->boundaryPixels.size(), 12u);
    // every boundary texel of a single texel island is filled from that texel
    for (const auto& fill : island->boundaryPixels)
    {
        EXPECT_EQ(fill.sourceX, 3u);
        EXPECT_EQ(fill.sourceY, 3u);
        EXPECT_GE(fill.distance, 1);
        EXPECT_LE(fill.distance, 2);
    }
}

// two neighbouring islands: the fill frontiers meet between them, interior
// texels are never overwritten and the colour jump is reported
TEST(LightmapPostProcessorTests, AdjacentIslands)
{
    Image img;
    img.create(PF_BYTE_RGBA, 16, 8);
    std::memset(img.getData(), 0, 16 * 8 * 4);

    std::vector<std::pair<uint32, uint32>> col1, col2;
    for (uint32 y = 0; y < 8; ++y)
    {
        col1.emplace_back(2, y);
        col2.emplace_back(5, y);
        setPixel(img, 2, y, 255, 0, 0);
        setPixel(img, 5, y, 0, 0, 255);
    }

    auto map = makeIslandMap(16, 8, col1, col2);
    LightmapPostProcessor::Options opts;
    opts.dilationRadius = 4;
    auto table = LightmapPostProcessor::process(img, map, opts);

    uint8 px[3];
    getPixel(img, 3, 4, px); // claimed by island 1
    EXPECT_EQ(px[0], 255);
    EXPECT_EQ(px[2], 0);
    getPixel(img, 4, 4, px); // claimed by island 2
    EXPECT_EQ(px[0], 0);
    EXPECT_EQ(px[2], 255);

    // island interiors untouched
    getPixel(img, 2, 4, px);
    EXPECT_EQ(px[0], 255);
    getPixel(img, 5, 4, px);
    EXPECT_EQ(px[2], 255);

    // the frontier between x=3 and x=4 is a discontinuity along all 8 rows
    const auto* island1 = findIsland(table, 1);
    const auto* island2 = findIsland(table, 2);
    ASSERT_TRUE(island1 != nullptr);
    ASSERT_TRUE(island2 != nullptr);
    EXPECT_EQ(island1->discontinuityLength, 8.f);
    EXPECT_EQ(island2->discontinuityLength, 8.f);
}

// adjacent islands with matching colours must not be flagged
TEST(LightmapPostProcessorTests, NoDiscontinuityForSimilarColours)
{
    Image img;
    img.create(PF_BYTE_RGBA, 16, 8);
    std::memset(img.getData(), 0, 16 * 8 * 4);

    std::vector<std::pair<uint32, uint32>> col1, col2;
    for (uint32 y = 0; y < 8; ++y)
    {
        col1.emplace_back(2, y);
        col2.emplace_back(4, y);
        setPixel(img, 2, y, 100, 100, 100);
        setPixel(img, 4, y, 104, 100, 100);
    }

    auto map = makeIslandMap(16, 8, col1, col2);
    auto table = LightmapPostProcessor::process(img, map);

    const auto* island1 = findIsland(table, 1);
    ASSERT_TRUE(island1 != nullptr);
    EXPECT_EQ(island1->discontinuityLength, 0.f);
}

// overlapping UVs: the first island keeps the texels, the overlap is counted
TEST(LightmapPostProcessorTests, UVOverlap)
{
    LightmapUVTriangle left;
    left.uv[0] = Vector2(0, 0);
    left.uv[1] = Vector2(0.5f, 0);
    left.uv[2] = Vector2(0, 1);
    left.islandId = 1;

    LightmapUVTriangle everything;
    everything.uv[0] = Vector2(0, 0);
    everything.uv[1] = Vector2(1, 0);
    everything.uv[2] = Vector2(0, 1);
    everything.islandId = 2;

    auto map = LightmapPostProcessor::buildIslandMap(64, 64, {left, everything});

    // island 2 rasterised second: it lost the texels already owned by island 1
    auto it = map.overlapTexels.find(2);
    ASSERT_TRUE(it != map.overlapTexels.end());
    EXPECT_GT(it->second, 0u);

    // no texel assigned to island 2 inside island 1's area
    for (uint32 y = 0; y < 64; ++y)
        for (uint32 x = 0; x + y < 32; ++x)
            EXPECT_NE(map.islandIds[size_t(y) * 64 + x], 2u) << x << ", " << y;

    // the overlap is carried into the boundary table
    Image img;
    img.create(PF_BYTE_RGBA, 64, 64);
    std::memset(img.getData(), 128, 64 * 64 * 4);
    auto table = LightmapPostProcessor::process(img, map);
    const auto* island2 = findIsland(table, 2);
    ASSERT_TRUE(island2 != nullptr);
    EXPECT_EQ(island2->overlapTexels, it->second);
}

// islands at the texture border: dilation is clipped to the texture, never wraps
TEST(LightmapPostProcessorTests, TextureEdge)
{
    Image img;
    img.create(PF_BYTE_RGBA, 8, 8);
    std::memset(img.getData(), 0, 8 * 8 * 4);
    setPixel(img, 0, 0, 0, 255, 0);

    auto map = makeIslandMap(8, 8, {{0, 0}});
    LightmapPostProcessor::Options opts;
    opts.dilationRadius = 3;
    auto table = LightmapPostProcessor::process(img, map, opts);

    // rings clipped to the texture: 2 + 3 + 4 texels
    EXPECT_EQ(table.filledTexels, 9u);

    uint8 px[3];
    getPixel(img, 3, 0, px);
    EXPECT_EQ(px[1], 255);
    getPixel(img, 0, 3, px);
    EXPECT_EQ(px[1], 255);
    getPixel(img, 4, 0, px); // distance 4: not reached
    EXPECT_EQ(px[1], 0);

    // UVs reaching outside [0, 1] are clipped, not wrapped
    LightmapUVTriangle offEdge;
    offEdge.uv[0] = Vector2(-0.25f, -0.25f);
    offEdge.uv[1] = Vector2(0.5f, -0.25f);
    offEdge.uv[2] = Vector2(-0.25f, 0.5f);
    offEdge.islandId = 7;
    auto clipped = LightmapPostProcessor::buildIslandMap(8, 8, {offEdge});
    EXPECT_EQ(clipped.islandIds[0], 7u); // texel (0,0) covered
    EXPECT_EQ(clipped.islandIds[7], 0u); // nothing wrapped to the far edge
    EXPECT_EQ(clipped.islandIds[7 * 8], 0u);
}

// performance gate: boundary fill of a 4096x4096 lightmap within 200 ms
TEST(LightmapPostProcessorTests, Performance4096)
{
    const uint32 size = 4096;
    Image img;
    img.create(PF_BYTE_RGBA, size, size);
    std::memset(img.getData(), 0, size_t(size) * size * 4);

    LightmapIslandMap map;
    map.width = size;
    map.height = size;
    map.islandIds.assign(size_t(size) * size, 0);

    // 64x64 grid of 32x32 texel islands
    for (uint32 gy = 0; gy < 64; ++gy)
    {
        for (uint32 gx = 0; gx < 64; ++gx)
        {
            uint32 islandId = gy * 64 + gx + 1;
            for (uint32 y = 0; y < 32; ++y)
            {
                for (uint32 x = 0; x < 32; ++x)
                {
                    uint32 tx = gx * 64 + x;
                    uint32 ty = gy * 64 + y;
                    map.islandIds[size_t(ty) * size + tx] = islandId;
                    setPixel(img, tx, ty, uint8(gx * 4), uint8(gy * 4), 128);
                }
            }
        }
    }

    LightmapPostProcessor::Options opts;
    opts.dilationRadius = 8;

    Timer timer;
    auto table = LightmapPostProcessor::process(img, map, opts);
    double totalMs = double(timer.getMilliseconds());

    EXPECT_EQ(table.islands.size(), 64u * 64u);
    EXPECT_GT(table.filledTexels, 0u);
    printf("lightmap 4096x4096 boundary fill: %.1f ms (total post-process %.1f ms)\n",
           table.fillTimeMs, totalMs);
#if defined(NDEBUG)
    // the 200 ms budget covers the boundary fill; the total post-process
    // time is informational
    EXPECT_LE(table.fillTimeMs, 200.0);
#endif
}
