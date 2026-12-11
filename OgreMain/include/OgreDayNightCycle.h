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
#ifndef __DayNightCycle_H__
#define __DayNightCycle_H__

#include "OgrePrerequisites.h"
#include "OgreColourValue.h"
#include "OgreQuaternion.h"
#include "OgreVector.h"

#include <array>

namespace Ogre
{
    /** \addtogroup Core
    *  @{
    */
    /** \addtogroup General
    *  @{
    */

    enum DayNightPeriod : uint8
    {
        DNP_DAWN = 0,
        DNP_DAY,
        DNP_DUSK,
        DNP_NIGHT
    };

    /** Light state produced for one instant of the day. */
    struct _OgreExport DayNightCycleState
    {
        /// Diffuse colour of the scene's single key directional light.
        ColourValue keyDiffuse = ColourValue::Black;
        /// Specular colour of the scene's single key directional light.
        ColourValue keySpecular = ColourValue::Black;
        /// Scene ambient colour.
        ColourValue ambient = ColourValue::Black;
        /// Direction in which the key light travels (the Ogre light direction).
        Vector3 keyDirection = Vector3::NEGATIVE_UNIT_Y;
        /// Solar elevation in [-1, 1]; negative values are below the horizon.
        float solarElevation = -1.0f;
        /// Smooth day factor in [0, 1].
        float dayFactor = 0.0f;
        /// Smooth twilight factor in [0, 1], peaking at the horizon.
        float twilightFactor = 0.0f;
        /**
            Worst-case per-channel radiance of key diffuse + key specular +
            ambient. This is the quantity bounded by
            DayNightCycleConfig::maxTotalEnergy.
        */
        float totalEnergy = 0.0f;
        /// Normalised position in the cycle in [0, 1).
        double normalizedTime = 0.0;
        /// Time of day in hours in [0, 24).
        double hour = 0.0;
        DayNightPeriod period = DNP_NIGHT;
        /// False only when the key light contributes no diffuse energy.
        bool keyLightActive = false;
    };

    /** Art-direction and energy-budget settings for DayNightCycle. */
    struct _OgreExport DayNightCycleConfig
    {
        /// Duration of a complete day/night cycle.
        double cycleLengthSeconds = 24.0 * 60.0 * 60.0;
        /// Hour at which the sun crosses the horizon upwards.
        float sunriseHour = 6.0f;
        /// Hour at which the sun crosses the horizon downwards.
        float sunsetHour = 18.0f;
        /**
            Solar-elevation half width of the dawn/dusk transition. Larger
            values make sunrise and sunset longer and softer.
        */
        float twilightWidth = 0.12f;

        ColourValue dayKeyColour = ColourValue(1.0f, 0.96f, 0.90f, 1.0f);
        ColourValue twilightKeyColour = ColourValue(1.0f, 0.42f, 0.15f, 1.0f);
        ColourValue dayAmbientColour = ColourValue(0.18f, 0.20f, 0.24f, 1.0f);
        ColourValue twilightAmbientColour = ColourValue(0.09f, 0.045f, 0.025f, 1.0f);
        ColourValue nightAmbientColour = ColourValue(0.018f, 0.025f, 0.05f, 1.0f);

        /// Specular contribution as a fraction of key diffuse.
        float specularScale = 0.25f;
        /**
            Hard upper bound for key diffuse + key specular + ambient per
            channel. The complete state is scaled multiplicatively, so this
            never shifts hue or clips individual channels.
        */
        float maxTotalEnergy = 1.0f;
    };

    /** Stateless day/night lighting sampler with a smooth periodic profile.

        The sampler is the single source of truth for every lighting value.
        Each call is evaluated from a fixed, immutable phase table and never
        adds to the previously uploaded colours. Consequently:

        - sampling the same phase always returns the same state, including
          after any number of complete cycles;
        - a full cycle returns exactly to its start;
        - the state is independent of frame rate and frame count;
        - a frame costs one wrap, one table lookup and one interpolation, with
          no allocation, trigonometric call, locking or mutable global state.

        The key light is the caller's existing directional light. The component
        deliberately does not create a sun or moon light, so the number of
        lights and therefore the render-side lighting cost do not increase.
        Night is represented by a tinted ambient term instead of a second
        direct light.

        The output is normalised such that
        @code keyDiffuse + keySpecular + ambient <= maxTotalEnergy @endcode
        for every channel at every phase. This is a soft, multiplicative
        energy limit: it preserves hue and avoids the clipping that causes
        overexposure during sunrise and sunset.
    */
    class _OgreExport DayNightCycle
    {
    public:
        /// Number of samples in the immutable periodic lookup table.
        static constexpr uint32 PHASE_SAMPLE_COUNT = 512;

