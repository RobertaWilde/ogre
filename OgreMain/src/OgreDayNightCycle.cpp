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

#include "OgreDayNightCycle.h"

#include "OgreLight.h"
#include "OgreNode.h"
#include "OgreSceneManager.h"

#include <algorithm>
#include <cmath>

namespace Ogre
{
    constexpr uint32 DayNightCycle::PHASE_SAMPLE_COUNT;

    namespace
    {
        constexpr double kHoursPerDay = 24.0;
        constexpr double kSecondsPerDay = 24.0 * 60.0 * 60.0;
        constexpr double kPi = 3.14159265358979323846;
        constexpr float kColourLimit = 1.0e30f;
        constexpr double kMinimumDayFraction = 1.0 / (24.0 * 60.0);

        bool isFinite(double value)
        {
            return std::isfinite(value);
        }

        double clampDouble(double value, double minimum, double maximum)
        {
            return std::max(minimum, std::min(value, maximum));
        }

        float sanitiseChannel(float value)
        {
            if (!std::isfinite(value))
                return 0.0f;
            return static_cast<float>(clampDouble(value, 0.0, kColourLimit));
        }

        ColourValue sanitiseColour(const ColourValue& colour, bool& modified)
        {
            ColourValue result(sanitiseChannel(colour.r), sanitiseChannel(colour.g),
                               sanitiseChannel(colour.b), 1.0f);
            if (result.r != colour.r || result.g != colour.g || result.b != colour.b ||
                colour.a != 1.0f)
            {
                modified = true;
            }
            return result;
        }

        ColourValue lerpColour(const ColourValue& from, const ColourValue& to, float t)
        {
            return ColourValue(from.r + (to.r - from.r) * t,
                               from.g + (to.g - from.g) * t,
                               from.b + (to.b - from.b) * t, 1.0f);
        }

        ColourValue addColour(const ColourValue& a, const ColourValue& b)
        {
            return ColourValue(a.r + b.r, a.g + b.g, a.b + b.b, 1.0f);
        }

        ColourValue scaleColour(const ColourValue& colour, float scale)
        {
            return ColourValue(colour.r * scale, colour.g * scale, colour.b * scale, 1.0f);
        }

        float maximumChannel(const ColourValue& colour)
        {
            return std::max(colour.r, std::max(colour.g, colour.b));
        }

        double smoothStep(double minimum, double maximum, double value)
        {
            if (minimum == maximum)
                return value >= maximum ? 1.0 : 0.0;

            double t = clampDouble((value - minimum) / (maximum - minimum), 0.0, 1.0);
            return t * t * (3.0 - 2.0 * t);
        }

        DayNightPeriod classifyPeriodImpl(float solarElevation, float twilightWidth,
                                          bool ascending)
        {
            if (solarElevation > twilightWidth)
                return DNP_DAY;
            if (solarElevation < -twilightWidth)
                return DNP_NIGHT;
            return ascending ? DNP_DAWN : DNP_DUSK;
        }
    }

    DayNightCycle::DayNightCycle(const DayNightCycleConfig& config)
    {
        setConfig(config);
        reset();
    }

