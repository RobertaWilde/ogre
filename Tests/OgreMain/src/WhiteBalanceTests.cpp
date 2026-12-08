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

#include "OgreRoot.h"
#include "OgreLight.h"
#include "OgreWhiteBalance.h"
#include "OgreAutoParamDataSource.h"
#include "OgreSceneManager.h"
#include "OgreGpuProgramParams.h"

using namespace Ogre;

namespace
{
    // Largest relative deviation of the three RGB channels from their mean.
    float maxChannelDeviation(const ColourValue& c)
    {
        float mean = (c.r + c.g + c.b) / 3.0f;
        if (mean <= 0.0f)
            return 0.0f;

        float deviation = 0.0f;
        for (float channel : {c.r, c.g, c.b})
            deviation = std::max(deviation, std::abs(channel - mean) / mean);
        return deviation;
    }

    // Relative RGB mismatch between the response of the same white material
    // to two different lights.
    float materialResponseMismatch(const ColourValue& a, const ColourValue& b)
    {
        float mismatch = 0.0f;
        for (int channel = 0; channel < 3; ++channel)
        {
            float reference = std::max(a[channel], b[channel]);
            if (reference > 0.0f)
                mismatch = std::max(mismatch,
                                     std::abs(a[channel] - b[channel]) / reference);
        }
        return mismatch;
    }
}

TEST(WhiteBalance, AdaptsTintedLightToNeutralWhite)
{
    // warm sunlight and cool window light
    ColourValue warm(1.0f, 0.85f, 0.55f);
    ColourValue cool(0.55f, 0.75f, 1.0f);

    ColourValue neutralWarm = WhiteBalance::adaptColour(warm);
    ColourValue neutralCool = WhiteBalance::adaptColour(cool);

    // both lights collapse onto the same neutral chromaticity, well within 2%
    EXPECT_LT(maxChannelDeviation(neutralWarm), 0.02f);
    EXPECT_LT(maxChannelDeviation(neutralCool), 0.02f);

    // relative luminance (intensity) is preserved
    EXPECT_FLOAT_EQ(neutralWarm.r, neutralWarm.g);
    EXPECT_FLOAT_EQ(neutralCool.r, neutralCool.g);

    // black lights must stay black and never divide by zero
    ColourValue black = WhiteBalance::adaptColour(ColourValue::Black);
    EXPECT_EQ(black, ColourValue::Black);
}

TEST(WhiteBalance, DisabledByDefaultLeavesLightColoursUntouched)
{
    Light warm, cool;
    warm.setDiffuseColour(1.0f, 0.85f, 0.55f);
    cool.setDiffuseColour(0.55f, 0.75f, 1.0f);
    LightList lights{&warm, &cool};

    AutoParamDataSource source;
    source.setCurrentLightList(&lights);

    EXPECT_EQ(source.getLightDiffuseColour(0), warm.getDiffuseColour());
    EXPECT_EQ(source.getLightDiffuseColour(1), cool.getDiffuseColour());
}

TEST(WhiteBalance, SameMaterialConsistentAcrossDifferentLights)
{
    Light warm, cool;
    warm.setDiffuseColour(1.0f, 0.82f, 0.5f);
    cool.setDiffuseColour(0.5f, 0.72f, 1.0f);
    warm.setSpecularColour(warm.getDiffuseColour());
    cool.setSpecularColour(cool.getDiffuseColour());
    LightList lights{&warm, &cool};

    AutoParamDataSource source;
    source.setCurrentLightList(&lights);
    source.setWhiteBalanceEnabled(true);

    const ColourValue& first = source.getLightDiffuseColour(0);
    const ColourValue& second = source.getLightDiffuseColour(1);

    // response of an identical white material must share the same chromaticity:
    // remove the intensity difference and compare the channel balance
    auto normalised = [](const ColourValue& c) {
        ColourValue result = c;
        float mean = (result.r + result.g + result.b) / 3.0f;
        if (mean > 0.0f)
        {
            result.r /= mean;
            result.g /= mean;
            result.b /= mean;
        }
        return result;
    };
    EXPECT_LT(materialResponseMismatch(normalised(first), normalised(second)), 0.02f);

    // specular is corrected through the same path
    EXPECT_LT(maxChannelDeviation(source.getLightSpecularColour(0)), 0.02f);
    EXPECT_LT(maxChannelDeviation(source.getLightSpecularColour(1)), 0.02f);

    // power scaling keeps the neutral chromaticity
    EXPECT_LT(maxChannelDeviation(source.getLightDiffuseColourWithPower(0)), 0.02f);
}

