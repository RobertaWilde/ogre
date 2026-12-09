#include "OgreLightingConsistency.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

using namespace Ogre;

namespace
{
    using Clock = std::chrono::high_resolution_clock;

    double nanoseconds(Clock::time_point start, Clock::time_point end)
    {
        return static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
    }

    bool finiteColour(const ColourValue& colour)
    {
        return std::isfinite(colour.r) && std::isfinite(colour.g) &&
               std::isfinite(colour.b) && std::isfinite(colour.a);
    }

    ColourValue rawResponse(const LightingCorrectionTable::Entry& entry, float distance)
    {
        const float attenuation =
            LightingConsistencyCorrector::attenuationFactor(entry.parameters, distance);
        const float brightness = entry.parameters.nominalIntensity * attenuation;
        return ColourValue(brightness, brightness, brightness, 1.0f);
    }

    bool verifyMatrix()
    {
        const LightingCorrectionTable& table = LightingConsistencyCorrector::defaultTable();
        const float distances[3] = {1.0f, 10.0f, 100.0f};
        const LightingDistanceTier tiers[3] = {
            LightingDistanceTier::Near, LightingDistanceTier::Middle, LightingDistanceTier::Far};

        float worstError = 0.0f;
        for (uint32_t setup = 0; setup < LightingSetupCount; ++setup)
        {
            for (size_t tierIndex = 0; tierIndex < 3; ++tierIndex)
            {
                const LightingCorrectionTable::Entry* entry =
                    table.findEntry(setup, tiers[tierIndex]);
                if (!entry)
                    return false;

                const LightingCorrectionResult result = LightingConsistencyCorrector::correct(
                    rawResponse(*entry, distances[tierIndex]), distances[tierIndex], setup);
                if (!finiteColour(result.colour) || result.gain <= 0.0f)
                    return false;

                worstError = std::max(worstError,
                                      std::abs(result.colour.r - entry->parameters.targetBrightness));
            }
        }

        std::printf("matrix: six points verified, worst_target_error=%.3e\n", worstError);
        return worstError < 2.0e-4f;
    }

    bool verifyAdversarial()
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        LightingCorrectionParameters parameters;
        parameters.nominalIntensity = -1.0f;