    DayNightCycleConfig DayNightCycle::sanitiseConfig(const DayNightCycleConfig& config,
                                                      bool* wasModified)
    {
        DayNightCycleConfig result = config;
        bool modified = false;

        if (!isFinite(result.cycleLengthSeconds) || result.cycleLengthSeconds <= 0.0)
        {
            result.cycleLengthSeconds = kSecondsPerDay;
            modified = true;
        }

        auto sanitiseHour = [&](float hour, float fallback) -> float
        {
            if (!std::isfinite(hour))
            {
                modified = true;
                return fallback;
            }

            double wrapped = std::fmod(static_cast<double>(hour), kHoursPerDay);
            if (wrapped < 0.0)
                wrapped += kHoursPerDay;
            if (wrapped != static_cast<double>(hour))
                modified = true;
            return static_cast<float>(wrapped);
        };

        result.sunriseHour = sanitiseHour(result.sunriseHour, 6.0f);
        result.sunsetHour = sanitiseHour(result.sunsetHour, 18.0f);

        double dayLength = static_cast<double>(result.sunsetHour) - result.sunriseHour;
        if (dayLength <= 0.0)
            dayLength += kHoursPerDay;

        if (dayLength < kMinimumDayFraction || dayLength > kHoursPerDay - kMinimumDayFraction)
        {
            result.sunriseHour = 6.0f;
            result.sunsetHour = 18.0f;
            modified = true;
        }

        if (!std::isfinite(result.twilightWidth) || result.twilightWidth <= 0.0f)
        {
            result.twilightWidth = 0.12f;
            modified = true;
        }
        else
        {
            const float clamped =
                static_cast<float>(clampDouble(result.twilightWidth, 1.0e-3, 0.95));
            if (clamped != result.twilightWidth)
            {
                result.twilightWidth = clamped;
                modified = true;
            }
        }

        result.dayKeyColour = sanitiseColour(result.dayKeyColour, modified);
        result.twilightKeyColour = sanitiseColour(result.twilightKeyColour, modified);
        result.dayAmbientColour = sanitiseColour(result.dayAmbientColour, modified);
        result.twilightAmbientColour =
            sanitiseColour(result.twilightAmbientColour, modified);
        result.nightAmbientColour = sanitiseColour(result.nightAmbientColour, modified);

        if (!std::isfinite(result.specularScale) || result.specularScale < 0.0f)
        {
            result.specularScale = 0.25f;
            modified = true;
        }
        else
        {
            const float clamped =
                static_cast<float>(clampDouble(result.specularScale, 0.0, 4.0));
            if (clamped != result.specularScale)
            {
                result.specularScale = clamped;
                modified = true;
            }
        }

        if (!std::isfinite(result.maxTotalEnergy) || result.maxTotalEnergy <= 0.0f)
        {
            result.maxTotalEnergy = 1.0f;
            modified = true;
        }
        else
        {
            const float clamped = static_cast<float>(
                clampDouble(result.maxTotalEnergy, 1.0e-6, kColourLimit));
            if (clamped != result.maxTotalEnergy)
            {
                result.maxTotalEnergy = clamped;
                modified = true;
            }
        }

        if (wasModified)
            *wasModified = modified;
        return result;
    }

    void DayNightCycle::setConfig(const DayNightCycleConfig& config)
    {
        double oldCycleLength = mConfig.cycleLengthSeconds;
        double oldNormalisedTime = 0.5;
        if (isFinite(oldCycleLength) && oldCycleLength > 0.0)
            oldNormalisedTime = mTimeOfDaySeconds / oldCycleLength;

        mConfig = sanitiseConfig(config);
        mConfigValid = isFinite(mConfig.cycleLengthSeconds) &&
                       mConfig.cycleLengthSeconds > 0.0;
        mTimeOfDaySeconds = wrapSeconds(oldNormalisedTime * mConfig.cycleLengthSeconds);
        mTimeCompensation = 0.0;
        buildPhaseTable();
    }

    double DayNightCycle::wrapSeconds(double seconds) const
    {
        if (!isFinite(seconds))
            return 0.0;
        if (seconds >= 0.0 && seconds < mConfig.cycleLengthSeconds)
            return seconds;

        double wrapped = std::fmod(seconds, mConfig.cycleLengthSeconds);
        if (wrapped < 0.0)
            wrapped += mConfig.cycleLengthSeconds;
        return wrapped;
    }

    double DayNightCycle::wrapHours(double hours) const
    {
        if (!isFinite(hours))
            return 0.0;
        if (hours >= 0.0 && hours < kHoursPerDay)
            return hours;

        double wrapped = std::fmod(hours, kHoursPerDay);
        if (wrapped < 0.0)
            wrapped += kHoursPerDay;
        return wrapped;
    }

