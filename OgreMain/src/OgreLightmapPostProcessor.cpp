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
#include "OgreLightmapPostProcessor.h"
#include "OgreException.h"
#include "OgrePixelFormat.h"
#include "OgreTimer.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

namespace Ogre
{
namespace
{
    float edgeFunction(const Vector2& a, const Vector2& b, const Vector2& p)
    {
        return (p.x - a.x) * (b.y - a.y) - (p.y - a.y) * (b.x - a.x);
    }

    void rasteriseTriangle(const LightmapUVTriangle& tri, LightmapIslandMap& map)
    {
        const float w = float(map.width);
        const float h = float(map.height);
        Vector2 p[3] = {{tri.uv[0].x * w, tri.uv[0].y * h},
                        {tri.uv[1].x * w, tri.uv[1].y * h},
                        {tri.uv[2].x * w, tri.uv[2].y * h}};

        // bounding box in texel space, clamped to the texture border (no wrap)
        float minX = std::min(p[0].x, std::min(p[1].x, p[2].x));
        float minY = std::min(p[0].y, std::min(p[1].y, p[2].y));
        float maxX = std::max(p[0].x, std::max(p[1].x, p[2].x));
        float maxY = std::max(p[0].y, std::max(p[1].y, p[2].y));
        int x0 = std::max(0, int(std::floor(minX)));
        int y0 = std::max(0, int(std::floor(minY)));
        int x1 = std::min(int(map.width) - 1, int(std::ceil(maxX)));
        int y1 = std::min(int(map.height) - 1, int(std::ceil(maxY)));

        float area = edgeFunction(p[0], p[1], p[2]);
        if (area == 0)
            return;

        for (int y = y0; y <= y1; ++y)
        {
            for (int x = x0; x <= x1; ++x)
            {
                Vector2 c(x + 0.5f, y + 0.5f);
                float e0 = edgeFunction(p[1], p[2], c) / area;
                float e1 = edgeFunction(p[2], p[0], c) / area;
                float e2 = edgeFunction(p[0], p[1], c) / area;
                if (e0 < 0 || e1 < 0 || e2 < 0)
                    continue;

                uint32& dst = map.islandIds[size_t(y) * map.width + x];
                if (dst == 0)
                    dst = tri.islandId;
                else if (dst != tri.islandId)
                    map.overlapTexels[tri.islandId]++; // UV overlap: first island wins
            }
        }
    }