        const LightingCorrectionResult negative =
            LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                                   10.0f, 0, &parameters);
        if (!finiteColour(negative.colour) || !negative.hasFlag(LCF_NEGATIVE_LIGHT_INTENSITY))
            return false;

        const LightingCorrectionResult nanColour =
            LightingConsistencyCorrector::correct(ColourValue(nan, 0.5f, 0.25f, 1.0f),
                                                   100.0f, 1);
        if (!finiteColour(nanColour.colour) || !nanColour.hasFlag(LCF_NON_FINITE_COLOUR))
            return false;

        const LightingCorrectionResult missing =
            LightingConsistencyCorrector::correct(ColourValue(1.0f, 1.0f, 1.0f),
                                                   100.0f, 1, nullptr);
        return finiteColour(missing.colour) && missing.hasFlag(LCF_MISSING_LIGHT_PARAMETERS);
    }

    uint64_t checksum(const LightingCorrectionResult& result)
    {
        uint64_t value = 0x9e3779b97f4a7c15ULL;
        const float channels[4] = {result.colour.r, result.colour.g,
                                   result.colour.b, result.colour.a};
        for (float channel : channels)
        {
            uint32_t bits = 0;
            std::memcpy(&bits, &channel, sizeof(bits));
            value ^= static_cast<uint64_t>(bits) + 0x9e3779b9U + (value << 6) + (value >> 2);
        }
        return value ^ static_cast<uint64_t>(result.flags);
    }

    bool verifyThreads()
    {
        constexpr int threadCount = 16;
        constexpr int iterations = 10000;
        std::atomic<bool> start(false);
        std::vector<uint64_t> checksums(threadCount, 0);
        std::vector<std::thread> threads;

        for (int threadIndex = 0; threadIndex < threadCount; ++threadIndex)
        {
            threads.emplace_back([&, threadIndex]()
            {
                while (!start.load(std::memory_order_acquire))
                    std::this_thread::yield();

                uint64_t localChecksum = 0;
                const float distances[3] = {1.0f, 10.0f, 100.0f};
                for (int iteration = 0; iteration < iterations; ++iteration)
                {
                    const LightingCorrectionResult result =
                        LightingConsistencyCorrector::correct(
                            ColourValue(0.8f, 0.8f, 0.8f, 1.0f),
                            distances[iteration % 3],
                            static_cast<uint32_t>(iteration % LightingSetupCount));
                    localChecksum += checksum(result);
                }
                checksums[threadIndex] = localChecksum;
            });
        }

        start.store(true, std::memory_order_release);
        for (std::thread& thread : threads)
            thread.join();

        for (int index = 1; index < threadCount; ++index)
        {
            if (checksums[index] != checksums[0])
                return false;
        }

        std::printf("threads: %d workers x %d calls produced identical checksums\n",
                    threadCount, iterations);
        return true;
    }

    double benchmarkCalls()
    {
        constexpr int iterations = 5000000;
        constexpr int rounds = 7;
        const float distances[6] = {1.0f, 10.0f, 100.0f, 2.5f, 25.0f, 75.0f};
        volatile float sink = 0.0f;

        for (int warmup = 0; warmup < 100000; ++warmup)
        {
            const LightingCorrectionResult result =
                LightingConsistencyCorrector::correct(ColourValue(0.8f, 0.8f, 0.8f),
                                                       distances[warmup % 6],
                                                       static_cast<uint32_t>(warmup % 2));
            sink += result.colour.r;
        }

        std::vector<double> nanosecondsPerCall;
        nanosecondsPerCall.reserve(rounds);
        for (int round = 0; round < rounds; ++round)
        {
            const Clock::time_point start = Clock::now();
            for (int iteration = 0; iteration < iterations; ++iteration)
            {
                const LightingCorrectionResult result =
                    LightingConsistencyCorrector::correct(
                        ColourValue(0.8f, 0.8f, 0.8f),
                        distances[iteration % 6],
                        static_cast<uint32_t>(iteration % 2));
                sink += result.colour.r + result.gain;
            }
            const Clock::time_point end = Clock::now();
            nanosecondsPerCall.push_back(nanoseconds(start, end) / iterations);
        }

        std::sort(nanosecondsPerCall.begin(), nanosecondsPerCall.end());
        const double median = nanosecondsPerCall[rounds / 2];
        const double tenThousandCallsMs = median * 10000.0 / 1.0e6;

        std::printf("performance: median=%.3f ns/call; 10000 calls/frame=%.4f ms; sink=%.1f\n",
                    median, tenThousandCallsMs, static_cast<float>(sink));
        return median;
    }
}

int main()
{
    int failures = 0;
    if (!verifyMatrix())
    {
        std::fprintf(stderr, "FAIL: six-point brightness matrix\n");
        ++failures;
    }
    if (!verifyAdversarial())
    {
        std::fprintf(stderr, "FAIL: adversarial inputs\n");
        ++failures;
    }
    if (!verifyThreads())
    {
        std::fprintf(stderr, "FAIL: parallel determinism\n");
        ++failures;
    }

    const double medianNs = benchmarkCalls();
    if (!std::isfinite(medianNs) || medianNs <= 0.0)
    {
        std::fprintf(stderr, "FAIL: invalid benchmark timing\n");
        ++failures;
    }

    if (failures == 0)
    {
        std::printf("LightingConsistencyBench: RESULT: PASS\n");
        return 0;
    }

    std::printf("LightingConsistencyBench: RESULT: FAIL (%d checks)\n", failures);
    return 1;
}
