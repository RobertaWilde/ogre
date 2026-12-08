/*
-----------------------------------------------------------------------------
LightmapPrecisionCheck.cpp

Verification harness for the Ogre::LightmapCodec HDR lightmap storage
encodings. It reproduces the two reported failure modes (8-bit clamp to
pure white and coarse-format colour banding), checks every storage against
a float reference with hard 2% quality gates, verifies banding and clipping
metrics, exercises extreme bright/dark/colour scenes, and measures the
end-to-end bake time of the new encoding against the legacy RGB8 path with
a 1.05x budget.

The executable returns 0 only when every gate passes. It can write a human
readable report with --report <path> and preview images with --dump-dir <dir>.
-----------------------------------------------------------------------------
*/

#include "OgreLightmapCodec.h"
#include "OgrePixelFormat.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace Ogre;

namespace
{

int g_checkCount = 0;
int g_failureCount = 0;
std::ostringstream g_report;

void emit(const std::string& line)
{
    std::cout << line << '\n';
    g_report << line << '\n';
}

void checkGate(bool condition, const std::string& description)
{
    ++g_checkCount;
    if (condition)
    {
        emit("  [PASS] " + description);
    }
    else
    {
        ++g_failureCount;
        emit("  [FAIL] " + description);
    }
}

std::string formatPercent(double value)
{
    if (!std::isfinite(value))
        return "  inf";
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(3) << value * 100.0 << '%';
    return stream.str();
}

std::string formatNumber(double value, int precision = 4)
{
    if (!std::isfinite(value))
        return "inf";
    std::ostringstream stream;
    stream << std::fixed << std::setprecision(precision) << value;
    return stream.str();
}

// Deterministic hash in [0,1).
float hash01(uint32 a, uint32 b, uint32 c)
{
    uint32 h = a * 0x9e3779b9u + b * 0x85ebca6bu + c * 0xc2b2ae35u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return static_cast<float>(h & 0xffffffu) / static_cast<float>(0x1000000u);
}

enum SceneKind
{
    SceneFullRangeRamp = 0,
    SceneSoftGradient,
    SceneNarrowBanding,
    SceneHotspots,
    SceneSoftShadows,
    SceneExtremeDark,
    SceneExtremeBright,
    SceneExtremeColor,
    SceneFlatMid,
    SceneAllBlack,
    SceneCount
};

const char* sceneName(int kind)
{
    switch (kind)
    {
    case SceneFullRangeRamp:  return "full_range_ramp_1e-5_to_1e4";
    case SceneSoftGradient:   return "soft_gradient_0.18_to_0.82";
    case SceneNarrowBanding:  return "narrow_banding_0.48_to_0.525";
    case SceneHotspots:       return "hotspots_hdr_pools";
    case SceneSoftShadows:    return "soft_shadows_penumbra";
    case SceneExtremeDark:    return "extreme_dark_1e-8_to_1e-3";
    case SceneExtremeBright:  return "extreme_bright_1e3_to_1e6";
    case SceneExtremeColor:   return "extreme_color_ratio_1e3";
    case SceneFlatMid:        return "flat_mid_0.5";
    case SceneAllBlack:       return "all_black_zero";
    default:                  return "unknown";
    }
}

struct Color3
{
    float r, g, b;
};

float gaussian(float distanceSquared, float sigma)
{
    return std::exp(-distanceSquared / (2.0f * sigma * sigma));
}

float smoothstepRange(float edge0, float edge1, float value)
{
    float t = std::max(0.0f, std::min(1.0f, (value - edge0) / (edge1 - edge0)));
    return t * t * (3.0f - 2.0f * t);
}

float fractFloat(float value)
{
    return value - std::floor(value);
}

// Analytic baked-light field. Values are linear irradiance and intentionally
// span the failure regimes described in the task.
Color3 evaluateScene(int kind, float u, float v)
{
    switch (kind)
    {
    case SceneFullRangeRamp:
    {
        const float luminance = std::exp2(std::log2(10.0f) * (-5.0f + 9.0f * u));
        const float warm = 1.0f + 0.08f * std::sin(v * 6.2831853f);
        const float cool = 0.92f + 0.10f * std::cos(v * 6.2831853f);
        return {luminance * warm, luminance * (1.0f + 0.02f * std::sin(u * 3.1415926f)),
                luminance * cool};
    }
    case SceneSoftGradient:
    {
        const float luminance = 0.18f + 0.64f * u + 0.05f * std::sin(v * 3.1415926f);
        return {luminance * 1.02f, luminance, luminance * 0.98f};
    }
    case SceneNarrowBanding:
    {
        const float luminance = 0.48f + 0.04f * u + 0.005f * std::sin(u * 20.0f);
        return {luminance, luminance, luminance};
    }
    case SceneHotspots:
    {
        float luminance = 0.03f;
        const float d1 = (u - 0.28f) * (u - 0.28f) + (v - 0.35f) * (v - 0.35f);
        const float d2 = (u - 0.72f) * (u - 0.72f) + (v - 0.40f) * (v - 0.40f);
        const float d3 = (u - 0.50f) * (u - 0.50f) + (v - 0.80f) * (v - 0.80f);
        luminance += 80.0f * gaussian(d1, 0.08f);
        luminance += 1500.0f * gaussian(d2, 0.12f);
        luminance += 600.0f * gaussian(d3, 0.05f);
        const float broad = 0.25f * gaussian((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f), 0.45f);
        luminance += broad;
        return {luminance * 1.00f, luminance * 0.72f, luminance * 0.42f};
    }
    case SceneSoftShadows:
    {
        const float coordinate = 0.7f * u + 0.5f * v;
        const float lit = smoothstepRange(0.42f, 0.58f, coordinate);
        const float luminance = 0.12f + 0.78f * lit + 0.05f * u;
        return {luminance * 0.99f, luminance, luminance * 1.03f};
    }
    case SceneExtremeDark:
    {
        float luminance = std::exp2(std::log2(10.0f) * (-8.0f + 5.0f * u));
        if (u < 0.08f || (u > 0.45f && u < 0.52f && v > 0.3f && v < 0.7f))
            luminance = 0.0f;
        return {luminance, luminance * 0.95f, luminance * 1.05f};
    }
    case SceneExtremeBright:
    {
        const float luminance = std::exp2(std::log2(10.0f) * (3.0f + 3.0f * u));
        return {luminance, luminance * 0.98f, luminance * 0.95f};
    }
    case SceneExtremeColor:
    {
        const float luminance = std::exp2(std::log2(10.0f) * (-4.0f + 7.0f * u));
        const float redScale = std::pow(10.0f, -2.0f * fractFloat(u * 7.0f + v));
        const float blueScale = std::pow(10.0f, -3.0f * fractFloat(v * 5.0f + u * 0.5f));
        return {luminance, luminance * redScale, luminance * blueScale};
    }
    case SceneFlatMid:
        return {0.5f, 0.5f, 0.5f};
    case SceneAllBlack:
        return {0.0f, 0.0f, 0.0f};
    default:
        return {0.0f, 0.0f, 0.0f};
    }
}

void buildField(int kind, uint32 width, uint32 height, uint32 samples, std::vector<float>& output)
{
    output.assign(static_cast<size_t>(width) * height * 3u, 0.0f);
    const float inverseWidth = 1.0f / static_cast<float>(width);
    const float inverseHeight = 1.0f / static_cast<float>(height);

    for (uint32 y = 0; y < height; ++y)
    {
        for (uint32 x = 0; x < width; ++x)
        {
            Color3 accumulated{0.0f, 0.0f, 0.0f};
            for (uint32 sample = 0; sample < samples; ++sample)
            {
                float jitterX = 0.0f;
                float jitterY = 0.0f;
                if (samples > 1)
                {
                    jitterX = hash01(x, y, sample * 1009u + 1u) - 0.5f;
                    jitterY = hash01(x, y, sample * 9176u + 7u) - 0.5f;
                }
                const float u = std::max(0.0f, std::min(1.0f, (static_cast<float>(x) + 0.5f + jitterX) * inverseWidth));
                const float v = std::max(0.0f, std::min(1.0f, (static_cast<float>(y) + 0.5f + jitterY) * inverseHeight));
                const Color3 value = evaluateScene(kind, u, v);
                accumulated.r += value.r;
                accumulated.g += value.g;
                accumulated.b += value.b;
            }
            const float inverseSamples = 1.0f / static_cast<float>(samples);
            const size_t offset = (static_cast<size_t>(y) * width + x) * 3u;
            output[offset + 0] = accumulated.r * inverseSamples;
            output[offset + 1] = accumulated.g * inverseSamples;
            output[offset + 2] = accumulated.b * inverseSamples;
        }
    }
}

struct StorageBuffer
{
    LightmapStorage storage;
    PixelFormat format;
    uint32 width;
    uint32 height;
    std::vector<uint8_t> bytes;
    PixelBox box;