    float colourDelta(const uint8* a, const uint8* b)
    {
        int dr = std::abs(int(a[0]) - int(b[0]));
        int dg = std::abs(int(a[1]) - int(b[1]));
        int db = std::abs(int(a[2]) - int(b[2]));
        return (dr + dg + db) / (3.f * 255.f);
    }
} // namespace

LightmapIslandMap LightmapPostProcessor::buildIslandMap(
    uint32 width, uint32 height, const std::vector<LightmapUVTriangle>& triangles)
{
    LightmapIslandMap map;
    map.width = width;
    map.height = height;
    map.islandIds.assign(size_t(width) * height, 0);

    for (const auto& tri : triangles)
        rasteriseTriangle(tri, map);

    return map;
}

LightmapBoundaryTable LightmapPostProcessor::process(Image& lightmap, const LightmapIslandMap& map,
                                                     const Options& opts)
{
    OgreAssert(map.width == lightmap.getWidth() && map.height == lightmap.getHeight(),
               "island map dimensions must match the lightmap");
    OgreAssert(opts.dilationRadius < 4096, "dilation radius is limited to 4095 texels");
    OgreAssert(map.width <= 65535 && map.height <= 65535, "lightmap is too large");

    const uint32 width = map.width;
    const uint32 height = map.height;
    const size_t texelCount = size_t(width) * height;

    // work on a PF_BYTE_RGBA copy so any source format is supported
    PixelBox srcBox = lightmap.getPixelBox();
    std::vector<uint8> pixels(texelCount * 4);
    PixelBox workBox(width, height, 1, PF_BYTE_RGBA, pixels.data());
    PixelUtil::bulkPixelConversion(srcBox, workBox);
    uint32* pix32 = reinterpret_cast<uint32*>(pixels.data());

    // owner packs (dilation distance << 20) | (island table row + 1);
    // 0 means unclaimed background. Storing the dense row index instead of
    // the island id keeps the fill loop free of per-texel map lookups.
    const uint32 ROW_MASK = 0xFFFFF;
    std::vector<uint32> owner(texelCount, 0);
    // index of the island texel a texel takes its colour from (fill source)
    std::vector<uint32> fillSource(texelCount);
    std::vector<uint32> queue;
    queue.reserve(texelCount / 4);

    LightmapBoundaryTable table;
    std::unordered_map<uint32, uint32> rowOf; // island id -> table row

    Timer timer;

    // seed the BFS with the island texels bordering the background
    // (row-major: deterministic). Interior texels cannot claim anything and
    // are only counted.
    uint32 lastIslandId = 0;
    uint32 lastRow = 0;
    const uint32* ids = map.islandIds.data();
    size_t i = 0;
    for (uint32 y = 0; y < height; ++y)
    {
        for (uint32 x = 0; x < width; ++x, ++i)
        {
            const uint32 islandId = ids[i];
            if (islandId == 0)
                continue;

            uint32 row = lastRow;
            if (islandId != lastIslandId)
            {
                auto it = rowOf.find(islandId);
                if (it == rowOf.end())
                {
                    OgreAssert(table.islands.size() < ROW_MASK, "too many islands");
                    LightmapIslandBoundary boundary;
                    boundary.islandId = islandId;
                    auto ov = map.overlapTexels.find(islandId);
                    if (ov != map.overlapTexels.end())
                        boundary.overlapTexels = ov->second;
                    row = uint32(table.islands.size());
                    table.islands.push_back(std::move(boundary));
                    it = rowOf.emplace(islandId, row).first;
                }
                row = it->second;
                lastIslandId = islandId;
                lastRow = row;
            }

            owner[i] = row + 1;
            table.islands[row].interiorTexels++;

            if (x == 0 || x == width - 1 || y == 0 || y == height - 1 || ids[i - 1] == 0 ||
                ids[i + 1] == 0 || ids[i - width] == 0 || ids[i + width] == 0)
            {
                fillSource[i] = uint32(i);
                queue.push_back(uint32(i));
            }
        }
    }

    std::vector<uint32> fillCounts(table.islands.size(), 0);

    // multi-source BFS, ring by ring, up to the dilation radius. Background
    // texels are claimed by the nearest island; interior texels of other
    // islands are never touched. Coordinates are bounds-checked, so texels
    // at the texture edge are filled inwards only (no wrap-around).
    size_t head = 0;
    for (uint16 dist = 1; dist <= opts.dilationRadius && head < queue.size(); ++dist)
    {
        const uint32 packedDist = uint32(dist) << 20;
        const bool expand = dist < opts.dilationRadius;
        const size_t levelEnd = queue.size();
        for (; head < levelEnd; ++head)
        {
            const uint32 idx = queue[head];
            const uint32 x = idx % width;
            const uint32 y = idx / width;
            const uint32 srcIdx = fillSource[idx];
            const uint32 row = owner[idx] & ROW_MASK;

            auto claim = [&](uint32 nidx) {
                if (owner[nidx] != 0)
                    return; // island interior or already claimed
                owner[nidx] = packedDist | row;
                fillSource[nidx] = srcIdx;
                pix32[nidx] = pix32[srcIdx];
                fillCounts[row - 1]++;
                if (expand)
                    queue.push_back(nidx);
            };

            if (x > 0 && x < width - 1 && y > 0 && y < height - 1)
            {
                claim(idx - 1);
                claim(idx + 1);
                claim(idx - width);
                claim(idx + width);
            }
            else
            {
                static const int offsets[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                for (const auto& o : offsets)
                {
                    const int nx = int(x) + o[0];
                    const int ny = int(y) + o[1];
                    if (nx < 0 || ny < 0 || nx >= int(width) || ny >= int(height))
                        continue;
                    claim(uint32(ny) * width + uint32(nx));
                }
            }
        }
    }

    // collect the per-island boundary pixel records in one linear pass
    for (size_t r = 0; r < table.islands.size(); ++r)
    {
        table.islands[r].boundaryPixels.reserve(fillCounts[r]);
        table.filledTexels += fillCounts[r];
    }
    i = 0;
    for (uint32 y = 0; y < height; ++y)
    {
        for (uint32 x = 0; x < width; ++x, ++i)
        {
            const uint32 packed = owner[i];
            if (packed < (1u << 20)) // background or island interior
                continue;
            const uint32 srcIdx = fillSource[i];
            LightmapFillSource fill;
            fill.x = uint16(x);
            fill.y = uint16(y);
            fill.sourceX = uint16(srcIdx % width);
            fill.sourceY = uint16(srcIdx / width);
            fill.distance = uint16(packed >> 20);
            table.islands[(packed & ROW_MASK) - 1].boundaryPixels.push_back(fill);
        }
    }

    table.fillTimeMs = double(timer.getMilliseconds());

    // discontinuity detection: texel edges between different owners whose
    // colour jump exceeds the threshold, accumulated per island
    for (uint32 y = 0; y < height; ++y)
    {
        for (uint32 x = 0; x < width; ++x)
        {
            const size_t idx = size_t(y) * width + x;
            const uint32 a = owner[idx] & ROW_MASK;
            if (a == 0)
                continue;
            static const int dirs[2][2] = {{1, 0}, {0, 1}};
            for (const auto& d : dirs)
            {
                const int nx = int(x) + d[0];
                const int ny = int(y) + d[1];
                if (nx >= int(width) || ny >= int(height))
                    continue;
                const size_t nidx = size_t(ny) * width + uint32(nx);
                const uint32 b = owner[nidx] & ROW_MASK;
                if (b == 0 || b == a)
                    continue;
                if (colourDelta(&pixels[idx * 4], &pixels[nidx * 4]) <= opts.discontinuityThreshold)
                    continue;
                table.islands[a - 1].discontinuityLength += 1.f;
                table.islands[b - 1].discontinuityLength += 1.f;
            }
        }
    }

    // write the dilated colours back into the lightmap
    PixelUtil::bulkPixelConversion(workBox, srcBox);

    return table;
}
} // namespace Ogre
