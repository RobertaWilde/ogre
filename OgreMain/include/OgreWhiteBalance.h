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
#ifndef __WhiteBalance_H__
#define __WhiteBalance_H__

#include "OgrePrerequisites.h"
#include "OgreColourValue.h"
#include "OgreMatrix3.h"

namespace Ogre {
    /** \addtogroup Core
    *  @{
    */
    /** \addtogroup General
    *  @{
    */

    /** Performs chromatic adaptation so that light sources of different
        colour temperature share a common white point.

        Every light colour is treated as the white point of its own
        illuminant and is adapted onto a single reference white using the
        Von Kries model with the Bradford cone response transform. The
        relative luminance of the input is preserved, therefore the adapted
        colours only differ in intensity and never in chromaticity. Applying
        the adaptation independently per light means that combining any
        number of lights cannot accumulate a colour cast.
    */
    class _OgreExport WhiteBalance
    {
    public:
        /** Adapt a light colour onto the reference white point.
        @param lightColour
            The original, possibly tinted, light colour.
        @param referenceWhite
            The common white point all lights are normalised to. Pass
            ColourValue::White for the standard D65 sRGB white.
        @return
            A neutral colour with the same relative luminance as
            @p lightColour. Black inputs are returned unchanged.
        */
        static ColourValue adaptColour(const ColourValue& lightColour,
                                       const ColourValue& referenceWhite = ColourValue::White);

        /** Build the 3x3 matrix that maps linear sRGB colours illuminated by
            @p sourceWhite onto @p targetWhite.
        @par
            The returned matrix operates on linear (gamma removed) RGB and
            implements a Von Kries adaptation with the Bradford transform.
        */
        static Matrix3 getChromaticAdaptation(const ColourValue& sourceWhite,
                                              const ColourValue& targetWhite = ColourValue::White);

        /// Apply the sRGB OETF (linear -> gamma encoded).
        static float linearToSRGB(float value);

        /// Remove the sRGB OETF (gamma encoded -> linear).
        static float sRGBToLinear(float value);

    private:
        /// Relative luminance of a linear sRGB colour as defined by Rec. 709.
        static float luminance(float r, float g, float b);
    };

    /** @} */
    /** @} */
}

#endif