    DayNightCycleState DayNightCycle::evaluateAnalytic(double hour) const
    {
        DayNightCycleState state;
        hour = wrapHours(hour);

        double dayLength =
            static_cast<double>(mConfig.sunsetHour) - static_cast<double>(mConfig.sunriseHour);
        if (dayLength <= 0.0)
            dayLength += kHoursPerDay;
        const double nightLength = kHoursPerDay - dayLength;

        double sinceSunrise = hour - static_cast<double>(mConfig.sunriseHour);
        if (sinceSunrise < 0.0)
            sinceSunrise += kHoursPerDay;

        double elevation;
        double theta;
        bool ascending;
        if (sinceSunrise < dayLength)
        {
            const double progress = sinceSunrise / dayLength;
            elevation = std::sin(kPi * progress);
            theta = kPi * progress;
            ascending = progress < 0.5;
        }
        else
        {
            const double progress =
                nightLength > 0.0 ? (sinceSunrise - dayLength) / nightLength : 0.0;
            elevation = -std::sin(kPi * progress);
            theta = kPi + kPi * progress;
            ascending = false;
        }

        const double dayFactor =
            smoothStep(-mConfig.twilightWidth, mConfig.twilightWidth, elevation);
        const double twilightFactor = 4.0 * dayFactor * (1.0 - dayFactor);

        const ColourValue keyTint =
            lerpColour(mConfig.dayKeyColour, mConfig.twilightKeyColour,
                       static_cast<float>(twilightFactor));
        const ColourValue keyDiffuse =
            scaleColour(keyTint, static_cast<float>(dayFactor));
        const ColourValue keySpecular = scaleColour(keyDiffuse, mConfig.specularScale);
        const ColourValue ambientBase =
            lerpColour(mConfig.nightAmbientColour, mConfig.dayAmbientColour,
                       static_cast<float>(dayFactor));
        const ColourValue ambient =
            addColour(ambientBase,
                      scaleColour(mConfig.twilightAmbientColour,
                                  static_cast<float>(twilightFactor)));

        ColourValue total = addColour(addColour(keyDiffuse, keySpecular), ambient);
        const double maximum =
            std::max(static_cast<double>(total.r),
                     std::max(static_cast<double>(total.g),
                              static_cast<double>(total.b)));
        double scale = 1.0;
        if (maximum > mConfig.maxTotalEnergy)
            scale = static_cast<double>(mConfig.maxTotalEnergy) / maximum;

        state.keyDiffuse = scaleColour(keyDiffuse, static_cast<float>(scale));
        state.keySpecular = scaleColour(keySpecular, static_cast<float>(scale));
        state.ambient = scaleColour(ambient, static_cast<float>(scale));
        state.keyDirection =
            Vector3(static_cast<Real>(-std::cos(theta)),
                    static_cast<Real>(-std::sin(theta)), Real(0)).normalisedCopy();
        state.solarElevation = static_cast<float>(elevation);
        state.dayFactor = static_cast<float>(dayFactor);
        state.twilightFactor = static_cast<float>(twilightFactor);

        total = addColour(addColour(state.keyDiffuse, state.keySpecular), state.ambient);
        state.totalEnergy = maximumChannel(total);
        state.normalizedTime = hour / kHoursPerDay;
        state.hour = hour;
        state.period = classifyPeriodImpl(state.solarElevation, mConfig.twilightWidth,
                                          ascending);
        state.keyLightActive = maximumChannel(state.keyDiffuse) > 0.0f;
        return state;
    }

    void DayNightCycle::buildPhaseTable()
    {
        for (uint32 i = 0; i < PHASE_SAMPLE_COUNT; ++i)
        {
            const double hour = kHoursPerDay * static_cast<double>(i) /
                                static_cast<double>(PHASE_SAMPLE_COUNT);
            const DayNightCycleState state = evaluateAnalytic(hour);
            PhaseSample& sample = mPhaseTable[i];
            sample.keyDiffuse = state.keyDiffuse;
            sample.keySpecular = state.keySpecular;
            sample.ambient = state.ambient;
            sample.keyDirection = state.keyDirection;
            sample.solarElevation = state.solarElevation;
            sample.dayFactor = state.dayFactor;
            sample.twilightFactor = state.twilightFactor;
        }
    }

    DayNightCycleState DayNightCycle::interpolate(const PhaseSample& from,
                                                   const PhaseSample& to, float t,
                                                   double phase, double hour) const
    {
        DayNightCycleState state;
        state.keyDiffuse = lerpColour(from.keyDiffuse, to.keyDiffuse, t);
        state.keySpecular = lerpColour(from.keySpecular, to.keySpecular, t);
        state.ambient = lerpColour(from.ambient, to.ambient, t);
        state.keyDirection =
            (from.keyDirection * (Real(1) - static_cast<Real>(t)) +
             to.keyDirection * static_cast<Real>(t))
                .normalisedCopy();
        state.solarElevation =
            from.solarElevation + (to.solarElevation - from.solarElevation) * t;
        state.dayFactor = from.dayFactor + (to.dayFactor - from.dayFactor) * t;
        state.twilightFactor =
            from.twilightFactor + (to.twilightFactor - from.twilightFactor) * t;

        const ColourValue total =
            addColour(addColour(state.keyDiffuse, state.keySpecular), state.ambient);
        state.totalEnergy = maximumChannel(total);
        state.normalizedTime = phase;
        state.hour = hour;
        state.period = classifyPeriodImpl(state.solarElevation, mConfig.twilightWidth,
                                          state.keyDirection.x <= Real(0));
        state.keyLightActive = maximumChannel(state.keyDiffuse) > 0.0f;
        return state;
    }

