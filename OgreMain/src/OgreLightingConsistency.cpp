#include "OgreLightingConsistency.h"

#include "OgreLight.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Ogre
{
    constexpr size_t LightingCorrectionTable::MAX_PROFILE_COUNT;
    constexpr size_t LightingCorrectionTable::TIER_COUNT;
    constexpr size_t LightingCorrectionTable::MAX_ENTRY_COUNT;
    constexpr size_t LightingCorrectionTable::DEFAULT_PROFILE_COUNT;
    constexpr float LightingCorrectionTable::NEAR_ANCHOR_DISTANCE;
    constexpr float LightingCorrectionTable::MIDDLE_ANCHOR_DISTANCE;
    constexpr float LightingCorrectionTable::FAR_ANCHOR_DISTANCE;

    namespace
    {
        constexpr double kMinAttenuation = 1.0e-20;
        constexpr double kMinGain = 1.0e-12;
        constexpr double kMaxGain = 1.0e12;
        constexpr double kSoftHdrKnee = 1.0e28;

        bool isFiniteValue(float value) noexcept
        {
            return std::isfinite(static_cast<double>(value));
        }

        LightingCorrectionParameters defaultParameters(uint32_t setupId)
        {
            LightingCorrectionParameters parameters;

            if (setupId == LightingSetupAlternate)
            {
                parameters.range = 8000.0f;
                parameters.constant = 1.0f;
                parameters.linear = 0.02f;
                parameters.quadratic = 0.0005f;
                parameters.nominalIntensity = 0.8f;
            }
            else
            {
                parameters.range = 10000.0f;
                parameters.constant = 1.0f;
                parameters.linear = 0.10f;
                parameters.quadratic = 0.002f;
                parameters.nominalIntensity = 1.0f;
            }

            parameters.targetBrightness = 1.0f;
            return parameters;
        }

        float anchorDistanceForTier(LightingDistanceTier tier)
        {
            switch (tier)
            {
            case LightingDistanceTier::Near:
                return LightingCorrectionTable::NEAR_ANCHOR_DISTANCE;
            case LightingDistanceTier::Middle:
                return LightingCorrectionTable::MIDDLE_ANCHOR_DISTANCE;
            case LightingDistanceTier::Far:
            default:
                return LightingCorrectionTable::FAR_ANCHOR_DISTANCE;
            }
        }

        double attenuationDouble(const LightingCorrectionParameters& parameters,
                                 double distance) noexcept
        {
            const double range = static_cast<double>(parameters.range);
            const double constant = static_cast<double>(parameters.constant);
            const double linear = static_cast<double>(parameters.linear);
            const double quadratic = static_cast<double>(parameters.quadratic);

            const double denominator = constant + linear * distance + quadratic * distance * distance;
            double attenuation = 0.0;

            if (std::isfinite(denominator) && denominator > 0.0)
                attenuation = 1.0 / denominator;

            if (std::isfinite(range) && range > 0.0 &&
                std::isfinite(distance) && distance >= 0.0)
            {
                const double factor = distance / range;
                if (std::isfinite(factor) && factor >= 0.0)
                {
                    const double factor4 = factor * factor * factor * factor;
                    const double factor8 = factor4 * factor4;
                    double smoothFactor = 1.0 - factor8;
                    smoothFactor = std::max(0.0, std::min(1.0, smoothFactor));
                    attenuation *= smoothFactor;
                }
            }

            return std::isfinite(attenuation) ? attenuation : 0.0;
        }

        LightingCorrectionParameters sanitizeParameters(
            const LightingCorrectionParameters& input, uint32_t& flags)
        {
            LightingCorrectionParameters result = input;

            if (!isFiniteValue(result.range) || result.range <= 0.0f)
            {
                result.range = 10000.0f;
                flags |= LCF_INVALID_LIGHT_PARAMETERS;
            }
            if (!isFiniteValue(result.constant) || result.constant < 0.0f)
            {
                result.constant = 1.0f;
                flags |= LCF_INVALID_LIGHT_PARAMETERS;
            }
            if (!isFiniteValue(result.linear) || result.linear < 0.0f)
            {
                result.linear = 0.0f;
                flags |= LCF_INVALID_LIGHT_PARAMETERS;
            }
            if (!isFiniteValue(result.quadratic) || result.quadratic < 0.0f)
            {
                result.quadratic = 0.0f;
                flags |= LCF_INVALID_LIGHT_PARAMETERS;
            }
            if (!isFiniteValue(result.nominalIntensity))
            {
                result.nominalIntensity = 1.0f;
                flags |= LCF_NON_FINITE_LIGHT_INTENSITY;
            }
            else if (result.nominalIntensity < 0.0f)
            {
                result.nominalIntensity = 0.0f;
                flags |= LCF_NEGATIVE_LIGHT_INTENSITY;
            }
            if (!isFiniteValue(result.targetBrightness) || result.targetBrightness <= 0.0f)
            {
                result.targetBrightness = 1.0f;
                flags |= LCF_INVALID_LIGHT_PARAMETERS;
            }

            return result;
        }

        float sanitizeDistance(float distance, uint32_t& flags)
        {
            if (!std::isfinite(distance) || distance < 0.0f)
            {
                flags |= LCF_INVALID_DISTANCE;
                return LightingCorrectionTable::NEAR_ANCHOR_DISTANCE;
            }
            return distance;
        }

        struct GainResolution
        {
            double gain = 1.0;
            float distance = LightingCorrectionTable::NEAR_ANCHOR_DISTANCE;
            LightingDistanceTier tier = LightingDistanceTier::Near;
            uint32_t flags = LCF_NONE;
            uint32_t resolvedSetupId = LightingSetupStandard;
        };

        GainResolution resolveGain(uint32_t setupId, float distance,
                                    const LightingCorrectionParameters* lightParameters)
        {
            GainResolution resolution;
            resolution.distance = sanitizeDistance(distance, resolution.flags);
            resolution.tier = LightingCorrectionTable::classifyDistance(resolution.distance);

            const LightingCorrectionTable& table = LightingCorrectionTable::defaultTable();
            const LightingCorrectionTable::Entry* entry =
                table.findEntry(setupId, resolution.tier);

            if (!entry)
            {
                resolution.flags |= LCF_INVALID_SETUP;
                entry = table.findEntry(LightingSetupStandard, resolution.tier);
            }

            if (!entry)
                return resolution;

            resolution.resolvedSetupId = entry->profileId;

            if (lightParameters == nullptr)
            {
                resolution.flags |= LCF_MISSING_LIGHT_PARAMETERS;
                resolution.gain = static_cast<double>(entry->anchorGain);
                return resolution;
            }

            const LightingCorrectionParameters parameters =
                sanitizeParameters(*lightParameters, resolution.flags);

            const double anchorAttenuation =
                attenuationDouble(parameters, static_cast<double>(entry->anchorDistance));
            const double sampleAttenuation =
                attenuationDouble(parameters, static_cast<double>(resolution.distance));

            double attenuationRatio;
            if (anchorAttenuation > kMinAttenuation && sampleAttenuation > kMinAttenuation)
            {
                attenuationRatio = anchorAttenuation / sampleAttenuation;
            }
            else
            {
                attenuationRatio = kMaxGain;
                resolution.flags |= LCF_EXTREME_RANGE | LCF_GAIN_LIMITED;
            }

            resolution.gain = static_cast<double>(entry->anchorGain) * attenuationRatio;

            if (!std::isfinite(resolution.gain) || resolution.gain <= 0.0)
            {
                resolution.gain = 1.0;
                resolution.flags |= LCF_EXTREME_RANGE;
            }
            if (resolution.gain > kMaxGain)
            {
                resolution.gain = kMaxGain;
                resolution.flags |= LCF_GAIN_LIMITED | LCF_EXTREME_RANGE;
            }
            if (resolution.gain < kMinGain)
            {
                resolution.gain = kMinGain;
                resolution.flags |= LCF_GAIN_LIMITED;
            }

            return resolution;
        }

        float scaleColourChannel(float channel, double gain, uint32_t& flags)
        {
            if (!std::isfinite(channel))
            {
                flags |= LCF_NON_FINITE_COLOUR;
                return 0.0f;
            }
            if (channel < 0.0f)
                flags |= LCF_NEGATIVE_COLOUR;

            const float floatGain = static_cast<float>(gain);
            const float fastProduct = channel * floatGain;
            if (std::isfinite(fastProduct))
                return fastProduct;

            const double product = static_cast<double>(channel) * gain;
            if (!std::isfinite(product))
            {
                flags |= LCF_EXTREME_RANGE;
                return channel < 0.0f ? -static_cast<float>(kSoftHdrKnee)
                                       : static_cast<float>(kSoftHdrKnee);
            }

            const double magnitude = std::fabs(product);
            if (magnitude <= static_cast<double>(std::numeric_limits<float>::max()))
            {
                const float result = static_cast<float>(product);
                if (std::isfinite(result))
                    return result;
            }

            flags |= LCF_RANGE_SOFT_COMPRESSED;
            const double compressed = product * kSoftHdrKnee / (kSoftHdrKnee + magnitude);
            return static_cast<float>(compressed);
        }

        float sanitizeAlpha(float alpha, uint32_t& flags)
        {
            if (!std::isfinite(alpha))
            {
                flags |= LCF_NON_FINITE_COLOUR;
                return 1.0f;
            }
            return alpha;
        }
    }

    LightingDistanceTier LightingCorrectionTable::classifyDistance(float distance) noexcept
    {
        if (!std::isfinite(distance) || distance < 0.0f)
            return LightingDistanceTier::Near;
        if (distance < (NEAR_ANCHOR_DISTANCE + MIDDLE_ANCHOR_DISTANCE) * 0.5f)
            return LightingDistanceTier::Near;
        if (distance < (MIDDLE_ANCHOR_DISTANCE + FAR_ANCHOR_DISTANCE) * 0.5f)
            return LightingDistanceTier::Middle;
        return LightingDistanceTier::Far;
    }

    const LightingCorrectionTable::Entry* LightingCorrectionTable::findEntry(
        uint32_t profileId, LightingDistanceTier tier) const noexcept
    {
        if (profileId >= MAX_PROFILE_COUNT ||
            static_cast<size_t>(tier) >= TIER_COUNT)
        {
            return nullptr;
        }

        const size_t index = static_cast<size_t>(profileId) * TIER_COUNT +
                             static_cast<size_t>(tier);
        const Entry& entry = mEntries[index];
        if (entry.profileId == profileId && entry.tier == tier)
            return &entry;
        return nullptr;
    }

    const LightingCorrectionTable& LightingCorrectionTable::defaultTable()
    {
        static const LightingCorrectionTable table = []()
        {
            LightingCorrectionTable result;

            for (uint32_t profileId = 0; profileId < DEFAULT_PROFILE_COUNT; ++profileId)
            {
                const LightingCorrectionParameters parameters =
                    defaultParameters(profileId);

                for (size_t tierIndex = 0;
                     tierIndex < TIER_COUNT;
                     ++tierIndex)
                {
                    const LightingDistanceTier tier =
                        static_cast<LightingDistanceTier>(tierIndex);
                    Entry entry;
                    entry.profileId = profileId;
                    entry.tier = tier;
                    entry.anchorDistance = anchorDistanceForTier(tier);
                    entry.parameters = parameters;

                    const double anchorAttenuation =
                        attenuationDouble(parameters,
                                          static_cast<double>(entry.anchorDistance));
                    const double idealGain =
                        static_cast<double>(parameters.targetBrightness) /
                        (static_cast<double>(parameters.nominalIntensity) *
                         anchorAttenuation);
                    const double boundedGain =
                        std::min(kMaxGain, std::max(kMinGain, idealGain));
                    entry.anchorGain = static_cast<float>(boundedGain);

                    result.mEntries[result.mEntryCount++] = entry;
                }
            }

            return result;
        }();

        return table;
    }

    LightingDistanceTier LightingConsistencyCorrector::classifyDistance(float distance) noexcept
    {
        return LightingCorrectionTable::classifyDistance(distance);
    }

    const LightingCorrectionTable& LightingConsistencyCorrector::defaultTable()
    {
        return LightingCorrectionTable::defaultTable();
    }

    float LightingConsistencyCorrector::attenuationFactor(
        const LightingCorrectionParameters& parameters, float distance) noexcept
    {
        return static_cast<float>(attenuationDouble(parameters, static_cast<double>(distance)));
    }

    float LightingConsistencyCorrector::computeGain(
        uint32_t setupId, float distance,
        const LightingCorrectionParameters* lightParameters, uint32_t* flags)
    {
        const GainResolution resolution = resolveGain(setupId, distance, lightParameters);
        if (flags != nullptr)
            *flags = resolution.flags;
        return static_cast<float>(resolution.gain);
    }

    LightingCorrectionResult LightingConsistencyCorrector::correct(
        const ColourValue& radiance, float distance, uint32_t setupId,
        const LightingCorrectionParameters* lightParameters)
    {
        const GainResolution resolution = resolveGain(setupId, distance, lightParameters);

        LightingCorrectionResult result;
        result.gain = static_cast<float>(resolution.gain);
        result.distance = resolution.distance;
        result.setupId = resolution.resolvedSetupId;
        result.tier = resolution.tier;
        result.flags = resolution.flags;

        uint32_t colourFlags = resolution.flags;
        result.colour.r = scaleColourChannel(radiance.r, resolution.gain, colourFlags);
        result.colour.g = scaleColourChannel(radiance.g, resolution.gain, colourFlags);
        result.colour.b = scaleColourChannel(radiance.b, resolution.gain, colourFlags);
        result.colour.a = sanitizeAlpha(radiance.a, colourFlags);
        result.flags = colourFlags;

        return result;
    }

    ColourValue LightingConsistencyCorrector::correctColour(
        const ColourValue& radiance, float distance, uint32_t setupId,
        const LightingCorrectionParameters* lightParameters)
    {
        return correct(radiance, distance, setupId, lightParameters).colour;
    }

    LightingCorrectionParameters LightingConsistencyCorrector::parametersFromLight(
        const Light& light)
    {
        LightingCorrectionParameters parameters;
        const Vector4f& attenuation = light.getAttenuation();
        parameters.range = attenuation[0];
        parameters.constant = attenuation[1];
        parameters.linear = attenuation[2];
        parameters.quadratic = attenuation[3];
        parameters.nominalIntensity = light.getPowerScale();
        return parameters;
    }

    const char* LightingConsistencyCorrector::flagName(uint32_t flag) noexcept
    {
        switch (flag)
        {
        case LCF_NONE: return "none";
        case LCF_INVALID_DISTANCE: return "invalid_distance";
        case LCF_INVALID_SETUP: return "invalid_setup";
        case LCF_MISSING_LIGHT_PARAMETERS: return "missing_light_parameters";
        case LCF_INVALID_LIGHT_PARAMETERS: return "invalid_light_parameters";
        case LCF_NEGATIVE_LIGHT_INTENSITY: return "negative_light_intensity";
        case LCF_NON_FINITE_LIGHT_INTENSITY: return "non_finite_light_intensity";
        case LCF_NON_FINITE_COLOUR: return "non_finite_colour";
        case LCF_NEGATIVE_COLOUR: return "negative_colour";
        case LCF_GAIN_LIMITED: return "gain_limited";
        case LCF_RANGE_SOFT_COMPRESSED: return "range_soft_compressed";
        case LCF_EXTREME_RANGE: return "extreme_range";
        default: return "combined_or_unknown";
        }
    }
}