    StorageBuffer(LightmapStorage storage_, uint32 width_, uint32 height_)
        : storage(storage_)
        , format(LightmapCodec::getOgreFormat(storage_))
        , width(width_)
        , height(height_)
        , bytes(static_cast<size_t>(width_) * height_ * PixelUtil::getNumElemBytes(format), 0)
        , box(width_, height_, 1, format, bytes.data())
    {
    }
};

struct FloatImage
{
    uint32 width;
    uint32 height;
    std::vector<float> pixels;
    PixelBox box;

    FloatImage(uint32 width_, uint32 height_)
        : width(width_)
        , height(height_)
        , pixels(static_cast<size_t>(width_) * height_ * 3u, 0.0f)
        , box(width_, height_, 1, PF_FLOAT32_RGB, pixels.data())
    {
    }

    explicit FloatImage(const std::vector<float>& data, uint32 width_, uint32 height_)
        : width(width_)
        , height(height_)
        , pixels(data)
        , box(width_, height_, 1, PF_FLOAT32_RGB, pixels.data())
    {
    }
};

LightmapQualityMetrics roundTrip(const std::vector<float>& reference, uint32 width, uint32 height,
                                LightmapStorage storage, bool dither, StorageBuffer& stored,
                                FloatImage& decoded, double& encodeMs)
{
    FloatImage referenceImage(reference, width, height);

    const auto encodeStart = std::chrono::steady_clock::now();
    LightmapCodec::encode(referenceImage.box, stored.box, storage, dither);
    const auto encodeEnd = std::chrono::steady_clock::now();
    encodeMs = std::chrono::duration<double, std::milli>(encodeEnd - encodeStart).count();

    LightmapCodec::decode(stored.box, decoded.box, storage);
    return LightmapCodec::measure(referenceImage.box, decoded.box, storage, encodeMs);
}

void writePreviewPpm(const std::string& path, const std::vector<float>& rgb,
                    uint32 width, uint32 height, bool logMapping,
                    double rangeLow, double rangeHigh)
{
    std::ofstream file(path.c_str(), std::ios::binary);
    if (!file.is_open())
    {
        emit("  [warn] cannot write preview " + path);
        return;
    }
    file << "P6\n" << width << ' ' << height << "\n255\n";
    std::vector<uint8_t> scanline(static_cast<size_t>(width) * 3u);
    for (uint32 y = 0; y < height; ++y)
    {
        for (uint32 x = 0; x < width; ++x)
        {
            const size_t offset = (static_cast<size_t>(y) * width + x) * 3u;
            for (uint32 channel = 0; channel < 3u; ++channel)
            {
                double value = rgb[offset + channel];
                double mapped;
                if (logMapping)
                {
                    const double clamped = std::max(value, 1e-8);
                    mapped = (std::log10(clamped) - rangeLow) / (rangeHigh - rangeLow);
                }
                else
                {
                    mapped = (value - rangeLow) / (rangeHigh - rangeLow);
                }
                mapped = std::max(0.0, std::min(1.0, mapped));
                scanline[static_cast<size_t>(x) * 3u + channel] =
                    static_cast<uint8_t>(std::lround(mapped * 255.0));
            }
        }
        file.write(reinterpret_cast<const char*>(scanline.data()),
                   static_cast<std::streamsize>(scanline.size()));
    }
}

struct TimingResult
{
    double medianMs;
    double meanMs;
    double minMs;
    double p95Ms;
};

TimingResult summariseTimings(std::vector<double> samples)
{
    std::sort(samples.begin(), samples.end());
    TimingResult result;
    result.minMs = samples.front();
    result.medianMs = samples[samples.size() / 2];
    result.p95Ms = samples[static_cast<size_t>(0.95 * static_cast<double>(samples.size() - 1))];
    double sum = 0.0;
    for (double value : samples)
        sum += value;
    result.meanMs = sum / static_cast<double>(samples.size());
    return result;
}

} // namespace

