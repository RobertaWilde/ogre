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
#include "OgreWhiteBalance.h"
#include "OgreMatrix3.h"

namespace Ogre {

    namespace {
        // sRGB / Rec.709 RGB -> CIE XYZ (D65 reference white, Y in [0, 1])
        const Matrix3 SRGB_TO_XYZ(
            0.4124564f, 0.3575761f, 0.1804375f,
            0.2126729f, 0.7151522f, 0.0721750f,
            0.0193339f, 0.1191920f, 0.9503041f);

        // Bradford cone response matrix
        const Matrix3 BRADFORD(
            0.8951000f, 0.2664000f, -0.1614000f,
           -0.7502000f, 1.7135000f,  0.0367000f,
            0.0389000f, -0.0685000f, 1.0296000f);
    }

    float WhiteBalance::sRGBToLinear(float value)
    {
        return value <= 0.04045f ? value / 12.92f
                                 : powf((value + 0.055f) / 1.055f, 2.4f);
    }

    float WhiteBalance::linearToSRGB(float value)
    {
        return value <= 0.0031308f ? value * 12.92f
                                   : 1.055f * powf(value, 1.0f / 2.4f) - 0.055f;
    }

    float WhiteBalance::luminance(float r, float g, float b)
    {
        return 0.2126729f * r + 0.7151522f * g + 0.0721750f * b;
    }

    Matrix3 WhiteBalance::getChromaticAdaptation(const ColourValue& sourceWhite,
                                                  const ColourValue& targetWhite)
    {
        Vector3 sourceLinear(sRGBToLinear(sourceWhite.r),
                             sRGBToLinear(sourceWhite.g),
                             sRGBToLinear(sourceWhite.b));
        Vector3 targetLinear(sRGBToLinear(targetWhite.r),
                             sRGBToLinear(targetWhite.g),
                             sRGBToLinear(targetWhite.b));

        Vector3 sourceCone = BRADFORD * (SRGB_TO_XYZ * sourceLinear);
        Vector3 targetCone = BRADFORD * (SRGB_TO_XYZ * targetLinear);

        // Von Kries diagonal scaling between the two cone responses
        Matrix3 vonKries(
            targetCone.x / sourceCone.x, 0.0f, 0.0f,
            0.0f, targetCone.y / sourceCone.y, 0.0f,
            0.0f, 0.0f, targetCone.z / sourceCone.z);

        return SRGB_TO_XYZ.Inverse() * BRADFORD.Inverse() * vonKries *
               BRADFORD * SRGB_TO_XYZ;
    }

    ColourValue WhiteBalance::adaptColour(const ColourValue& lightColour,
                                          const ColourValue& referenceWhite)
    {
        if (lightColour.r <= 0.0f && lightColour.g <= 0.0f && lightColour.b <= 0.0f)
            return lightColour;

        Vector3 linear(sRGBToLinear(lightColour.r),
                       sRGBToLinear(lightColour.g),
                       sRGBToLinear(lightColour.b));

        float originalLuminance = luminance(linear.x, linear.y, linear.z);

        // The light colour itself is the white point of its own illuminant
        Vector3 adapted = getChromaticAdaptation(lightColour, referenceWhite) * linear;

        float adaptedLuminance = luminance(adapted.x, adapted.y, adapted.z);
        if (adaptedLuminance > 0.0f)
            adapted *= originalLuminance / adaptedLuminance;

        return ColourValue(linearToSRGB(adapted.x),
                           linearToSRGB(adapted.y),
                           linearToSRGB(adapted.z),
                           lightColour.a);
    }
}
