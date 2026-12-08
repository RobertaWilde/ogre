/*
-----------------------------------------------------------------------------
This source file is part of OGRE
    (Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org/

Copyright (c) 2000-2026 Torus Knot Software Ltd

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

#include "OgreLightmapCodec.h"

#include "OgreBitwise.h"
#include "OgreException.h"
#include "OgrePixelFormat.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace Ogre
{

    LightmapQualityMetrics::LightmapQualityMetrics()
        : maxRelativeError(0.0)
        , meanRelativeError(0.0)
        , maxAbsoluteNormError(0.0)
        , rmseNorm(0.0)
        , psnrDb(0.0)
        , clippedWhitePixels(0)
        , crushedBlackPixels(0)
        , bandingMaxRunFraction(0.0)
        , bandingStallFraction(0.0)
        , encodeMs(0.0)
    {
    }

    LightmapContentProfile::LightmapContentProfile()
        : peak(0.0f)
        , darkestPositive(std::numeric_limits<float>::infinity())
        , maxChannelRatio(1.0f)
        , finite(true)
    {
    }

    //---------------------------------------------------------------------
    PixelFormat LightmapCodec::getOgreFormat(LightmapStorage storage)
    {
        switch (storage)
        {
        case LightmapStorage::LegacyRgb8:
            return PF_R8G8B8;
        case LightmapStorage::NaiveRgb565:
            return PF_R5G6B5;
        case LightmapStorage::HdrHalf16:
            return PF_FLOAT16_RGB;
        case LightmapStorage::HdrR11G11B10:
            return PF_R11G11B10_FLOAT;
        case LightmapStorage::AdaptiveHdr8:
            return PF_A8R8G8B8;
        case LightmapStorage::HdrFloat32:
            return PF_FLOAT32_RGB;
        case LightmapStorage::NumFormats:
        default:
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS, "Unknown lightmap storage format",
                        "LightmapCodec::getOgreFormat");
            return PF_UNKNOWN;
        }
    }

    //---------------------------------------------------------------------
    const char* LightmapCodec::getName(LightmapStorage storage)
    {
        switch (storage)
        {
        case LightmapStorage::LegacyRgb8:     return "LegacyRgb8 (clamp)";
        case LightmapStorage::NaiveRgb565:    return "NaiveRgb565 (coarse switch)";
        case LightmapStorage::HdrHalf16:      return "HdrHalf16 (PF_FLOAT16_RGB)";
        case LightmapStorage::HdrR11G11B10:   return "HdrR11G11B10 (packed float)";
        case LightmapStorage::AdaptiveHdr8:   return "AdaptiveHdr8 (RGBE exponent+dither)";
        case LightmapStorage::HdrFloat32:     return "HdrFloat32 (PF_FLOAT32_RGB)";
        default:                              return "Unknown";
        }
    }

    //---------------------------------------------------------------------
    float LightmapCodec::bayer4x4(uint32 x, uint32 y)
    {
        static const uint8 matrix[4][4] = {
            { 0,  8,  2, 10},
            {12,  4, 14,  6},
            { 3, 11,  1,  9},
            {15,  7, 13,  5}
        };
        return (static_cast<float>(matrix[y & 3u][x & 3u]) + 0.5f) / 16.0f;
    }

    //---------------------------------------------------------------------
    static inline float clamp01(float value)
    {
        return std::max(0.0f, std::min(1.0f, value));
    }

    static inline uint8 quantizeFixed(float value, uint32 bits, bool dither,
                                     uint32 x, uint32 y)
    {
        const float maximum = static_cast<float>((1u << bits) - 1u);
        float coordinate = clamp01(value) * maximum;
        const float threshold = dither ? LightmapCodec::bayer4x4(x, y) : 0.5f;
        int code = static_cast<int>(std::floor(coordinate + threshold));
        code = std::max(0, std::min(static_cast<int>(maximum), code));
        return static_cast<uint8>(code);
    }

    // 11/11/10 packed unsigned float helpers (independent 5-bit exponent per channel).
    static uint32 packPackedFloat(float value, uint32 mantissaBits)
    {
        if (!(value > 0.0f))
            return 0;

        uint32 bits;
        std::memcpy(&bits, &value, sizeof(bits));

        const int exponent32 = static_cast<int>((bits >> 23) & 0xffu) - 127;
        const uint32 mantissa32 = bits & 0x007fffffu;
        const uint32 significand = mantissa32 | 0x00800000u; // 24-bit with implicit one

        if (exponent32 <= -15)
        {
            // Target denormal: code * 2^(-14-mantissaBits).
            const float quantum = std::ldexp(1.0f, -14 - static_cast<int>(mantissaBits));
            uint32 code = static_cast<uint32>(std::floor(value / quantum + 0.5f));
            const uint32 mantissaMax = (1u << mantissaBits) - 1u;
            if (code >= (1u << mantissaBits))
                return (1u << mantissaBits) | (code & mantissaMax); // rounded into normal range
            return code & mantissaMax;
        }

        int exponent5 = exponent32 + 15;
        exponent5 = std::max(1, std::min(30, exponent5));

        const uint32 shift = 23u - mantissaBits;
        uint32 mantissa = (significand + (1u << (shift - 1u))) >> shift; // round to nearest
        if (mantissa >= (1u << (mantissaBits + 1u)))
        {
            mantissa >>= 1;
            exponent5 = std::min(30, exponent5 + 1);
        }
        const uint32 mantissaField = mantissa & ((1u << mantissaBits) - 1u);
        return (static_cast<uint32>(exponent5) << mantissaBits) | mantissaField;
    }

    static float unpackPackedFloat(uint32 field, uint32 mantissaBits)
    {
        const uint32 mantissaMask = (1u << mantissaBits) - 1u;
        const uint32 mantissa = field & mantissaMask;
        const uint32 exponent5 = (field >> mantissaBits) & 0x1fu;

        if (exponent5 == 0)
        {
            if (mantissa == 0)
                return 0.0f;
            return std::ldexp(static_cast<float>(mantissa),
                              -14 - static_cast<int>(mantissaBits));
        }
        if (exponent5 == 31)
            return std::numeric_limits<float>::infinity();

        const float significand =
            1.0f + static_cast<float>(mantissa) / static_cast<float>(1u << mantissaBits);
        return std::ldexp(significand, static_cast<int>(exponent5) - 15);
    }

    // HDR8 RGBE-style encoder: 8-bit mantissa per channel, shared per-pixel
    // exponent stored in alpha. Bin top S = 2^(floor(log2(max))+1).
    static float bayer8Threshold(uint32 x, uint32 y)
    {
        static const uint8 matrix[8][8] = {
            { 0, 32,  8, 40,  2, 34, 10, 42},
            {48, 16, 56, 24, 50, 18, 58, 26},
            {12, 44,  4, 36, 14, 46,  6, 38},
            {60, 28, 52, 20, 62, 30, 54, 22},
            { 3, 35, 11, 43,  1, 33,  9, 41},
            {51, 19, 59, 27, 49, 17, 57, 25},
            {15, 47,  7, 39, 13, 45,  5, 37},
            {63, 31, 55, 23, 61, 29, 53, 21}
        };
        return (static_cast<float>(matrix[y & 7u][x & 7u]) + 0.5f) / 64.0f;
    }

    static int floorLog2Fast(float value)
    {
        uint32 bits;
        std::memcpy(&bits, &value, sizeof(bits));
        const uint32 exponentField = (bits >> 23) & 0xffu;
        if (exponentField != 0u)
            return static_cast<int>(exponentField) - 127; // normal float
        // Rare subnormal path.
        return static_cast<int>(std::floor(std::log2(value)));
    }

    static uint32 encodeHdr8Pixel(float r, float g, float b, bool dither, uint32 x, uint32 y)
    {
        const float maximum = std::max(r, std::max(g, b));
        if (!(maximum > 0.0f))
            return 0;

        const int floorLog2 = floorLog2Fast(maximum);
        int exponentByte = floorLog2 + 128;
        exponentByte = std::max(1, std::min(255, exponentByte));

        const float scale = std::ldexp(1.0f, exponentByte - 127); // S = 2^(floorLog2+1)
        const float mantissaScale = 255.0f / scale;

        const float threshold = dither ? bayer8Threshold(x, y) : 0.5f;
        auto mantissaByte = [&](float value) -> uint8
        {
            float coordinate = value * mantissaScale;
            int code = static_cast<int>(std::floor(coordinate + threshold));
            code = std::max(0, std::min(255, code));
            return static_cast<uint8>(code);
        };

        const uint8 mr = mantissaByte(r);
        const uint8 mg = mantissaByte(g);
        const uint8 mb = mantissaByte(b);
        return (static_cast<uint32>(exponentByte) << 24) |
               (static_cast<uint32>(mr) << 16) |
               (static_cast<uint32>(mg) << 8) |
               static_cast<uint32>(mb);
    }

    static void decodeHdr8Pixel(uint32 word, float& r, float& g, float& b)
    {
        const int exponentByte = static_cast<int>((word >> 24) & 0xffu);
        const uint8 mr = static_cast<uint8>((word >> 16) & 0xffu);
        const uint8 mg = static_cast<uint8>((word >> 8) & 0xffu);
        const uint8 mb = static_cast<uint8>(word & 0xffu);

        if (exponentByte == 0)
        {
            r = g = b = 0.0f;
            return;
        }

        const int exponent = exponentByte - 127;
        r = std::ldexp(static_cast<float>(mr) / 255.0f, exponent);
        g = std::ldexp(static_cast<float>(mg) / 255.0f, exponent);
        b = std::ldexp(static_cast<float>(mb) / 255.0f, exponent);
    }

    //---------------------------------------------------------------------
    void LightmapCodec::encode(const PixelBox& source, const PixelBox& destination,
                              LightmapStorage storage, bool dither)
    {
        if (source.format != PF_FLOAT32_RGB)
        {
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::encode requires a PF_FLOAT32_RGB source box",
                        "LightmapCodec::encode");
        }
        if (destination.format != getOgreFormat(storage))
        {
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::encode destination format does not match storage",
                        "LightmapCodec::encode");
        }

        const uint32 width = source.getWidth();
        const uint32 height = source.getHeight();
        if (destination.getWidth() != width || destination.getHeight() != height)
        {
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::encode source and destination dimensions differ",
                        "LightmapCodec::encode");
        }

        const float* sourcePixels = reinterpret_cast<const float*>(source.data);

        if (storage == LightmapStorage::HdrHalf16 || storage == LightmapStorage::HdrFloat32)
        {
            // Use the engine's own pixel conversion path for native float formats.
            PixelUtil::bulkPixelConversion(source, destination);
            return;
        }

        for (uint32 row = 0; row < height; ++row)
        {
            for (uint32 column = 0; column < width; ++column)
            {
                const size_t sourceOffset =
                    (static_cast<size_t>(row) * source.rowPitch + column) * 3u;
                const float r = sourcePixels[sourceOffset + 0];
                const float g = sourcePixels[sourceOffset + 1];
                const float b = sourcePixels[sourceOffset + 2];

                if (!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b))
                {
                    OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                                "LightmapCodec::encode received a non-finite light value",
                                "LightmapCodec::encode");
                }

                switch (storage)
                {
                case LightmapStorage::LegacyRgb8:
                {
                    uint8* destinationPixels = reinterpret_cast<uint8*>(destination.data);
                    const size_t offset =
                        (static_cast<size_t>(row) * destination.rowPitch + column) * 3u;
                    destinationPixels[offset + 0] = quantizeFixed(r, 8, false, column, row);
                    destinationPixels[offset + 1] = quantizeFixed(g, 8, false, column, row);
                    destinationPixels[offset + 2] = quantizeFixed(b, 8, false, column, row);
                    break;
                }
                case LightmapStorage::NaiveRgb565:
                {
                    uint16* destinationPixels = reinterpret_cast<uint16*>(destination.data);
                    const size_t offset =
                        static_cast<size_t>(row) * destination.rowPitch + column;
                    const uint32 r5 = quantizeFixed(r, 5, false, column, row);
                    const uint32 g6 = quantizeFixed(g, 6, false, column, row);
                    const uint32 b5 = quantizeFixed(b, 5, false, column, row);
                    destinationPixels[offset] =
                        static_cast<uint16>((r5 << 11) | (g6 << 5) | b5);
                    break;
                }
                case LightmapStorage::HdrR11G11B10:
                {
                    uint32* destinationPixels = reinterpret_cast<uint32*>(destination.data);
                    const size_t offset =
                        static_cast<size_t>(row) * destination.rowPitch + column;
                    const uint32 packedR = packPackedFloat(r, 6);
                    const uint32 packedG = packPackedFloat(g, 6);
                    const uint32 packedB = packPackedFloat(b, 5);
                    destinationPixels[offset] =
                        (packedR & 0x7ffu) | ((packedG & 0x7ffu) << 11) |
                        ((packedB & 0x3ffu) << 22);
                    break;
                }
                case LightmapStorage::AdaptiveHdr8:
                {
                    uint32* destinationPixels = reinterpret_cast<uint32*>(destination.data);
                    const size_t offset =
                        static_cast<size_t>(row) * destination.rowPitch + column;
                    destinationPixels[offset] =
                        encodeHdr8Pixel(r, g, b, dither, column, row);
                    break;
                }
                default:
                    OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                                "Unsupported lightmap storage encoding",
                                "LightmapCodec::encode");
                }
            }
        }
    }

    //---------------------------------------------------------------------
    void LightmapCodec::decode(const PixelBox& source, const PixelBox& destinationFloat,
                              LightmapStorage storage)
    {
        if (destinationFloat.format != PF_FLOAT32_RGB)
        {
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::decode requires a PF_FLOAT32_RGB destination box",
                        "LightmapCodec::decode");
        }
        if (source.format != getOgreFormat(storage))
        {
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::decode source format does not match storage",
                        "LightmapCodec::decode");
        }

        const uint32 width = destinationFloat.getWidth();
        const uint32 height = destinationFloat.getHeight();
        float* destinationPixels = reinterpret_cast<float*>(destinationFloat.data);

        if (storage == LightmapStorage::HdrHalf16 || storage == LightmapStorage::HdrFloat32)
        {
            PixelUtil::bulkPixelConversion(source, destinationFloat);
            return;
        }

        for (uint32 row = 0; row < height; ++row)
        {
            for (uint32 column = 0; column < width; ++column)
            {
                const size_t destinationOffset =
                    (static_cast<size_t>(row) * destinationFloat.rowPitch + column) * 3u;
                float r = 0.0f;
                float g = 0.0f;
                float b = 0.0f;

                switch (storage)
                {
                case LightmapStorage::LegacyRgb8:
                {
                    const uint8* sourcePixels = reinterpret_cast<const uint8*>(source.data);
                    const size_t offset =
                        (static_cast<size_t>(row) * source.rowPitch + column) * 3u;
                    r = sourcePixels[offset + 0] / 255.0f;
                    g = sourcePixels[offset + 1] / 255.0f;
                    b = sourcePixels[offset + 2] / 255.0f;
                    break;
                }
                case LightmapStorage::NaiveRgb565:
                {
                    const uint16* sourcePixels = reinterpret_cast<const uint16*>(source.data);
                    const size_t offset =
                        static_cast<size_t>(row) * source.rowPitch + column;
                    const uint16 word = sourcePixels[offset];
                    r = static_cast<float>((word >> 11) & 0x1fu) / 31.0f;
                    g = static_cast<float>((word >> 5) & 0x3fu) / 63.0f;
                    b = static_cast<float>(word & 0x1fu) / 31.0f;
                    break;
                }
                case LightmapStorage::HdrR11G11B10:
                {
                    const uint32* sourcePixels = reinterpret_cast<const uint32*>(source.data);
                    const size_t offset =
                        static_cast<size_t>(row) * source.rowPitch + column;
                    const uint32 word = sourcePixels[offset];
                    r = unpackPackedFloat(word & 0x7ffu, 6);
                    g = unpackPackedFloat((word >> 11) & 0x7ffu, 6);
                    b = unpackPackedFloat((word >> 22) & 0x3ffu, 5);
                    break;
                }
                case LightmapStorage::AdaptiveHdr8:
                {
                    const uint32* sourcePixels = reinterpret_cast<const uint32*>(source.data);
                    const size_t offset =
                        static_cast<size_t>(row) * source.rowPitch + column;
                    decodeHdr8Pixel(sourcePixels[offset], r, g, b);
                    break;
                }
                default:
                    OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                                "Unsupported lightmap storage encoding",
                                "LightmapCodec::decode");
                }

                destinationPixels[destinationOffset + 0] = r;
                destinationPixels[destinationOffset + 1] = g;
                destinationPixels[destinationOffset + 2] = b;
            }
        }
    }

    //---------------------------------------------------------------------
    LightmapContentProfile LightmapCodec::profile(const PixelBox& floatRgb)
    {
        if (floatRgb.format != PF_FLOAT32_RGB)
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::profile requires a PF_FLOAT32_RGB box",
                        "LightmapCodec::profile");

        LightmapContentProfile result;
        const float* pixels = reinterpret_cast<const float*>(floatRgb.data);
        const uint32 width = floatRgb.getWidth();
        const uint32 height = floatRgb.getHeight();

        double peak = 0.0;
        float darkest = std::numeric_limits<float>::infinity();
        float worstRatio = 1.0f;

        for (uint32 row = 0; row < height; ++row)
        {
            for (uint32 column = 0; column < width; ++column)
            {
                const size_t offset =
                    (static_cast<size_t>(row) * floatRgb.rowPitch + column) * 3u;
                const float channels[3] = {pixels[offset], pixels[offset + 1],
                                            pixels[offset + 2]};

                float pixelMax = 0.0f;
                float pixelMinPositive = std::numeric_limits<float>::infinity();
                for (float value : channels)
                {
                    if (!std::isfinite(value))
                        result.finite = false;
                    const float magnitude = std::fabs(value);
                    peak = std::max(peak, static_cast<double>(magnitude));
                    pixelMax = std::max(pixelMax, magnitude);
                    if (value > 0.0f)
                        pixelMinPositive = std::min(pixelMinPositive, value);
                    if (value > 0.0f)
                        darkest = std::min(darkest, value);
                }
                if (pixelMinPositive != std::numeric_limits<float>::infinity() &&
                    pixelMinPositive > 0.0f)
                {
                    worstRatio = std::max(worstRatio, pixelMax / pixelMinPositive);
                }
            }
        }

        result.peak = static_cast<float>(peak);
        result.darkestPositive = darkest;
        result.maxChannelRatio = worstRatio;
        return result;
    }

    //---------------------------------------------------------------------
    LightmapStorage LightmapCodec::selectStorage(const LightmapContentProfile& profile,
                                                 double maxRelativeError)
    {
        (void)maxRelativeError; // The thresholds below are conservative; callers
                                // verify metrics and escalate when a gate fails.
        if (!profile.finite)
            return LightmapStorage::HdrFloat32;
        // Shared-exponent HDR8 keeps 8-bit mantissa precision per pixel; extreme
        // per-pixel channel ratios need an independent exponent per channel.
        if (profile.maxChannelRatio > 32.0f)
            return LightmapStorage::HdrR11G11B10;
        return LightmapStorage::AdaptiveHdr8;
    }

    //---------------------------------------------------------------------
    LightmapQualityMetrics LightmapCodec::measure(const PixelBox& reference,
                                                   const PixelBox& decoded,
                                                   LightmapStorage storage,
                                                   double encodeMs)
    {
        (void)storage;
        LightmapQualityMetrics metrics;
        metrics.encodeMs = encodeMs;

        if (reference.format != PF_FLOAT32_RGB || decoded.format != PF_FLOAT32_RGB)
        {
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::measure requires PF_FLOAT32_RGB boxes",
                        "LightmapCodec::measure");
        }

        const float* referencePixels = reinterpret_cast<const float*>(reference.data);
        const float* decodedPixels = reinterpret_cast<const float*>(decoded.data);
        const uint32 width = reference.getWidth();
        const uint32 height = reference.getHeight();
        const size_t sampleCount = static_cast<size_t>(width) * height * 3u;

        double peak = 0.0;
        double sumSquaredError = 0.0;
        double sumRelativeError = 0.0;
        double maxRelative = 0.0;
        size_t positiveSamples = 0;
        bool decodedFinite = true;

        for (uint32 row = 0; row < height; ++row)
        {
            for (uint32 column = 0; column < width; ++column)
            {
                const size_t offset =
                    (static_cast<size_t>(row) * reference.rowPitch + column) * 3u;
                bool pixelClipped = false;
                bool pixelCrushed = false;

                for (uint32 channel = 0; channel < 3u; ++channel)
                {
                    const float referenceValue = referencePixels[offset + channel];
                    const float decodedValue = decodedPixels[offset + channel];

                    peak = std::max(peak, static_cast<double>(std::fabs(referenceValue)));
                    if (!std::isfinite(decodedValue))
                        decodedFinite = false;

                    const double error = std::fabs(
                        static_cast<double>(decodedValue) - referenceValue);
                    sumSquaredError += error * error;

        const double denominator =
                        std::max(static_cast<double>(referenceValue), 1e-12);
                    const double relative = error / denominator;
                    maxRelative = std::max(maxRelative, relative);
                    sumRelativeError += relative;
                    if (referenceValue > 0.0f)
                        ++positiveSamples;

                    // Saturation is only meaningful for encodings whose top of
                    // range is a fixed low value (the legacy 8-bit paths clamp
                    // at 1.0). HDR encodings carry their own exponent.
                    bool saturatedAtLegacyTop =
                        (storage == LightmapStorage::LegacyRgb8 ||
                         storage == LightmapStorage::NaiveRgb565) &&
                        referenceValue > 1.0 + 1e-4 && decodedValue >= 1.0f - 1e-6;
                    bool saturatedAtPackedTop =
                        (storage == LightmapStorage::HdrR11G11B10 ||
                         storage == LightmapStorage::HdrHalf16) &&
                        std::isfinite(decodedValue) && decodedValue >= 65000.0f &&
                        referenceValue > 65000.0;
                    if (saturatedAtLegacyTop || saturatedAtPackedTop ||
                        (storage == LightmapStorage::HdrHalf16 &&
                         !std::isfinite(decodedValue)))
                        pixelClipped = true;
                    if (referenceValue > 0.0f && decodedValue == 0.0f)
                        pixelCrushed = true;
                }

                if (pixelClipped)
                    ++metrics.clippedWhitePixels;
                if (pixelCrushed)
                    ++metrics.crushedBlackPixels;
            }
        }

        metrics.maxRelativeError = decodedFinite ? maxRelative : std::numeric_limits<double>::infinity();
        metrics.meanRelativeError = sumRelativeError / static_cast<double>(sampleCount);
        metrics.rmseNorm = peak > 0.0
            ? std::sqrt(sumSquaredError / static_cast<double>(sampleCount)) / peak
            : 0.0;
        double maxAbsolute = 0.0;
        for (uint32 row = 0; row < height; ++row)
        {
            for (uint32 column = 0; column < width; ++column)
            {
                const size_t offset =
                    (static_cast<size_t>(row) * reference.rowPitch + column) * 3u;
                for (uint32 channel = 0; channel < 3u; ++channel)
                {
                    const double error = std::fabs(
                        static_cast<double>(decodedPixels[offset + channel]) -
                        referencePixels[offset + channel]);
                    maxAbsolute = std::max(maxAbsolute, error);
                }
            }
        }
        metrics.maxAbsoluteNormError = peak > 0.0 ? maxAbsolute / peak : 0.0;
        metrics.psnrDb = metrics.rmseNorm > 0.0 && std::isfinite(metrics.rmseNorm)
            ? 20.0 * std::log10(1.0 / metrics.rmseNorm)
            : (decodedFinite ? 999.0 : -std::numeric_limits<double>::infinity());

        measureBanding(decoded, metrics.bandingMaxRunFraction,
                       metrics.bandingStallFraction);
        (void)positiveSamples;
        return metrics;
    }

    //---------------------------------------------------------------------
    void LightmapCodec::measureBanding(const PixelBox& decodedFloat,
                                       double& maxRunFraction,
                                       double& stallFraction)
    {
        maxRunFraction = 0.0;
        stallFraction = 0.0;
        if (decodedFloat.format != PF_FLOAT32_RGB)
            OGRE_EXCEPT(Exception::ERR_INVALIDPARAMS,
                        "LightmapCodec::measureBanding requires a PF_FLOAT32_RGB box",
                        "LightmapCodec::measureBanding");

        const uint32 width = decodedFloat.getWidth();
        const uint32 height = decodedFloat.getHeight();
        if (width < 4 || height < 4)
            return;

        const float* pixels = reinterpret_cast<const float*>(decodedFloat.data);
        const uint32 inspectedRows[3] = {height / 4u, height / 2u, (height * 3u) / 4u};

        double worstRun = 0.0;
        double totalStalls = 0.0;
        double totalAdjacent = 0.0;

        for (uint32 row : inspectedRows)
        {
            std::vector<float> luminance(width);
            for (uint32 column = 0; column < width; ++column)
            {
                const size_t offset =
                    (static_cast<size_t>(row) * decodedFloat.rowPitch + column) * 3u;
                luminance[column] = 0.2126f * pixels[offset + 0] +
                                    0.7152f * pixels[offset + 1] +
                                    0.0722f * pixels[offset + 2];
            }

            uint32 runLength = 1;
            for (uint32 column = 1; column < width; ++column)
            {
                if (luminance[column] == luminance[column - 1])
                {
                    ++runLength;
                    ++totalStalls;
                }
                else
                {
                    worstRun = std::max(worstRun, static_cast<double>(runLength));
                    runLength = 1;
                }
                ++totalAdjacent;
            }
            worstRun = std::max(worstRun, static_cast<double>(runLength));
        }

        maxRunFraction = worstRun / static_cast<double>(width);
        stallFraction = totalAdjacent > 0.0 ? totalStalls / totalAdjacent : 0.0;
    }

}
