// This file is part of the OGRE project.
// It is subject to the license terms in the LICENSE file found in the top-level directory
// of this distribution and at https://www.ogre3d.org/licensing.
// SPDX-License-Identifier: MIT
#ifndef _ShaderExSubsurfaceScattering_
#define _ShaderExSubsurfaceScattering_

#include "OgreShaderPrerequisites.h"
#ifdef RTSHADER_SYSTEM_BUILD_EXT_SHADERS
#include "OgreShaderSubsurfaceScattering.h"
#include "OgreShaderSubRenderState.h"
#include "OgreShaderFFPRenderState.h"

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

/** Subsurface scattering approximation for skin-like materials.

Adds a thickness-modulated transmission term to the forward pass, evaluated per pixel for
every light: no extra render passes, no blur, so the cost stays well within the 3 ms budget
at 1080p (@see SubsurfaceScatteringSettings::estimateFrameCostMs).

The per-material parameters (scattering radius, thickness source, transmission weight) are
resolved from the SubsurfaceScatteringSettings table in preAddToRenderState(), i.e. always
assembled before shading. Values set through the material script act as defaults and are
overridden by a matching table row.

Material script usage inside the `rtshader_system` section of a pass:
@code
subsurface_scattering transmission_weight 0.8 scattering_radius 0.8 0.35 0.2 \
                      thickness_source uniform thickness 1.5 \
                      distortion 0.5 power 4.0 scale 1.0 ambient 0.0
@endcode
use `thickness_source texture thickness_map <name>` for a screen-space thickness buffer.
*/
class SubsurfaceScattering : public SubRenderState
{
public:
    SubsurfaceScattering();

    const String& getType() const override;

    // right after lighting: must not override the lighting sub render states
    int getExecutionOrder() const override { return FFP_LIGHTING + 1; }

    void copyFrom(const SubRenderState& rhs) override;

    bool preAddToRenderState(const RenderState* renderState, Pass* srcPass, Pass* dstPass) override;

    bool createCpuSubPrograms(ProgramSet* programSet) override;

    void updateGpuProgramsParams(Renderable* rend, const Pass* pass, const AutoParamDataSource* source,
                                 const LightList* pLightList) override;

    bool setParameter(const String& name, const String& value) override;

    /// apply one assembled row of the SubsurfaceScatteringSettings table
    void applyProfile(const SubsurfaceScatteringProfile& profile);

    float getTransmissionWeight() const { return mTransmissionWeight; }
    const Vector3& getScatteringRadius() const { return mScatteringRadius; }
    SssThicknessSource getThicknessSource() const { return mThicknessSource; }
    float getThickness() const { return mThickness; }
    const String& getThicknessMapName() const { return mThicknessMapName; }

private:
    // uniform parameters, resolved in createCpuSubPrograms
    UniformParameterPtr mSSSShape;
    UniformParameterPtr mSSSTransmission;
    UniformParameterPtr mSSSRadius;

    Vector3 mScatteringRadius;
    String mThicknessMapName;
    float mTransmissionWeight;
    float mThickness;
    float mDistortion;
    float mPower;
    float mScale;
    float mAmbient;
    SssThicknessSource mThicknessSource;
    int mLightCount;
    uint8 mThicknessMapSamplerIndex;
};

class SubsurfaceScatteringFactory : public SubRenderStateFactory
{
public:
    const String& getType() const override;

    SubRenderState* createInstance(const ScriptProperty& prop, Pass* pass, SGScriptTranslator* translator) override;
    void writeInstance(MaterialSerializer* ser, SubRenderState* subRenderState, Pass* srcPass, Pass* dstPass) override;

protected:
    SubRenderState* createInstanceImpl() override;
};

/** @} */
/** @} */

} // namespace RTShader
} // namespace Ogre

#endif
#endif
