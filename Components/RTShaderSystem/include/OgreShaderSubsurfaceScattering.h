// This file is part of the OGRE project.
// It is subject to the license terms in the LICENSE file found in the top-level directory
// of this distribution and at https://www.ogre3d.org/licensing.
// SPDX-License-Identifier: MIT
#ifndef _ShaderSubsurfaceScattering_
#define _ShaderSubsurfaceScattering_

#include "OgreShaderPrerequisites.h"
#include "OgreVector3.h"

#include <map>

namespace Ogre
{
namespace RTShader
{

/** \addtogroup Optional
 *  @{
 */
/** \addtogroup RTShader
 *  @{
 */

/// Where the per-pixel thickness used by the subsurface scattering approximation comes from.
enum class SssThicknessSource : uint8
{
    Uniform, ///< constant thickness taken from the profile
    Texture  ///< screen-space thickness buffer, sampled with the fragment position
};

/** One row of the subsurface scattering table: material -> scattering radius, thickness source,
 *  transmission weight (plus the shaping parameters of the transmission term).
 *
 *  All values are plain data so that a given table always assembles into the same GPU
 *  constants (reproducible parameters).
 */
struct SubsurfaceScatteringProfile
{
    String materialName;                              ///< 材质: name of the material this row applies to
    Vector3 scatteringRadius{0.5f, 0.3f, 0.2f};       ///< 散射半径: per-channel scattering radius
    SssThicknessSource thicknessSource = SssThicknessSource::Uniform; ///< 厚度来源
    float transmissionWeight = 0.0f;                  ///< 透射权重: [0, 1]

    float thickness = 1.0f;   ///< uniform thickness, also the fallback when the thickness buffer is missing
    String thicknessTexture;  ///< screen-space thickness buffer (Texture source only)

    float distortion = 0.5f;  ///< normal distortion of the transmission lobe
    float power = 4.0f;       ///< sharpness of the transmission lobe
    float scale = 1.0f;       ///< scale of the transmission lobe
    float ambient = 0.0f;     ///< light-independent transmission

    bool operator==(const SubsurfaceScatteringProfile& rhs) const
    {
        return materialName == rhs.materialName && scatteringRadius == rhs.scatteringRadius &&
               thicknessSource == rhs.thicknessSource && transmissionWeight == rhs.transmissionWeight &&
               thickness == rhs.thickness && thicknessTexture == rhs.thicknessTexture &&
               distortion == rhs.distortion && power == rhs.power && scale == rhs.scale &&
               ambient == rhs.ambient;
    }
    bool operator!=(const SubsurfaceScatteringProfile& rhs) const { return !(*this == rhs); }
};

/** The material -> (scattering radius, thickness source, transmission weight) table that is
 *  assembled before shading and consumed by the SubsurfaceScattering sub render state.
 *
 *  Usage: fill the table with setProfile(), then call assemble() once per frame before
 *  rendering. Assembly is deterministic: the same table contents always produce the same
 *  assembled snapshot, the same fingerprint and therefore the same GPU constants.
 *  If the table is modified after assemble(), it is re-assembled lazily before the next use.
 */
class _OgreRTSSExport SubsurfaceScatteringSettings : public RTShaderSystemAlloc
{
public:
    /// Performance gate: the scattering computation must stay within this budget per frame at 1080p.
    static constexpr float FRAME_BUDGET_MS = 3.0f;

    static SubsurfaceScatteringSettings& getSingleton();

    /** Add or replace the profile row for SubsurfaceScatteringProfile::materialName.
     *  Invalidates the assembly.
     */
    void setProfile(const SubsurfaceScatteringProfile& profile);
    /// Remove the row for the given material. Invalidates the assembly.
    bool removeProfile(const String& materialName);
    /// Remove all rows. Invalidates the assembly.
    void clear();

    /// The raw (unassembled) row, or NULL if the material has none.
    const SubsurfaceScatteringProfile* getProfile(const String& materialName) const;
    size_t getProfileCount() const { return mProfiles.size(); }

    /** Bake the table into the immutable snapshot used for shading.
     *  Sanitises each row (clamps weights, degrades a Texture source without a texture to
     *  the uniform fallback) and recomputes the fingerprint. Deterministic: independent of
     *  insertion order and of previous revisions.
     */
    void assemble();
    bool isAssembled() const { return mAssembled; }
    /// Incremented by every assemble(); identifies the assembled snapshot.
    uint32 getRevision() const { return mRevision; }
    /** Deterministic hash of the assembled snapshot. Two tables with the same contents have
     *  the same fingerprint, so GPU parameters are reproducible across runs.
     */
    uint64 getFingerprint() const { return mFingerprint; }

    /** The assembled row for the given material, or NULL if the material has none.
     *  Assembles lazily if the table was modified after the last assemble(), so the snapshot
     *  is always up to date before shading.
     */
    const SubsurfaceScatteringProfile* getAssembledProfile(const String& materialName) const;

    /** @name CPU reference of the shader math
     *  These functions mirror SGXLib_SubsurfaceScattering.glsl exactly and are used to
     *  verify the boundary behaviour on the CPU.
     *  @{
     */
    /** Transmission term along the light direction.
     *  Strongest for back-lighting (toLight pointing away from the viewer), 0 for front
     *  lighting. All direction vectors must be normalised.
     */
    static float computeTransmissionTerm(const Vector3& normal, const Vector3& toLight, const Vector3& toView,
                                         float distortion, float power, float scale);
    /** Thickness response: 1 - exp(-thickness * radius) per channel.
     *  Exactly Vector3::ZERO for thickness <= 0, so zero-thickness surfaces transmit nothing.
     *  A larger scattering radius lets more light through.
     */
    static Vector3 computeThicknessResponse(float thickness, const Vector3& scatteringRadius);
    /** Analytic cost model of the per-pixel scattering computation.
     *  The implementation adds no extra render passes; the cost is a fixed number of ALU
     *  operations plus one optional texture fetch per pixel and light.
     *  @param pixelCount e.g. 1920 * 1080 for 1080p
     *  @param lightCount number of lights evaluated per pixel
     *  @param gpuFlopsPerSecond sustained ALU throughput of the target GPU
     *  @return estimated milliseconds per frame for the scattering computation
     */
    static double estimateFrameCostMs(uint32 pixelCount, uint32 lightCount, double gpuFlopsPerSecond);
    /** @} */

private:
    SubsurfaceScatteringSettings() = default;

    std::map<String, SubsurfaceScatteringProfile> mProfiles;
    std::map<String, SubsurfaceScatteringProfile> mAssembledProfiles;
    bool mAssembled = false;
    uint32 mRevision = 0;
    uint64 mFingerprint = 0;
};

/** @} */
/** @} */

} // namespace RTShader
} // namespace Ogre

#endif
