// This file is part of the OGRE project.
// It is subject to the license terms in the LICENSE file found in the top-level directory
// of this distribution and at https://www.ogre3d.org/licensing.
// SPDX-License-Identifier: MIT
#include "OgreShaderPrecompiledHeaders.h"
#ifdef RTSHADER_SYSTEM_BUILD_EXT_SHADERS

namespace Ogre
{
namespace RTShader
{

/************************************************************************/
/*                                                                      */
/************************************************************************/
const String SRS_SUBSURFACE_SCATTERING = "SubsurfaceScattering";

//-----------------------------------------------------------------------
SubsurfaceScattering::SubsurfaceScattering()
    : mScatteringRadius(0.5f, 0.3f, 0.2f), mTransmissionWeight(0.0f), mThickness(1.0f), mDistortion(0.5f),
      mPower(4.0f), mScale(1.0f), mAmbient(0.0f), mThicknessSource(SssThicknessSource::Uniform), mLightCount(0),
      mThicknessMapSamplerIndex(0)
{
}

//-----------------------------------------------------------------------
const String& SubsurfaceScattering::getType() const { return SRS_SUBSURFACE_SCATTERING; }

//-----------------------------------------------------------------------
void SubsurfaceScattering::applyProfile(const SubsurfaceScatteringProfile& profile)
{
    mScatteringRadius = profile.scatteringRadius;
    mTransmissionWeight = profile.transmissionWeight;
    mThicknessSource = profile.thicknessSource;
    mThickness = profile.thickness;
    mThicknessMapName = profile.thicknessTexture;
    mDistortion = profile.distortion;
    mPower = profile.power;
    mScale = profile.scale;
    mAmbient = profile.ambient;
}

//-----------------------------------------------------------------------
bool SubsurfaceScattering::preAddToRenderState(const RenderState* renderState, Pass* srcPass, Pass* dstPass)
{
    if (!srcPass->getLightingEnabled())
        return false;

    mLightCount = renderState->getLightCount();

    // Case this pass should run once per light(s) -> override the light policy.
    if (srcPass->getIteratePerLight())
    {
        mLightCount = srcPass->getLightCountPerIteration();
    }

    if (srcPass->getMaxSimultaneousLights() == 0)
    {
        mLightCount = 0;
    }

    // assemble the material -> (scattering radius, thickness source, transmission weight)
    // table before shading; a matching row overrides the script defaults
    auto& settings = SubsurfaceScatteringSettings::getSingleton();
    if (auto profile = settings.getAssembledProfile(srcPass->getParent()->getParent()->getName()))
        applyProfile(*profile);

    // thickness buffer missing -> fall back to the uniform thickness
    if (mThicknessSource == SssThicknessSource::Texture && mThicknessMapName.empty())
        mThicknessSource = SssThicknessSource::Uniform;

    if (mThicknessSource == SssThicknessSource::Texture)
    {
        dstPass->createTextureUnitState(mThicknessMapName);
        mThicknessMapSamplerIndex = dstPass->getNumTextureUnitStates() - 1;
    }

    return true;
}

//-----------------------------------------------------------------------
bool SubsurfaceScattering::createCpuSubPrograms(ProgramSet* programSet)
{
    Program* vsProgram = programSet->getCpuProgram(GPT_VERTEX_PROGRAM);
    Function* vsMain = vsProgram->getEntryPointFunction();
    Program* psProgram = programSet->getCpuProgram(GPT_FRAGMENT_PROGRAM);
    Function* psMain = psProgram->getEntryPointFunction();

    vsProgram->addDependency(FFP_LIB_TRANSFORM);
    psProgram->addDependency("SGXLib_SubsurfaceScattering");

    // the lighting sub render states may have defined this already; match the exact
    // define name (SHADOWLIGHT_COUNT must not count as LIGHT_COUNT)
    const String& defines = psProgram->getPreprocessorDefines();
    auto lightCountPos = defines.find("LIGHT_COUNT=");
    bool hasLightCount = lightCountPos != String::npos && (lightCountPos == 0 || defines[lightCountPos - 1] == ',');
    if (!hasLightCount)
        psProgram->addPreprocessorDefines(StringUtil::format("LIGHT_COUNT=%d", mLightCount));

    // resolve view position
    auto vsInPosition = vsMain->getLocalParameter(Parameter::SPC_POSITION_OBJECT_SPACE);
    if (!vsInPosition)
        vsInPosition = vsMain->resolveInputParameter(Parameter::SPC_POSITION_OBJECT_SPACE);
    auto vsOutViewPos = vsMain->resolveOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
    auto viewPos = psMain->resolveInputParameter(vsOutViewPos);
    auto worldViewMatrix = vsProgram->resolveParameter(GpuProgramParameters::ACT_WORLDVIEW_MATRIX);

    // resolve normal
    auto viewNormal = psMain->getLocalParameter(Parameter::SPC_NORMAL_VIEW_SPACE);
    ParameterPtr vsInNormal, vsOutNormal;
    if (!viewNormal)
    {
        vsInNormal = vsMain->resolveInputParameter(Parameter::SPC_NORMAL_OBJECT_SPACE);
        vsOutNormal = vsMain->resolveOutputParameter(Parameter::SPC_NORMAL_VIEW_SPACE);
        viewNormal = psMain->resolveInputParameter(vsOutNormal);
    }

    auto vstage = vsMain->getStage(FFP_VS_LIGHTING);
    vstage.callFunction(FFP_FUNC_TRANSFORM, worldViewMatrix, vsInPosition, vsOutViewPos);
    if (vsOutNormal)
    {
        auto worldViewITMatrix = vsProgram->resolveParameter(GpuProgramParameters::ACT_NORMAL_MATRIX);
        vstage.callBuiltin("mul", worldViewITMatrix, vsInNormal, vsOutNormal);
        vstage.callBuiltin("normalize", vsOutNormal, vsOutNormal);
    }

    // fragment stage: after all lighting, before fog
    auto fstage = psMain->getStage(FFP_PS_PBR_LIGHTING_BEGIN);

    std::vector<Operand> params;

    // screen-space thickness from a thickness buffer, if available
    auto vsOutProjPos = vsMain->getOutputParameter(Parameter::SPC_POSITION_PROJECTIVE_SPACE);
    bool hasThicknessMap = mThicknessSource == SssThicknessSource::Texture && vsOutProjPos;
    if (hasThicknessMap)
    {
        psProgram->addPreprocessorDefines("SSS_THICKNESS_MAP");
        auto thicknessMap = psProgram->resolveParameter(GCT_SAMPLER2D, "sssThicknessMap", mThicknessMapSamplerIndex);
        auto fragCoord = psMain->resolveInputParameter(vsOutProjPos);
        auto viewportSize = psProgram->resolveParameter(GpuProgramParameters::ACT_VIEWPORT_SIZE);
        params.insert(params.end(), {In(thicknessMap), In(fragCoord).xy(), In(viewportSize)});
    }

    if (mLightCount > 0)
    {
        auto lightPos = psProgram->resolveParameter(GpuProgramParameters::ACT_LIGHT_POSITION_VIEW_SPACE_ARRAY,
                                                    mLightCount);
        auto lightDiffuse =
            psProgram->resolveParameter(GpuProgramParameters::ACT_LIGHT_DIFFUSE_COLOUR_POWER_SCALED_ARRAY, mLightCount);
        auto lightAtten = psProgram->resolveParameter(GpuProgramParameters::ACT_LIGHT_ATTENUATION_ARRAY, mLightCount);
        auto lightDir =
            psProgram->resolveParameter(GpuProgramParameters::ACT_LIGHT_DIRECTION_VIEW_SPACE_ARRAY, mLightCount);
        auto spotParams = psProgram->resolveParameter(GpuProgramParameters::ACT_SPOTLIGHT_PARAMS_ARRAY, mLightCount);
        params.insert(params.end(),
                      {In(lightPos), In(lightDiffuse), In(lightAtten), In(lightDir), In(spotParams)});
    }

    mSSSShape = psProgram->resolveParameter(GCT_FLOAT4, "sssShape");
    mSSSTransmission = psProgram->resolveParameter(GCT_FLOAT4, "sssTransmission");
    mSSSRadius = psProgram->resolveParameter(GCT_FLOAT4, "sssRadius");

    auto outDiffuse = psMain->resolveOutputParameter(Parameter::SPC_COLOR_DIFFUSE);

    params.insert(params.end(), {In(viewNormal), In(viewPos), In(mSSSShape), In(mSSSTransmission),
                                 In(mSSSRadius).xyz(), InOut(outDiffuse).xyz()});

    fstage.callFunction("SGX_SubsurfaceScattering", params);

    return true;
}

//-----------------------------------------------------------------------
void SubsurfaceScattering::updateGpuProgramsParams(Renderable* rend, const Pass* pass,
                                                   const AutoParamDataSource* source, const LightList* pLightList)
{
    if (mSSSShape)
        mSSSShape->setGpuParameter(Vector4(mDistortion, mPower, mScale, mAmbient));
    if (mSSSTransmission)
        mSSSTransmission->setGpuParameter(
            Vector4(mTransmissionWeight, mThickness, mThicknessSource == SssThicknessSource::Texture ? 1.0f : 0.0f,
                    0.0f));
    if (mSSSRadius)
        mSSSRadius->setGpuParameter(Vector4(mScatteringRadius.x, mScatteringRadius.y, mScatteringRadius.z, 0.0f));
}

//-----------------------------------------------------------------------
void SubsurfaceScattering::copyFrom(const SubRenderState& rhs)
{
    const SubsurfaceScattering& rhsSss = static_cast<const SubsurfaceScattering&>(rhs);
    mScatteringRadius = rhsSss.mScatteringRadius;
    mThicknessMapName = rhsSss.mThicknessMapName;
    mTransmissionWeight = rhsSss.mTransmissionWeight;
    mThickness = rhsSss.mThickness;
    mDistortion = rhsSss.mDistortion;
    mPower = rhsSss.mPower;
    mScale = rhsSss.mScale;
    mAmbient = rhsSss.mAmbient;
    mThicknessSource = rhsSss.mThicknessSource;
    mLightCount = rhsSss.mLightCount;
    mThicknessMapSamplerIndex = rhsSss.mThicknessMapSamplerIndex;
}

//-----------------------------------------------------------------------
bool SubsurfaceScattering::setParameter(const String& name, const String& value)
{
    if (name == "scattering_radius")
        return StringConverter::parse(value, mScatteringRadius);
    if (name == "transmission_weight")
        return StringConverter::parse(value, mTransmissionWeight);
    if (name == "thickness")
        return StringConverter::parse(value, mThickness);
    if (name == "distortion")
        return StringConverter::parse(value, mDistortion);
    if (name == "power")
        return StringConverter::parse(value, mPower);
    if (name == "scale")
        return StringConverter::parse(value, mScale);
    if (name == "ambient")
        return StringConverter::parse(value, mAmbient);
    if (name == "thickness_map" && !value.empty())
    {
        mThicknessMapName = value;
        return true;
    }
    if (name == "thickness_source")
    {
        if (value == "uniform")
        {
            mThicknessSource = SssThicknessSource::Uniform;
            return true;
        }
        if (value == "texture")
        {
            mThicknessSource = SssThicknessSource::Texture;
            return true;
        }
        return false;
    }

    return false;
}

//-----------------------------------------------------------------------
const String& SubsurfaceScatteringFactory::getType() const { return SRS_SUBSURFACE_SCATTERING; }

//-----------------------------------------------------------------------
SubRenderState* SubsurfaceScatteringFactory::createInstance(const ScriptProperty& prop, Pass* pass,
                                                            SGScriptTranslator* translator)
{
    if (prop.name != "subsurface_scattering")
        return NULL;

    auto subRenderState = createOrRetrieveInstance(translator);

    // key/value pairs; scattering_radius takes three values
    for (size_t i = 0; i < prop.values.size();)
    {
        const String& key = prop.values[i];
        if (key == "scattering_radius" && i + 3 < prop.values.size())
        {
            if (!subRenderState->setParameter(
                    key, prop.values[i + 1] + " " + prop.values[i + 2] + " " + prop.values[i + 3]))
                translator->emitError(key);
            i += 4;
            continue;
        }
        if (i + 1 < prop.values.size() &&
            (key == "transmission_weight" || key == "thickness" || key == "distortion" || key == "power" ||
             key == "scale" || key == "ambient" || key == "thickness_map" || key == "thickness_source"))
        {
            if (!subRenderState->setParameter(key, prop.values[i + 1]))
                translator->emitError(key);
            i += 2;
            continue;
        }

        translator->emitError(key);
        ++i;
    }

    return subRenderState;
}

//-----------------------------------------------------------------------
void SubsurfaceScatteringFactory::writeInstance(MaterialSerializer* ser, SubRenderState* subRenderState, Pass* srcPass,
                                                Pass* dstPass)
{
    auto sss = static_cast<SubsurfaceScattering*>(subRenderState);

    ser->writeAttribute(4, "subsurface_scattering");
    ser->writeValue("transmission_weight");
    ser->writeValue(StringConverter::toString(sss->getTransmissionWeight()));
    ser->writeValue("scattering_radius");
    const auto& radius = sss->getScatteringRadius();
    ser->writeValue(StringConverter::toString(radius.x));
    ser->writeValue(StringConverter::toString(radius.y));
    ser->writeValue(StringConverter::toString(radius.z));
    ser->writeValue("thickness_source");
    ser->writeValue(sss->getThicknessSource() == SssThicknessSource::Texture ? "texture" : "uniform");
    if (!sss->getThicknessMapName().empty())
    {
        ser->writeValue("thickness_map");
        ser->writeValue(sss->getThicknessMapName());
    }
    ser->writeValue("thickness");
    ser->writeValue(StringConverter::toString(sss->getThickness()));
}

//-----------------------------------------------------------------------
SubRenderState* SubsurfaceScatteringFactory::createInstanceImpl() { return OGRE_NEW SubsurfaceScattering; }

} // namespace RTShader
} // namespace Ogre

#endif
