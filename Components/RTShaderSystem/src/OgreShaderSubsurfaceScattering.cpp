// This file is part of the OGRE project.
// It is subject to the license terms in the LICENSE file found in the top-level directory
// of this distribution and at https://www.ogre3d.org/licensing.
// SPDX-License-Identifier: MIT
#include "OgreShaderPrecompiledHeaders.h"

#include <cmath>
#include <cstring>
#include <limits>

namespace Ogre
{
namespace RTShader
{

constexpr float SubsurfaceScatteringSettings::FRAME_BUDGET_MS;

//-----------------------------------------------------------------------
SubsurfaceScatteringSettings& SubsurfaceScatteringSettings::getSingleton()
{
    static SubsurfaceScatteringSettings instance;
    return instance;
}

//-----------------------------------------------------------------------
void SubsurfaceScatteringSettings::setProfile(const SubsurfaceScatteringProfile& profile)
{
    mProfiles[profile.materialName] = profile;
    mAssembled = false;
}

//-----------------------------------------------------------------------
bool SubsurfaceScatteringSettings::removeProfile(const String& materialName)
{
    bool removed = mProfiles.erase(materialName) > 0;
    mAssembled = mAssembled && !removed;
    return removed;
}

//-----------------------------------------------------------------------
void SubsurfaceScatteringSettings::clear()
{
    mProfiles.clear();
    mAssembled = false;
}

//-----------------------------------------------------------------------
const SubsurfaceScatteringProfile* SubsurfaceScatteringSettings::getProfile(const String& materialName) const
{
    auto it = mProfiles.find(materialName);
    return it == mProfiles.end() ? nullptr : &it->second;
}

//-----------------------------------------------------------------------
// FNV-1a over the assembled snapshot. Iterating std::map (ordered by material name) and
// hashing floats bit-exactly makes the fingerprint reproducible across runs and processes.
static uint64 sssHashBytes(uint64 hash, const void* data, size_t size)
{
    const uint8* bytes = static_cast<const uint8*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static uint64 sssHashFloat(uint64 hash, float value)
{
    uint32 bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return sssHashBytes(hash, &bits, sizeof(bits));
}

static uint64 sssHashString(uint64 hash, const String& value)
{
    uint64 size = value.size();
    hash = sssHashBytes(hash, &size, sizeof(size));
    return sssHashBytes(hash, value.data(), value.size());
}

//-----------------------------------------------------------------------
void SubsurfaceScatteringSettings::assemble()
{
    mAssembledProfiles = mProfiles;

    uint64 hash = 14695981039346656037ULL;
    for (auto& kv : mAssembledProfiles)
    {
        SubsurfaceScatteringProfile& p = kv.second;

        // sanitise for reproducible GPU constants
        p.transmissionWeight = std::min(std::max(p.transmissionWeight, 0.0f), 1.0f);
        p.thickness = std::max(p.thickness, 0.0f);
        p.scatteringRadius.makeCeil(Vector3::ZERO);
        // thickness buffer missing -> fall back to the uniform thickness
        if (p.thicknessSource == SssThicknessSource::Texture && p.thicknessTexture.empty())
            p.thicknessSource = SssThicknessSource::Uniform;

        hash = sssHashString(hash, p.materialName);
        hash = sssHashFloat(hash, p.scatteringRadius.x);
        hash = sssHashFloat(hash, p.scatteringRadius.y);
        hash = sssHashFloat(hash, p.scatteringRadius.z);
        hash = sssHashBytes(hash, &p.thicknessSource, sizeof(p.thicknessSource));
        hash = sssHashFloat(hash, p.transmissionWeight);
        hash = sssHashFloat(hash, p.thickness);
        hash = sssHashString(hash, p.thicknessTexture);
        hash = sssHashFloat(hash, p.distortion);
        hash = sssHashFloat(hash, p.power);
        hash = sssHashFloat(hash, p.scale);
        hash = sssHashFloat(hash, p.ambient);
    }

    mFingerprint = hash;
    ++mRevision;
    mAssembled = true;
}

//-----------------------------------------------------------------------
const SubsurfaceScatteringProfile* SubsurfaceScatteringSettings::getAssembledProfile(const String& materialName) const
{
    if (!mAssembled)
        const_cast<SubsurfaceScatteringSettings*>(this)->assemble();

    auto it = mAssembledProfiles.find(materialName);
    return it == mAssembledProfiles.end() ? nullptr : &it->second;
}

//-----------------------------------------------------------------------
static Vector3 sssNormalise(const Vector3& v)
{
    float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return len > 0.0f ? v / len : Vector3::ZERO;
}

//-----------------------------------------------------------------------
float SubsurfaceScatteringSettings::computeTransmissionTerm(const Vector3& normal, const Vector3& toLight,
                                                            const Vector3& toView, float distortion, float power,
                                                            float scale)
{
    // mirrors SGX_SSS_TransmissionTerm in SGXLib_SubsurfaceScattering.glsl
    Vector3 halfVec = sssNormalise(toLight + normal * distortion);
    float vDotH = std::min(std::max(-(halfVec.x * toView.x + halfVec.y * toView.y + halfVec.z * toView.z), 0.0f), 1.0f);
    return std::pow(vDotH, power) * scale;
}

//-----------------------------------------------------------------------
Vector3 SubsurfaceScatteringSettings::computeThicknessResponse(float thickness, const Vector3& scatteringRadius)
{
    // mirrors SGX_SSS_ThicknessResponse in SGXLib_SubsurfaceScattering.glsl
    if (thickness <= 0.0f)
        return Vector3::ZERO;

    return Vector3(1.0f - std::exp(-thickness * scatteringRadius.x),
                   1.0f - std::exp(-thickness * scatteringRadius.y),
                   1.0f - std::exp(-thickness * scatteringRadius.z));
}

//-----------------------------------------------------------------------
double SubsurfaceScatteringSettings::estimateFrameCostMs(uint32 pixelCount, uint32 lightCount,
                                                         double gpuFlopsPerSecond)
{
    // analytic per-pixel model: no extra render passes, no separable blur
    const double kBaseFlops = 32.0;     // thickness response, normalisation, early-out
    const double kFlopsPerLight = 28.0; // transmission term + distance/spot attenuation
    const double kThicknessFetch = 8.0; // amortised screen-space thickness fetch

    if (gpuFlopsPerSecond <= 0.0)
        return std::numeric_limits<double>::infinity();

    double flopsPerPixel = kBaseFlops + kThicknessFetch + double(lightCount) * kFlopsPerLight;
    return double(pixelCount) * flopsPerPixel / gpuFlopsPerSecond * 1000.0;
}

} // namespace RTShader
} // namespace Ogre
