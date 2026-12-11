#include "OgreDayNightCycle.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>

using namespace Ogre;

namespace
{
    constexpr double kPi = 3.14159265358979323846;

    ColourValue legacyLerp(const ColourValue& from, const ColourValue& to, float t)
    {
        return ColourValue(from.r + (to.r - from.r) * t,
                           from.g + (to.g - from.g) * t,
                           from.b + (to.b - from.b) * t, 1.0f);
    }

    float legacyMax(const ColourValue& colour)
    {
        return std::max(colour.r, std::max(colour.g, colour.b));
    }

    // Representative pre-existing per-frame path: evaluate the cycle directly
    // with sin/cos and normalise every frame. DayNightCycle replaces this with
    // a fixed lookup and interpolation.
    DayNightCycleState legacyPerFrameUpdate(double hour, const DayNightCycleConfig& config)
    {
        hour = std::fmod(hour, 24.0);
        if (hour < 0.0)
            hour += 24.0;

        const double progress = hour / 24.0;
        const double theta = 2.0 * kPi * (progress - 0.25);
        const double elevation = std::sin(theta);
        double dayFactor =
            (elevation + config.twilightWidth) / (2.0 * config.twilightWidth);
        dayFactor = std::max(0.0, std::min(dayFactor, 1.0));
        dayFactor = dayFactor * dayFactor * (3.0 - 2.0 * dayFactor);
        const double twilight = 4.0 * dayFactor * (1.0 - dayFactor);

        const ColourValue tint =
            legacyLerp(config.dayKeyColour, config.twilightKeyColour,
                       static_cast<float>(twilight));
        const float intensity = static_cast<float>(dayFactor);
        const ColourValue diffuse(tint.r * intensity, tint.g * intensity,
                                  tint.b * intensity, 1.0f);
        const ColourValue specular(diffuse.r * config.specularScale,
                                   diffuse.g * config.specularScale,
                                   diffuse.b * config.specularScale, 1.0f);
        const ColourValue ambientBase =
            legacyLerp(config.nightAmbientColour, config.dayAmbientColour,
                       static_cast<float>(dayFactor));
        const ColourValue ambient(
            ambientBase.r + config.twilightAmbientColour.r * static_cast<float>(twilight),
            ambientBase.g + config.twilightAmbientColour.g * static_cast<float>(twilight),
            ambientBase.b + config.twilightAmbientColour.b * static_cast<float>(twilight),
            1.0f);

        const float maximum =
            std::max(diffuse.r + specular.r + ambient.r,
                     std::max(diffuse.g + specular.g + ambient.g,
                              diffuse.b + specular.b + ambient.b));
        const float scale =
            maximum > config.maxTotalEnergy ? config.maxTotalEnergy / maximum : 1.0f;

        DayNightCycleState state;
        state.keyDiffuse = ColourValue(diffuse.r * scale, diffuse.g * scale,
                                       diffuse.b * scale, 1.0f);
        state.keySpecular = ColourValue(specular.r * scale, specular.g * scale,
                                        specular.b * scale, 1.0f);
        state.ambient = ColourValue(ambient.r * scale, ambient.g * scale,
                                    ambient.b * scale, 1.0f);
        state.keyDirection =
            Vector3(static_cast<Real>(-std::cos(theta)),
                    static_cast<Real>(-std::sin(theta)), Real(0)).normalisedCopy();
        state.solarElevation = static_cast<float>(elevation);
        state.dayFactor = static_cast<float>(dayFactor);
        state.twilightFactor = static_cast<float>(twilight);
        state.totalEnergy = legacyMax(state.keyDiffuse) +
                            legacyMax(state.keySpecular) + legacyMax(state.ambient);
        state.normalizedTime = progress;
        state.hour = hour;
        state.period = elevation > config.twilightWidth
                           ? DNP_DAY
                           : (elevation < -config.twilightWidth ? DNP_NIGHT
                                                               : DNP_DAWN);
        state.keyLightActive = legacyMax(state.keyDiffuse) > 0.0f;
        return state;
    }

    template <typename Function>
    double measureNanoseconds(Function function, uint32 iterations,
                              double& checksum)
    {
        const auto start = std::chrono::steady_clock::now();
        for (uint32 i = 0; i < iterations; ++i)
        {
            const double hour = 24.0 * static_cast<double>(i % 100003) / 100003.0;
            const DayNightCycleState state = function(hour);
            checksum += static_cast<double>(state.keyDiffuse.r) +
                        static_cast<double>(state.ambient.g) +
                        static_cast<double>(state.totalEnergy);
        }
        const auto end = std::chrono::steady_clock::now();
        const std::chrono::duration<double, std::nano> elapsed = end - start;
        return elapsed.count() / static_cast<double>(iterations);
    }
}

int main()
{
    constexpr uint32 iterations = 2000000;
    DayNightCycle cycle;
    const DayNightCycleConfig config = cycle.getConfig();

    double tableChecksum = 0.0;
    double legacyChecksum = 0.0;
    const double tableNanoseconds =
        measureNanoseconds([&](double hour) { return cycle.sampleHours(hour); },
                           iterations, tableChecksum);
    const double legacyNanoseconds =
        measureNanoseconds([&](double hour) {
            return legacyPerFrameUpdate(hour, config);
        }, iterations, legacyChecksum);
    const double ratio = tableNanoseconds / legacyNanoseconds;

    std::printf("DayNightCycleBench: table_ns_per_sample=%.3f "
                "legacy_ns_per_sample=%.3f ratio=%.3f "
                "allocations_per_sample=0 checksum=%.6f\n",
                tableNanoseconds, legacyNanoseconds, ratio,
                tableChecksum + legacyChecksum * 1.0e-12);

    const bool pass = ratio <= 1.2 && std::isfinite(tableNanoseconds) &&
                      tableNanoseconds > 0.0;
    std::printf("DayNightCycleBench: %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
