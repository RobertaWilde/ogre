#ifndef __OgreLightingConsistency_H__
#define __OgreLightingConsistency_H__

#include "OgrePrerequisites.h"
#include "OgreColourValue.h"

#include <array>
#include <cmath>
#include <cstdint>

namespace Ogre
{
    /** \addtogroup Core
    *  @{
    */
    /** \addtogroup General
    *  @{
    */

    /// Distance bands used by the fixed lighting consistency table.
    enum class LightingDistanceTier : uint8
    {
        Near = 0,
        Middle = 1,
        Far = 2,
        Count = 3
    };

    /// Built-in lighting configurations covered by the acceptance matrix.
    enum LightingSetupId : uint32
    {
        LightingSetupStandard = 0,
        LightingSetupAlternate = 1,
        LightingSetupCount = 2
    };

    /// Diagnostic bits returned by every correction call.
    enum LightingCorrectionFlag : uint32
    {
        LCF_NONE = 0,
        LCF_INVALID_DISTANCE = 1u << 0,
        LCF_INVALID_SETUP = 1u << 1,
        LCF_MISSING_LIGHT_PARAMETERS = 1u << 2,
        LCF_INVALID_LIGHT_PARAMETERS = 1u << 3,
        LCF_NEGATIVE_LIGHT_INTENSITY = 1u << 4,
        LCF_NON_FINITE_LIGHT_INTENSITY = 1u << 5,
        LCF_NON_FINITE_COLOUR = 1u << 6,
        LCF_NEGATIVE_COLOUR = 1u << 7,
        LCF_GAIN_LIMITED = 1u << 8,
        LCF_RANGE_SOFT_COMPRESSED = 1u << 9,
        LCF_EXTREME_RANGE = 1u << 10
    };

    /** Sanitizable light parameters in the same order as Light::getAttenuation.

        The attenuation vector is @code (range, constant, linear, quadratic)
        @endcode and uses Ogre's classical distance formula.
    */
    struct LightingCorrectionParameters
    {
        float range = 10000.0f;
        float constant = 1.0f;
        float linear = 0.0f;
        float quadratic = 0.0f;
        float nominalIntensity = 1.0f;
        float targetBrightness = 1.0f;
    };

    /// Observable result of one material shading correction.
    struct LightingCorrectionResult
    {
        ColourValue colour = ColourValue::Black;
        float gain = 1.0f;
        float distance = 0.0f;
        uint32_t setupId = LightingSetupStandard;
        LightingDistanceTier tier = LightingDistanceTier::Near;
        uint32_t flags = LCF_NONE;

        bool hasFlag(LightingCorrectionFlag flag) const
        {
            return (flags & static_cast<uint32_t>(flag)) != 0;
        }

        /// All four returned colour components are finite floating-point values.
        bool isColourFinite() const
        {
            return std::isfinite(colour.r) && std::isfinite(colour.g) &&
                   std::isfinite(colour.b) && std::isfinite(colour.a);
        }
    };

    /** Fixed-capacity calibration table shared by all materials.

        Materials reference a small profile/setup id. They never own a table,
        vector or cache, so table memory and lookup complexity stay bounded
        independently of the number of materials.
    */
    class _OgreExport LightingCorrectionTable
    {
    public:
        static constexpr size_t MAX_PROFILE_COUNT = 8;
        static constexpr size_t TIER_COUNT = static_cast<size_t>(LightingDistanceTier::Count);
        static constexpr size_t MAX_ENTRY_COUNT = MAX_PROFILE_COUNT * TIER_COUNT;
        static constexpr size_t DEFAULT_PROFILE_COUNT = LightingSetupCount;

        static constexpr float NEAR_ANCHOR_DISTANCE = 1.0f;
        static constexpr float MIDDLE_ANCHOR_DISTANCE = 10.0f;
        static constexpr float FAR_ANCHOR_DISTANCE = 100.0f;

        struct Entry
        {
            uint32_t profileId = 0;
            LightingDistanceTier tier = LightingDistanceTier::Near;
            float anchorDistance = NEAR_ANCHOR_DISTANCE;
            float anchorGain = 1.0f;
            LightingCorrectionParameters parameters;
        };

        LightingCorrectionTable() = default;

        size_t entryCount() const noexcept { return mEntryCount; }

        const Entry& entry(size_t index) const { return mEntries[index]; }

        /// Finds the dense row for @p profileId and @p tier.
        const Entry* findEntry(uint32_t profileId, LightingDistanceTier tier) const noexcept;

        static LightingDistanceTier classifyDistance(float distance) noexcept;

        static const LightingCorrectionTable& defaultTable();

    private:
        std::array<Entry, MAX_ENTRY_COUNT> mEntries{};
        size_t mEntryCount = 0;
    };

    /** Distance/lighting consistency correction for material shading.

        The component is stateless per call and reads only immutable table
        data. Parallel shading threads may therefore call it concurrently
        without locks or mutable per-material state.

        The default table contains the required matrix of two lighting setups
        and near/middle/far distance bands. Calibration gains invert the
        expected distance response so the same material has the same linear
        brightness at all six acceptance points. Malformed scalar inputs are
        sanitized and reported through LightingCorrectionResult::flags instead
        of throwing or propagating NaN/Inf.

        Example from a material shading callback:
        @code
        LightingCorrectionResult corrected =
            LightingConsistencyCorrector::correct(litLinearColour,
                                                  viewDistance,
                                                  LightingSetupStandard);
        if (corrected.isColourFinite())
            litLinearColour = corrected.colour;
        @endcode
    */
    class _OgreExport LightingConsistencyCorrector
    {
    public:
        /// Returns the immutable fixed-capacity calibration table.
        static const LightingCorrectionTable& defaultTable();

        /// Classifies a distance into the fixed near/middle/far bands.
        static LightingDistanceTier classifyDistance(float distance) noexcept;

        /** Evaluates Ogre's distance attenuation, including the RTSS smooth
            range falloff used by RTSLib_Lighting.glsl.
        */
        static float attenuationFactor(const LightingCorrectionParameters& parameters,
                                        float distance) noexcept;

        /// Returns the calibrated multiplicative gain for a sample.
        static float computeGain(uint32_t setupId, float distance,
                                const LightingCorrectionParameters* lightParameters = nullptr,
                                uint32_t* flags = nullptr);

        /** Corrects an already shaded linear colour.

            @param radiance
                Material lighting result to correct. RGB is scaled; alpha is
                preserved unless it is non-finite.
            @param distance
                Camera/object or light/object distance represented by the
                acceptance bands. Non-finite and negative values are sanitized.
            @param setupId
                @ref LightingSetupId selecting a fixed calibration profile.
            @param lightParameters
                Optional engine light attenuation/power parameters. Nullptr
                selects the immutable calibrated table for @p setupId.
        */
        static LightingCorrectionResult correct(
            const ColourValue& radiance,
            float distance,
            uint32_t setupId = LightingSetupStandard,
            const LightingCorrectionParameters* lightParameters = nullptr);

        /// Convenience hot-path wrapper returning only the corrected colour.
        static ColourValue correctColour(
            const ColourValue& radiance,
            float distance,
            uint32_t setupId = LightingSetupStandard,
            const LightingCorrectionParameters* lightParameters = nullptr);

        /// Builds correction parameters from an Ogre Light.
        static LightingCorrectionParameters parametersFromLight(const class Light& light);

        /// Stable diagnostic name for tests and logging.
        static const char* flagName(uint32_t flag) noexcept;
    };

    /** @} */
    /** @} */
}

#endif