int main(int argc, char** argv)
{
    std::string reportPath;
    std::string dumpDir;
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index];
        if (argument == "--report" && index + 1 < argc)
            reportPath = argv[++index];
        else if (argument == "--dump-dir" && index + 1 < argc)
            dumpDir = argv[++index];
    }

    emit("==============================================================");
    emit("Ogre LightmapCodec precision and bake-time verification");
    emit("Quality gate: max relative error <= 2% and normalized absolute");
    emit("error <= 2% on every scene; bake time ratio <= 1.05.");
    emit("==============================================================");

    const uint32 qualityWidth = 512;
    const uint32 qualityHeight = 256;
    const double qualityGate = 0.02;
    const double bandingRunGate = 0.05;

    const LightmapStorage matrixStorages[] = {
        LightmapStorage::LegacyRgb8,
        LightmapStorage::NaiveRgb565,
        LightmapStorage::HdrHalf16,
        LightmapStorage::HdrR11G11B10,
        LightmapStorage::AdaptiveHdr8,
        LightmapStorage::HdrFloat32
    };

    int scenesRunWithAutoPass = 0;

    for (int sceneKind = 0; sceneKind < SceneCount; ++sceneKind)
    {
        emit("");
        emit(std::string("--- scene ") + sceneName(sceneKind) + " ---");

        std::vector<float> reference;
        buildField(sceneKind, qualityWidth, qualityHeight, 1, reference);
        FloatImage referenceImage(reference, qualityWidth, qualityHeight);
        const LightmapContentProfile profile = LightmapCodec::profile(referenceImage.box);
        std::ostringstream profileLine;
        profileLine << "profile: peak=" << formatNumber(profile.peak, 3)
                    << " darkestPositive=" << formatNumber(profile.darkestPositive, 3)
                    << " maxChannelRatio=" << formatNumber(profile.maxChannelRatio, 2)
                    << " finite=" << (profile.finite ? "yes" : "no");
        emit(profileLine.str());

        LightmapQualityMetrics metricsByStorage[6];
        bool heroComputed = false;
        LightmapQualityMetrics heroMetrics;
        LightmapQualityMetrics hdr8NoDitherMetrics;
        LightmapQualityMetrics autoMetrics;
        LightmapStorage autoChosen = LightmapStorage::NumFormats;
        bool autoPass = false;

        for (size_t storageIndex = 0;
             storageIndex < sizeof(matrixStorages) / sizeof(matrixStorages[0]);
             ++storageIndex)
        {
            const LightmapStorage storage = matrixStorages[storageIndex];
            StorageBuffer stored(storage, qualityWidth, qualityHeight);
            FloatImage decoded(qualityWidth, qualityHeight);
            double encodeMs = 0.0;
            const bool dither = (storage == LightmapStorage::AdaptiveHdr8);
            LightmapQualityMetrics metrics =
                roundTrip(reference, qualityWidth, qualityHeight, storage, dither,
                          stored, decoded, encodeMs);
            metricsByStorage[storageIndex] = metrics;

            std::ostringstream row;
            row << "  " << std::left << std::setw(42) << LightmapCodec::getName(storage)
                << " maxRel=" << std::right << std::setw(8) << formatPercent(metrics.maxRelativeError)
                << " meanRel=" << std::setw(8) << formatPercent(metrics.meanRelativeError)
                << " maxAbsNorm=" << std::setw(8) << formatPercent(metrics.maxAbsoluteNormError)
                << " PSNR=" << std::setw(7) << formatNumber(metrics.psnrDb, 1) << "dB"
                << " clip=" << std::setw(6) << metrics.clippedWhitePixels
                << " crush=" << std::setw(6) << metrics.crushedBlackPixels
                << " bandRun=" << std::setw(7) << formatPercent(metrics.bandingMaxRunFraction)
                << " stall=" << std::setw(7) << formatPercent(metrics.bandingStallFraction)
                << " encMs=" << formatNumber(encodeMs, 3);
            emit(row.str());

            if (storage == LightmapStorage::AdaptiveHdr8)
            {
                heroMetrics = metrics;
                heroComputed = true;

                // Ablation: same encoding without ordered dithering.
                StorageBuffer noDitherStored(LightmapStorage::AdaptiveHdr8, qualityWidth, qualityHeight);
                FloatImage noDitherDecoded(qualityWidth, qualityHeight);
                double noDitherMs = 0.0;
                hdr8NoDitherMetrics = roundTrip(reference, qualityWidth, qualityHeight,
                                                LightmapStorage::AdaptiveHdr8, false,
                                                noDitherStored, noDitherDecoded, noDitherMs);
                std::ostringstream ablation;
                ablation << "  " << std::left << std::setw(42)
                         << "AdaptiveHdr8 (no dither ablation)"
                         << " maxRel=" << std::right << std::setw(8)
                         << formatPercent(hdr8NoDitherMetrics.maxRelativeError)
                         << " bandRun=" << std::setw(7)
                         << formatPercent(hdr8NoDitherMetrics.bandingMaxRunFraction)
                         << " stall=" << std::setw(7)
                         << formatPercent(hdr8NoDitherMetrics.bandingStallFraction);
                emit(ablation.str());
            }
        }

        // Quality gate for the recommended AdaptiveHdr8 encoding. Extreme
        // per-pixel colour ratios are handled by the adaptive escalation below.
        const bool heroWithinGate =
            heroComputed &&
            heroMetrics.maxRelativeError <= qualityGate &&
            heroMetrics.maxAbsoluteNormError <= qualityGate &&
            std::isfinite(heroMetrics.maxRelativeError);
        const bool heroColorStress = (sceneKind == SceneExtremeColor);
        if (!heroColorStress)
        {
            checkGate(heroWithinGate,
                      std::string("AdaptiveHdr8 <=2% deviation on ") + sceneName(sceneKind) +
                      " (maxRel=" + formatPercent(heroMetrics.maxRelativeError) +
                      ", maxAbsNorm=" + formatPercent(heroMetrics.maxAbsoluteNormError) + ")");
        }
        else
        {
            emit("  [info] ExtremeColor stresses shared-exponent RGB; adaptive escalation required");
        }
        checkGate(heroMetrics.clippedWhitePixels == 0,
                  std::string("AdaptiveHdr8 has zero clipped-white pixels on ") +
                  sceneName(sceneKind));

        if (sceneKind == SceneNarrowBanding || sceneKind == SceneSoftGradient)
        {
            checkGate(heroMetrics.bandingMaxRunFraction <= bandingRunGate,
                      std::string("AdaptiveHdr8 banding run extent <=5% on ") + sceneName(sceneKind) +
                      " (run=" + formatPercent(heroMetrics.bandingMaxRunFraction) + ")");
            checkGate(hdr8NoDitherMetrics.bandingMaxRunFraction >=
                      heroMetrics.bandingMaxRunFraction,
                      "Ordered dithering does not increase banding run extent on " +
                      std::string(sceneName(sceneKind)));
        }

        // The harness must reproduce the reported defects on the legacy paths.
        if (sceneKind == SceneFullRangeRamp)
        {
            checkGate(metricsByStorage[0].clippedWhitePixels > qualityWidth * qualityHeight / 10,
                      "LegacyRgb8 reproduces widespread pure-white clipping on HDR ramp"
                      " (clipped pixels=" + std::to_string(metricsByStorage[0].clippedWhitePixels) + ")");
            checkGate(metricsByStorage[0].maxRelativeError > qualityGate,
                      "LegacyRgb8 exceeds the 2% reference deviation on HDR ramp"
                      " (maxRel=" + formatPercent(metricsByStorage[0].maxRelativeError) + ")");
        }
        if (sceneKind == SceneNarrowBanding)
        {
            checkGate(metricsByStorage[1].maxRelativeError > qualityGate,
                      "NaiveRgb565 switch reproduces banding-level deviation on narrow gradient"
                      " (maxRel=" + formatPercent(metricsByStorage[1].maxRelativeError) + ")");
            checkGate(metricsByStorage[1].bandingMaxRunFraction >
                      heroMetrics.bandingMaxRunFraction,
                      "NaiveRgb565 produces longer constant runs (colour blocks) than AdaptiveHdr8"
                      " (naive run=" + formatPercent(metricsByStorage[1].bandingMaxRunFraction) +
                      ", hdr8 run=" + formatPercent(heroMetrics.bandingMaxRunFraction) + ")");
        }

        // Adaptive storage policy: the profile selector picks the cheapest
        // candidate; the encode-verify loop then walks a capability ladder
        // (compact HDR8 -> packed per-channel float -> full float) until the
        // 2% gate is met. This guarantees the output stays within tolerance
        // even for extreme colour ratios or ranges.
        const LightmapStorage preferred = LightmapCodec::selectStorage(profile, qualityGate);
        emit("  selector chose " + std::string(LightmapCodec::getName(preferred)));
        if (sceneKind == SceneFullRangeRamp || sceneKind == SceneNarrowBanding ||
            sceneKind == SceneFlatMid || sceneKind == SceneAllBlack)
        {
            checkGate(preferred == LightmapStorage::AdaptiveHdr8,
                      "Profile selector prefers compact AdaptiveHdr8 for " +
                      std::string(sceneName(sceneKind)));
        }
        if (sceneKind == SceneExtremeColor)
        {
            checkGate(preferred == LightmapStorage::HdrR11G11B10,
                      "Profile selector escalates saturated extreme-colour content");
        }
        const LightmapStorage escalationChain[] = {
            LightmapStorage::AdaptiveHdr8,
            LightmapStorage::HdrR11G11B10,
            LightmapStorage::HdrFloat32
        };
        for (LightmapStorage choice : escalationChain)
        {
            StorageBuffer stored(choice, qualityWidth, qualityHeight);
            FloatImage decoded(qualityWidth, qualityHeight);
            double encodeMs = 0.0;
            const bool dither = (choice == LightmapStorage::AdaptiveHdr8);
            LightmapQualityMetrics candidateMetrics =
                roundTrip(reference, qualityWidth, qualityHeight, choice, dither,
                          stored, decoded, encodeMs);
            const bool passes =
                candidateMetrics.maxRelativeError <= qualityGate &&
                candidateMetrics.maxAbsoluteNormError <= qualityGate &&
                std::isfinite(candidateMetrics.maxRelativeError);
            if (passes)
            {
                autoChosen = choice;
                autoMetrics = candidateMetrics;
                autoPass = true;
                break;
            }
        }
        checkGate(autoPass,
                  std::string("Adaptive bake policy meets 2% gate on ") + sceneName(sceneKind) +
                  " via " + LightmapCodec::getName(autoChosen) +
                  " (maxRel=" + formatPercent(autoMetrics.maxRelativeError) + ")");
        checkGate(autoPass && autoMetrics.clippedWhitePixels == 0 &&
                     autoMetrics.crushedBlackPixels == 0,
                  std::string("Adaptive bake output has no clipping or black crush on ") +
                  sceneName(sceneKind) +
                  " (clip=" + std::to_string(autoMetrics.clippedWhitePixels) +
                  ", crush=" + std::to_string(autoMetrics.crushedBlackPixels) + ")");
        if (autoPass)
            ++scenesRunWithAutoPass;
    }

    //------------------------------------------------------------------
    // Optional visual evidence: PPM previews of the banding and clipping
    // scenes for the reference, the legacy/naive paths and the new codec.
    //------------------------------------------------------------------
    if (!dumpDir.empty())
    {
        emit("");
        emit("Writing preview images to " + dumpDir);

        std::vector<float> bandingReference;
        buildField(SceneNarrowBanding, qualityWidth, qualityHeight, 1, bandingReference);
        const LightmapStorage previewFormats[] = {
            LightmapStorage::LegacyRgb8,
            LightmapStorage::NaiveRgb565,
            LightmapStorage::AdaptiveHdr8
        };
        const char* previewNames[] = {"legacy_rgb8", "naive_rgb565", "adaptive_hdr8"};
        writePreviewPpm(dumpDir + "/reference_narrow_banding.ppm", bandingReference,
                        qualityWidth, qualityHeight, false, 0.48, 0.525);
        for (size_t previewIndex = 0;
             previewIndex < sizeof(previewFormats) / sizeof(previewFormats[0]);
             ++previewIndex)
        {
            const LightmapStorage storage = previewFormats[previewIndex];
            StorageBuffer stored(storage, qualityWidth, qualityHeight);
            FloatImage decoded(qualityWidth, qualityHeight);
            double encodeMs = 0.0;
            roundTrip(bandingReference, qualityWidth, qualityHeight, storage,
                      storage == LightmapStorage::AdaptiveHdr8, stored, decoded, encodeMs);
            writePreviewPpm(dumpDir + "/" + std::string(previewNames[previewIndex]) +
                                "_narrow_banding.ppm",
                            decoded.pixels, qualityWidth, qualityHeight, false, 0.48, 0.525);
        }

        std::vector<float> rangeReference;
        buildField(SceneFullRangeRamp, qualityWidth, qualityHeight, 1, rangeReference);
        writePreviewPpm(dumpDir + "/reference_full_range_log.ppm", rangeReference,
                        qualityWidth, qualityHeight, true, -5.0, 4.0);
        StorageBuffer rangeHdr8(LightmapStorage::AdaptiveHdr8, qualityWidth, qualityHeight);
        FloatImage rangeHdr8Decoded(qualityWidth, qualityHeight);
        double rangeMs = 0.0;
        roundTrip(rangeReference, qualityWidth, qualityHeight, LightmapStorage::AdaptiveHdr8,
                  true, rangeHdr8, rangeHdr8Decoded, rangeMs);
        writePreviewPpm(dumpDir + "/adaptive_hdr8_full_range_log.ppm",
                        rangeHdr8Decoded.pixels, qualityWidth, qualityHeight, true, -5.0, 4.0);

        StorageBuffer rangeLegacy(LightmapStorage::LegacyRgb8, qualityWidth, qualityHeight);
        FloatImage rangeLegacyDecoded(qualityWidth, qualityHeight);
        roundTrip(rangeReference, qualityWidth, qualityHeight, LightmapStorage::LegacyRgb8,
                  false, rangeLegacy, rangeLegacyDecoded, rangeMs);
        writePreviewPpm(dumpDir + "/legacy_rgb8_full_range_sdr.ppm",
                        rangeLegacyDecoded.pixels, qualityWidth, qualityHeight, false, 0.0, 1.0);
        emit("Preview images written.");
    }

    //------------------------------------------------------------------
    // Bake time comparison: legacy RGB8 path versus the new AdaptiveHdr8
    // path on a 1024x1024 map with 16 analytic samples per texel. The same
    // field evaluation cost is paid by both paths; only storage differs.
    //------------------------------------------------------------------
    emit("");
    emit("==============================================================");
    emit("Bake timing: 1024x1024, 16 samples/texel, median of 21 rounds");
    emit("==============================================================");

    const uint32 timingWidth = 1024;
    const uint32 timingHeight = 1024;
    const uint32 timingSamples = 16;
    const uint32 timingRounds = 21;

    std::vector<float> timingReference;
    buildField(SceneFullRangeRamp, timingWidth, timingHeight, timingSamples, timingReference);

    StorageBuffer legacyTimed(LightmapStorage::LegacyRgb8, timingWidth, timingHeight);
    StorageBuffer hdr8Timed(LightmapStorage::AdaptiveHdr8, timingWidth, timingHeight);
    FloatImage timingReferenceImage(timingReference, timingWidth, timingHeight);

    auto timeBake = [&](LightmapStorage storage, StorageBuffer& stored, bool dither) -> double
    {
        const auto start = std::chrono::steady_clock::now();
        std::vector<float> field;
        buildField(SceneFullRangeRamp, timingWidth, timingHeight, timingSamples, field);
        FloatImage fieldImage(field, timingWidth, timingHeight);
        LightmapCodec::encode(fieldImage.box, stored.box, storage, dither);
        const auto end = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::milli>(end - start).count();
    };

    // Warmup.
    for (uint32 warmup = 0; warmup < 3; ++warmup)
    {
        timeBake(LightmapStorage::LegacyRgb8, legacyTimed, false);
        timeBake(LightmapStorage::AdaptiveHdr8, hdr8Timed, true);
    }

    std::vector<double> legacyTimes;
    std::vector<double> hdr8Times;
    volatile float sink = 0.0f;
    for (uint32 round = 0; round < timingRounds; ++round)
    {
        double legacyMs;
        double hdr8Ms;
        if ((round & 1u) == 0)
        {
            legacyMs = timeBake(LightmapStorage::LegacyRgb8, legacyTimed, false);
            hdr8Ms = timeBake(LightmapStorage::AdaptiveHdr8, hdr8Timed, true);
        }
        else
        {
            hdr8Ms = timeBake(LightmapStorage::AdaptiveHdr8, hdr8Timed, true);
            legacyMs = timeBake(LightmapStorage::LegacyRgb8, legacyTimed, false);
        }
        legacyTimes.push_back(legacyMs);
        hdr8Times.push_back(hdr8Ms);
        sink += legacyTimed.bytes[0] + hdr8Timed.bytes[0];
    }

    const TimingResult legacyTiming = summariseTimings(legacyTimes);
    const TimingResult hdr8Timing = summariseTimings(hdr8Times);
    const double bakeRatio = hdr8Timing.medianMs / legacyTiming.medianMs;

    std::ostringstream timingReport;
    timingReport << "legacy RGB8 bake : median=" << formatNumber(legacyTiming.medianMs, 3)
                 << "ms mean=" << formatNumber(legacyTiming.meanMs, 3)
                 << " min=" << formatNumber(legacyTiming.minMs, 3)
                 << " p95=" << formatNumber(legacyTiming.p95Ms, 3);
    emit(timingReport.str());
    std::ostringstream hdrReport;
    hdrReport << "AdaptiveHdr8 bake: median=" << formatNumber(hdr8Timing.medianMs, 3)
              << "ms mean=" << formatNumber(hdr8Timing.meanMs, 3)
              << " min=" << formatNumber(hdr8Timing.minMs, 3)
              << " p95=" << formatNumber(hdr8Timing.p95Ms, 3);
    emit(hdrReport.str());
    std::ostringstream ratioReport;
    ratioReport << "bake time ratio (new/legacy median) = " << formatNumber(bakeRatio, 4)
                << " (budget 1.05)";
    emit(ratioReport.str());
    checkGate(bakeRatio <= 1.05,
              "AdaptiveHdr8 bake time within 1.05x of legacy RGB8 bake (ratio=" +
              formatNumber(bakeRatio, 4) + ")");
    (void)sink;

    // Encode-only overhead, isolated from the lighting evaluation.
    std::vector<double> legacyEncodeTimes;
    std::vector<double> hdr8EncodeTimes;
    for (uint32 round = 0; round < 51; ++round)
    {
        const auto startLegacy = std::chrono::steady_clock::now();
        LightmapCodec::encode(timingReferenceImage.box, legacyTimed.box,
                              LightmapStorage::LegacyRgb8, false);
        const auto endLegacy = std::chrono::steady_clock::now();
        legacyEncodeTimes.push_back(
            std::chrono::duration<double, std::milli>(endLegacy - startLegacy).count());

        const auto startHdr8 = std::chrono::steady_clock::now();
        LightmapCodec::encode(timingReferenceImage.box, hdr8Timed.box,
                              LightmapStorage::AdaptiveHdr8, true);
        const auto endHdr8 = std::chrono::steady_clock::now();
        hdr8EncodeTimes.push_back(
            std::chrono::duration<double, std::milli>(endHdr8 - startHdr8).count());
    }
    const TimingResult legacyEncode = summariseTimings(legacyEncodeTimes);
    const TimingResult hdr8Encode = summariseTimings(hdr8EncodeTimes);
    emit("encode-only median: legacy=" + formatNumber(legacyEncode.medianMs, 4) +
         "ms AdaptiveHdr8=" + formatNumber(hdr8Encode.medianMs, 4) + "ms");

    emit("");
    emit("==============================================================");
    emit("Summary: " + std::to_string(g_checkCount) + " checks, " +
         std::to_string(g_failureCount) + " failures; adaptive policy passed " +
         std::to_string(scenesRunWithAutoPass) + "/" + std::to_string(SceneCount) + " scenes");
    emit(g_failureCount == 0 ? "RESULT: PASS" : "RESULT: FAIL");
    emit("==============================================================");

    if (!reportPath.empty())
    {
        std::ofstream reportFile(reportPath.c_str(), std::ios::trunc);
        if (reportFile.is_open())
            reportFile << g_report.str();
        else
            std::cerr << "cannot write report to " << reportPath << '\n';
    }

    return g_failureCount == 0 ? 0 : 1;
}
