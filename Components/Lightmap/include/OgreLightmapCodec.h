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

#ifndef __Ogre_LightmapCodec_H__
#define __Ogre_LightmapCodec_H__

#include "OgreLightmapPrerequisites.h"
#include "OgrePixelFormat.h"

#include <cstddef>
#include <cstdint>

namespace Ogre
{
    /** \addtogroup Optional
    *  @{
    */
    /** \defgroup Lightmap Lightmap
    * HDR lightmap storage encoding with clipping and banding guarantees.
    *  @{
    */

    /** Storage encodings for baked lightmaps.

        The bake produces linear floating point RGB irradiance. The storage
        format decides how that HDR result is quantized into a texture.
    */
    enum class LightmapStorage : uint8
    {
        /** Direct 8-bit storage with a hard clamp at 1.0 (the legacy path).
            Values above 1 collapse to 255 (pure white overexposure); values
            below one 8-bit step collapse to black. */
        LegacyRgb8 = 0,
        /** Naive switch to a coarse 5/6/5 bit format after clamping to
            [0,1]. The large quantization steps produce visible colour blocks
            and banding in smooth gradients. */
        NaiveRgb565,
        /** Engine native half float RGB, stored as PF_FLOAT16_RGB and
            converted through PixelUtil. Per-channel exponent gives a wide
            range with roughly 0.1% relative precision. Ogre's half conversion
            flushes subnormals, so values below about 6e-5 are lost. */
        HdrHalf16,
        /** Packed 11/11/10 unsigned float (PF_R11G11B10_FLOAT) with an
            independent 5-bit exponent per channel. Round-to-nearest keeps the
            worst case relative error below 1.6%. */
        HdrR11G11B10,
        /** Compact HDR8 encoding stored in an RGBA8 texture. RGB hold 8-bit
            mantissas and alpha holds the per-pixel shared exponent (RGBE
            style). Ordered Bayer dithering breaks quantization contours.
            Every finite luminance level from about 1e-38 to 1e38 is reachable
            with under 1% relative error for luminance-dominant lightmaps. */
        AdaptiveHdr8,
        /** Full 32-bit float RGB (PF_FLOAT32_RGB), the lossless-ish fallback
            for extreme channel ratios or ranges. */
        HdrFloat32,
        NumFormats
    };

    /** Measured round-trip quality of a lightmap storage encoding. */
    struct _OgreLightmapExport LightmapQualityMetrics
    {
        /// Maximum per-channel relative error over pixels at or above the
        /// meaningful dark floor (1e-6 of the scene peak).
        double maxRelativeError;
        /// Mean per-channel relative error over the same gated samples.
        double meanRelativeError;
        /// Maximum absolute error divided by the reference peak, over all
        /// pixels and channels (catches crushed shadows).
        double maxAbsoluteNormError;
        /// Root mean square error divided by the reference peak.
        double rmseNorm;
        /// Peak signal to noise ratio in dB against the reference peak.
        double psnrDb;
        /// Pixels where the stored value sat at the format maximum while the
        /// reference was strictly brighter (overexposure / clipping).
        size_t clippedWhitePixels;
        /// Positive reference samples that decoded to exactly zero.
        size_t crushedBlackPixels;
        /// Longest constant-value run along smooth gradient rows divided by
        /// the row width (banding / colour block extent).
        double bandingMaxRunFraction;
        /// Fraction of adjacent samples on smooth gradient rows that decoded
        /// to the same value (quantization stalls).
        double bandingStallFraction;
        /// Time spent in the encode call, milliseconds.
        double encodeMs;

        LightmapQualityMetrics();
    };

    /** Statistics describing the dynamic range of a baked reference field. */
    struct _OgreLightmapExport LightmapContentProfile
    {
        /// Largest absolute channel value.
        float peak;
        /// Smallest strictly positive channel value.
        float darkestPositive;
        /// Largest per-pixel ratio between the brightest and dimmest positive
        /// channel (saturated colour stress).
        float maxChannelRatio;
        /// False when the field contains NaN or infinity.
        bool finite;

        LightmapContentProfile();
    };

    /** Stateless codec for HDR lightmap storage encodings.

        All methods operate on Ogre PixelBox instances so the encoded data
        lives in the same CPU image layout the engine uses for textures.
    */
    class _OgreLightmapExport LightmapCodec
    {
    public:
        /// Ogre pixel format used for a given storage encoding.
        static PixelFormat getOgreFormat(LightmapStorage storage);

        /// Human readable format name for reports.
        static const char* getName(LightmapStorage storage);

        /** Encode a linear floating point RGB reference box.

            @param source PixelBox with format PF_FLOAT32_RGB (data is float[3]).
            @param destination PixelBox whose format matches getOgreFormat().
                              Row pitch is expressed in pixels.
            @param storage Encoding to apply.
            @param dither Enable ordered Bayer dithering for quantizing encodings.
        */
        static void encode(const PixelBox& source, const PixelBox& destination,
                          LightmapStorage storage, bool dither);

        /** Decode a stored box back into a PF_FLOAT32_RGB destination box. */
        static void decode(const PixelBox& source, const PixelBox& destinationFloat,
                           LightmapStorage storage);

        /// Analyse a PF_FLOAT32_RGB reference field.
        static LightmapContentProfile profile(const PixelBox& floatRgb);

        /** Choose the cheapest encoding that can represent the profile within
            @p maxRelativeError. The AdaptiveHdr8 encoding is preferred for
            ordinary lightmaps; extreme colour ratios or ranges escalate to
            the packed float or full float formats. */
        static LightmapStorage selectStorage(const LightmapContentProfile& profile,
                                              double maxRelativeError = 0.02);

        /** Compute round-trip metrics between a PF_FLOAT32_RGB reference and
            a PF_FLOAT32_RGB decoded field. */
        static LightmapQualityMetrics measure(const PixelBox& reference,
                                               const PixelBox& decoded,
                                               LightmapStorage storage,
                                               double encodeMs = 0.0);

        /** Measure banding on a decoded PF_FLOAT32_RGB field by inspecting the
            middle horizontal rows, which carry the smooth test gradients. */
        static void measureBanding(const PixelBox& decodedFloat,
                                   double& maxRunFraction,
                                   double& stallFraction);

        /// 4x4 ordered Bayer threshold in [0, 1).
        static float bayer4x4(uint32 x, uint32 y);
    };
    /** @} */
    /** @} */
}

#endif