TEST(WhiteBalance, TenLightsDoNotAccumulateColourCast)
{
    const size_t lightCount = 10;
    std::vector<ColourValue> tints;
    tints.reserve(lightCount);

    for (size_t i = 0; i < lightCount; ++i)
    {
        // alternate strongly warm and strongly cool tints
        if (i % 2 == 0)
            tints.emplace_back(1.0f, 0.7f, 0.35f);
        else
            tints.emplace_back(0.35f, 0.65f, 1.0f);
    }

    // directly sum the per-light adaptation, mirroring how a shader adds the
    // contribution of every overlapping light in a scene
    ColourValue accumulated(0.0f, 0.0f, 0.0f);
    for (const ColourValue& tint : tints)
        accumulated = accumulated + WhiteBalance::adaptColour(tint);

    // every adapted light is neutral, so a sum of ten cannot carry a cast
    EXPECT_LT(maxChannelDeviation(accumulated), 0.02f);

    // exercise the render parameter path with a full engine light list too
    std::vector<Light> lights(lightCount);
    LightList lightList;
    for (size_t i = 0; i < lightCount; ++i)
    {
        lights[i].setDiffuseColour(tints[i]);
        lights[i].setSpecularColour(tints[i]);
        lightList.push_back(&lights[i]);
    }

    AutoParamDataSource source;
    source.setCurrentLightList(&lightList);
    source.setWhiteBalanceEnabled(true);

    ColourValue channelAccumulated(0.0f, 0.0f, 0.0f);
    for (size_t i = 0; i < lightCount; ++i)
    {
        const ColourValue& adapted = source.getLightDiffuseColour(i);
        EXPECT_LT(maxChannelDeviation(adapted), 0.02f);
        channelAccumulated = channelAccumulated + adapted;
    }
    EXPECT_LT(maxChannelDeviation(channelAccumulated), 0.02f);

    // the packed array fast path used by bulk shaders stays neutral too
    const ColourValue* array =
        source.getLightDiffuseColourPowerScaledArray(lightCount);
    for (size_t i = 0; i < lightCount; ++i)
        EXPECT_LT(maxChannelDeviation(array[i]), 0.02f);
}

TEST(WhiteBalance, SceneManagerExposesConfiguration)
{
    Root root("");
    SceneManager* sceneManager = root.createSceneManager();

    EXPECT_FALSE(sceneManager->getWhiteBalanceEnabled());

    sceneManager->setWhiteBalanceEnabled(true);
    EXPECT_TRUE(sceneManager->getWhiteBalanceEnabled());

    ColourValue customWhite(0.95f, 1.0f, 1.05f);
    sceneManager->setWhiteBalanceReferenceWhite(customWhite);
    EXPECT_EQ(sceneManager->getWhiteBalanceReferenceWhite(), customWhite);

    sceneManager->setWhiteBalanceEnabled(false);
    EXPECT_FALSE(sceneManager->getWhiteBalanceEnabled());

    root.destroySceneManager(sceneManager);
}

TEST(WhiteBalance, RawColoursAndAutoConstantsUntouchedWhenDisabled)
{
    Light red, green;
    red.setDiffuseColour(ColourValue::Red);
    green.setDiffuseColour(ColourValue::Green);
    LightList lights{&red, &green};

    AutoParamDataSource source;
    source.setCurrentLightList(&lights);

    GpuSharedParameters params("lights");
    params.setUseLinearColours(true);
    params.addConstantDefinition("padding", GCT_FLOAT4);
    params.addConstantDefinition("colours", GCT_FLOAT4, 2);
    params.setAutoConstant("colours",
                           GpuProgramParameters::ACT_LIGHT_DIFFUSE_COLOUR_POWER_SCALED_ARRAY);
    params._updateAutoParams(&source);

    const float* colours =
        params.getFloatPointer(params.getConstantDefinition("colours").physicalIndex);
    EXPECT_EQ(Vector4f(colours), Vector4f(1, 0, 0, 1));
    EXPECT_EQ(Vector4f(colours + 4), Vector4f(0, 1, 0, 1));

    source.setWhiteBalanceEnabled(true);
    EXPECT_NE(source.getLightDiffuseColour(0), ColourValue::Red);

    // switching back restores the original light colours byte for byte
    source.setWhiteBalanceEnabled(false);
    EXPECT_EQ(source.getLightDiffuseColour(0), red.getDiffuseColour());
    EXPECT_EQ(source.getLightDiffuseColour(1), green.getDiffuseColour());
}

TEST(WhiteBalance, CacheTracksLightListAndReferenceChanges)
{
    Light warm, cool;
    warm.setDiffuseColour(1.0f, 0.7f, 0.3f);
    cool.setDiffuseColour(0.3f, 0.7f, 1.0f);
    LightList listWarm{&warm};
    LightList listCool{&cool};

    AutoParamDataSource source;
    source.setWhiteBalanceEnabled(true);

    source.setCurrentLightList(&listWarm);
    ColourValue fromWarm = source.getLightDiffuseColour(0);

    // swapping the light list must not serve the stale slot 0 cache entry
    source.setCurrentLightList(&listCool);
    EXPECT_EQ(source.getLightDiffuseColour(0),
              WhiteBalance::adaptColour(cool.getDiffuseColour()));

    // changing the reference white forces a recomputation
    ColourValue before = source.getLightDiffuseColour(0);
    source.setWhiteBalanceReferenceWhite(ColourValue(0.8f, 0.8f, 0.8f));
    ColourValue after = source.getLightDiffuseColour(0);
    EXPECT_NE(before, after);
    EXPECT_LT(maxChannelDeviation(after), 0.02f);
}