        explicit DayNightCycle(const DayNightCycleConfig& config = DayNightCycleConfig());

        const DayNightCycleConfig& getConfig() const { return mConfig; }
        /// Applies sanitised settings and rebuilds the immutable phase table.
        void setConfig(const DayNightCycleConfig& config);

        /**
            Samples the cycle at an absolute time measured from midnight.

            Time is wrapped internally, so 24 h, 48 h and 72 h return the
            same state as 0 h. Negative and non-finite inputs are sanitised.
        */
        DayNightCycleState sample(double secondsSinceMidnight) const;
        /// Samples using hours since midnight. 24 h is equivalent to 0 h.
        DayNightCycleState sampleHours(double hour) const;

        /// Returns the state at the controller's current time.
        DayNightCycleState getCurrentState() const;
        /// Sets the controller's current time without changing its energy.
        void setTimeOfDayHours(double hour);
        double getTimeOfDayHours() const;

        /**
            Advances the controller by @p deltaSeconds using compensated
            addition. Non-finite deltas are treated as zero. The phase is
            wrapped every update, so no brightness or time value can grow
            without bound.
        */
        void advance(double deltaSeconds);
        /// Resets the controller to @p hour (default: noon).
        void reset(double hour = 12.0);

        /// Advances, samples and applies the state in one call.
        DayNightCycleState update(double deltaSeconds);
        /// Applies an already sampled state to the attached scene and light.
        void apply(const DayNightCycleState& state);

        /**
            Binds a scene and an optional existing directional key light.

            The light should be attached to a dedicated SceneNode. Its original
            colours, direction, power scale and the scene's original ambient
            colour are restored by detach().
        */
        void attach(SceneManager* sceneManager, Light* keyLight = nullptr);
        /// Restores every value captured by attach().
        void detach();

        bool isAttached() const { return mSceneManager != nullptr || mKeyLight != nullptr; }

        /// True if a finite, positive configured cycle length is in use.
        bool hasValidConfig() const { return mConfigValid; }

        /// Sanitises settings without constructing a sampler.
        static DayNightCycleConfig sanitiseConfig(const DayNightCycleConfig& config,
                                                  bool* wasModified = nullptr);

    private:
        struct PhaseSample
        {
            ColourValue keyDiffuse;
            ColourValue keySpecular;
            ColourValue ambient;
            Vector3 keyDirection;
            float solarElevation;
            float dayFactor;
            float twilightFactor;
        };

        void buildPhaseTable();
        DayNightCycleState evaluateAnalytic(double hour) const;
        DayNightCycleState samplePhase(double phase, double hour) const;
        DayNightCycleState interpolate(const PhaseSample& from, const PhaseSample& to,
                                       float t, double phase, double hour) const;
        double wrapSeconds(double seconds) const;
        double wrapHours(double hours) const;

        DayNightCycleConfig mConfig;
        std::array<PhaseSample, PHASE_SAMPLE_COUNT> mPhaseTable;
        bool mConfigValid = true;

        double mTimeOfDaySeconds = 0.0;
        double mTimeCompensation = 0.0;

        SceneManager* mSceneManager = nullptr;
        Light* mKeyLight = nullptr;
        Node* mKeyLightNode = nullptr;
        bool mHasNodeOrientation = false;

        ColourValue mOriginalAmbient;
        ColourValue mOriginalKeyDiffuse;
        ColourValue mOriginalKeySpecular;
        Real mOriginalKeyPowerScale = 1.0f;
        Quaternion mOriginalKeyNodeOrientation;
    };

    /** @} */
    /** @} */
}

#endif