    DayNightCycleState DayNightCycle::samplePhase(double phase, double hour) const
    {
        const double tablePosition = phase * static_cast<double>(PHASE_SAMPLE_COUNT);
        uint32 index = static_cast<uint32>(tablePosition);
        if (index >= PHASE_SAMPLE_COUNT)
            index = PHASE_SAMPLE_COUNT - 1;
        const float fraction =
            static_cast<float>(tablePosition - static_cast<double>(index));
        const uint32 next = (index + 1) % PHASE_SAMPLE_COUNT;
        return interpolate(mPhaseTable[index], mPhaseTable[next], fraction, phase, hour);
    }

    DayNightCycleState DayNightCycle::sample(double secondsSinceMidnight) const
    {
        const double wrapped = wrapSeconds(secondsSinceMidnight);
        const double phase = wrapped / mConfig.cycleLengthSeconds;
        return samplePhase(phase, phase * kHoursPerDay);
    }

    DayNightCycleState DayNightCycle::sampleHours(double hour) const
    {
        const double wrapped = wrapHours(hour);
        return samplePhase(wrapped / kHoursPerDay, wrapped);
    }

    DayNightCycleState DayNightCycle::getCurrentState() const
    {
        return sample(mTimeOfDaySeconds);
    }

    void DayNightCycle::setTimeOfDayHours(double hour)
    {
        const double wrapped = wrapHours(hour);
        mTimeOfDaySeconds =
            wrapSeconds(wrapped / kHoursPerDay * mConfig.cycleLengthSeconds);
        mTimeCompensation = 0.0;
    }

    double DayNightCycle::getTimeOfDayHours() const
    {
        return mTimeOfDaySeconds / mConfig.cycleLengthSeconds * kHoursPerDay;
    }

    void DayNightCycle::advance(double deltaSeconds)
    {
        if (!isFinite(deltaSeconds))
            return;

        const double corrected = deltaSeconds - mTimeCompensation;
        const double sum = mTimeOfDaySeconds + corrected;
        mTimeCompensation = (sum - mTimeOfDaySeconds) - corrected;
        mTimeOfDaySeconds = wrapSeconds(sum);
    }

    void DayNightCycle::reset(double hour)
    {
        setTimeOfDayHours(hour);
    }

    DayNightCycleState DayNightCycle::update(double deltaSeconds)
    {
        advance(deltaSeconds);
        const DayNightCycleState state = getCurrentState();
        apply(state);
        return state;
    }

    void DayNightCycle::apply(const DayNightCycleState& state)
    {
        if (mSceneManager)
            mSceneManager->setAmbientLight(state.ambient);

        if (mKeyLight)
        {
            mKeyLight->setDiffuseColour(state.keyDiffuse);
            mKeyLight->setSpecularColour(state.keySpecular);
            mKeyLight->setPowerScale(1.0f);

            if (mKeyLightNode)
            {
                const Vector3 targetZ = -state.keyDirection;
                mKeyLightNode->setOrientation(Vector3::UNIT_Z.getRotationTo(targetZ));
            }
#ifdef OGRE_NODELESS_POSITIONING
            else
            {
                mKeyLight->setDirection(state.keyDirection);
            }
#endif
        }
    }

    void DayNightCycle::attach(SceneManager* sceneManager, Light* keyLight)
    {
        detach();

        mSceneManager = sceneManager;
        mKeyLight = keyLight;

        if (mSceneManager)
            mOriginalAmbient = mSceneManager->getAmbientLight();

        if (mKeyLight)
        {
            mOriginalKeyDiffuse = mKeyLight->getDiffuseColour();
            mOriginalKeySpecular = mKeyLight->getSpecularColour();
            mOriginalKeyPowerScale = mKeyLight->getPowerScale();
            mKeyLightNode = mKeyLight->getParentNode();
            mHasNodeOrientation = mKeyLightNode != nullptr;
            if (mHasNodeOrientation)
                mOriginalKeyNodeOrientation = mKeyLightNode->getOrientation();
        }

        apply(getCurrentState());
    }

    void DayNightCycle::detach()
    {
        if (mKeyLightNode && mHasNodeOrientation)
            mKeyLightNode->setOrientation(mOriginalKeyNodeOrientation);

        if (mKeyLight)
        {
            mKeyLight->setDiffuseColour(mOriginalKeyDiffuse);
            mKeyLight->setSpecularColour(mOriginalKeySpecular);
            mKeyLight->setPowerScale(mOriginalKeyPowerScale);
        }

        if (mSceneManager)
            mSceneManager->setAmbientLight(mOriginalAmbient);

        mSceneManager = nullptr;
        mKeyLight = nullptr;
        mKeyLightNode = nullptr;
        mHasNodeOrientation = false;
    }
}
