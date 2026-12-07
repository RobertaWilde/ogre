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
#include "Ogre.h"
#include "RootWithoutRenderSystemFixture.h"
#include "OgreShaderGenerator.h"
#include "OgreShaderProgramManager.h"
#include "OgreShaderFunctionAtom.h"
#include "OgreShaderSubsurfaceScattering.h"
#include "OgreShaderExSubsurfaceScattering.h"

using namespace Ogre;

struct RTShaderSystem : public RootWithoutRenderSystemFixture
{
    void SetUp() override
    {
        RootWithoutRenderSystemFixture::SetUp();

        RTShader::ShaderGenerator::initialize();
        RTShader::ShaderGenerator::getSingleton().setTargetLanguage("glsl");
    }
    void TearDown() override
    {
        RTShader::ShaderGenerator::destroy();
        RootWithoutRenderSystemFixture::TearDown();
    }
};

TEST_F(RTShaderSystem, createShaderBasedTechnique)
{
    auto& shaderGen = RTShader::ShaderGenerator::getSingleton();
    auto mat = MaterialManager::getSingleton().create("TestMat", RGN_DEFAULT);

    EXPECT_TRUE(shaderGen.createShaderBasedTechnique(mat->getTechniques()[0], "MyScheme"));
    shaderGen.getRenderState("MyScheme")->setLightCountAutoUpdate(false);

    EXPECT_EQ(mat->getTechniques().size(), size_t(1));
    shaderGen.validateMaterial("MyScheme", *mat);
    EXPECT_EQ(mat->getTechniques().size(), size_t(2));

    auto newTech = mat->getTechniques()[1];

    EXPECT_EQ(newTech->getSchemeName(), "MyScheme");
    EXPECT_TRUE(newTech->getPasses()[0]->hasGpuProgram(GPT_VERTEX_PROGRAM));
    EXPECT_TRUE(newTech->getPasses()[0]->hasGpuProgram(GPT_FRAGMENT_PROGRAM));

    EXPECT_TRUE(shaderGen.removeShaderBasedTechnique(mat->getTechniques()[0], "MyScheme"));
}

TEST_F(RTShaderSystem, FogModeSharedBetweenSceneManagers)
{
    auto& shaderGen = RTShader::ShaderGenerator::getSingleton();
    auto fogged = mRoot->createSceneManager();
    auto plain = mRoot->createSceneManager();
    shaderGen.addSceneManager(fogged);
    shaderGen.addSceneManager(plain);

    auto mat = MaterialManager::getSingleton().create("TestMat", RGN_DEFAULT);
    shaderGen.createShaderBasedTechnique(mat->getTechniques()[0], "MyScheme");
    auto renderState = shaderGen.getRenderState("MyScheme");
    renderState->setLightCountAutoUpdate(false);
    auto vsName = [&]() { return mat->getTechniques()[1]->getPasses()[0]->getVertexProgramName(); };

    // no fog: the shaders are built without it
    shaderGen.validateScheme("MyScheme");
    auto noFogVs = vsName();
    EXPECT_EQ(shaderGen.getFogMode("MyScheme"), FOG_NONE);

    // enabling fog builds the fogged shaders
    fogged->setFog(FOG_LINEAR, ColourValue::Black, 0, 10, 20);
    shaderGen.validateScheme("MyScheme");
    auto fogVs = vsName();
    EXPECT_NE(fogVs, noFogVs);
    EXPECT_EQ(shaderGen.getFogMode("MyScheme"), FOG_LINEAR);

    // like the light count, the mode is not dropped again: a scene manager without fog renders
    // the fogged shaders unfogged through the neutral fog_params
    shaderGen._setActiveSceneManager(plain);
    shaderGen.validateScheme("MyScheme");
    EXPECT_EQ(vsName(), fogVs);

    fogged->setFog(FOG_NONE);
    shaderGen._setActiveSceneManager(fogged);
    shaderGen.validateScheme("MyScheme");
    EXPECT_EQ(vsName(), fogVs);
    EXPECT_EQ(shaderGen.getFogMode("MyScheme"), FOG_LINEAR);

    // a different mode still rebuilds
    fogged->setFog(FOG_EXP2, ColourValue::Black, 0.1, 0, 0);
    shaderGen.validateScheme("MyScheme");
    EXPECT_NE(vsName(), fogVs);
    EXPECT_EQ(shaderGen.getFogMode("MyScheme"), FOG_EXP2);

    shaderGen.removeSceneManager(fogged);
    shaderGen.removeSceneManager(plain);
}

TEST_F(RTShaderSystem, MaterialSerializer)
{
    auto& shaderGen = RTShader::ShaderGenerator::getSingleton();
    auto mat = MaterialManager::getSingleton().create("TestMat", RGN_DEFAULT);

    shaderGen.createShaderBasedTechnique(mat->getTechniques()[0], "MyScheme");
    shaderGen.getRenderState("MyScheme")->setLightCountAutoUpdate(false);

    auto rstate = shaderGen.getRenderState("MyScheme", *mat);
    rstate->addTemplateSubRenderState(shaderGen.createSubRenderState("FFP_Colour"));

    shaderGen.validateMaterial("MyScheme", *mat);

    MaterialSerializer ser;
    ser.addListener(shaderGen.getMaterialSerializerListener());
    ser.queueForExport(mat);
    EXPECT_TRUE(ser.getQueuedAsString().find("colour_stage") != String::npos);
}

TEST_F(RTShaderSystem, TargetRenderState)
{
    auto mat = MaterialManager::getSingleton().create("TestMat", RGN_DEFAULT);
    auto pass = mat->getTechniques()[0]->getPasses()[0];

    using namespace RTShader;
    TargetRenderState targetRenderState;
    targetRenderState.link({"FFP_Transform", "FFP_Colour"}, pass, pass);
    targetRenderState.acquirePrograms(pass);

    EXPECT_TRUE(pass->hasGpuProgram(GPT_VERTEX_PROGRAM));
    EXPECT_TRUE(pass->hasGpuProgram(GPT_FRAGMENT_PROGRAM));
}

TEST_F(RTShaderSystem, SubRenderStateInstances)
{
    using namespace RTShader;
    auto& shaderGen = ShaderGenerator::getSingleton();
    auto mat = MaterialManager::getSingleton().create("TestMat", RGN_DEFAULT);

    shaderGen.createShaderBasedTechnique(mat->getTechniques()[0], "MyScheme");
    auto renderState = shaderGen.getRenderState("MyScheme");
    renderState->setLightCountAutoUpdate(false);

    auto templateSRS = shaderGen.createSubRenderState(SRS_TRANSFORM);
    renderState->addTemplateSubRenderState(templateSRS);

    shaderGen.validateMaterial("MyScheme", *mat);

    // the instance used by the generated pass must be reachable from the template
    const auto& instances = templateSRS->getAccessor()->getSubRenderStateInstanceSet();
    ASSERT_EQ(instances.size(), size_t(1));
    EXPECT_EQ((*instances.begin())->getType(), SRS_TRANSFORM);

    shaderGen.removeShaderBasedTechnique(mat->getTechniques()[0], "MyScheme");
}

TEST_F(RTShaderSystem, ClusteredLightCulling)
{
    auto mat = MaterialManager::getSingleton().create("TestMat", RGN_DEFAULT);
    auto pass = mat->getTechniques()[0]->getPasses()[0];
    pass->setLightingEnabled(true);

    using namespace RTShader;
    RenderState renderState;
    renderState.addTemplateSubRenderStates({SRS_COOK_TORRANCE_LIGHTING, SRS_CLUSTERED_LIGHT_CULLING});

    TargetRenderState targetRenderState;
    targetRenderState.setLightCount(4);
    targetRenderState.link(renderState, pass, pass);

    // the pass is not SO_PHONG, the lighting model is taken from the linked render state
    EXPECT_TRUE(targetRenderState.getSubRenderState(SRS_CLUSTERED_LIGHT_CULLING));

    // without a lighting SRS nothing consumes the froxel light list
    RenderState noLightingState;
    noLightingState.addTemplateSubRenderState(
        ShaderGenerator::getSingleton().createSubRenderState(SRS_CLUSTERED_LIGHT_CULLING));

    TargetRenderState noLighting;
    noLighting.setLightCount(4);
    noLighting.link(noLightingState, pass, pass);

    EXPECT_FALSE(noLighting.getSubRenderState(SRS_CLUSTERED_LIGHT_CULLING));
}

TEST_F(RTShaderSystem, FunctionInvocationOrder)
{
    using namespace RTShader;

    FunctionInvocation a("name", 0);
    FunctionInvocation b("name", 0);
    FunctionInvocation c("name", 0);

    a.pushOperand(ParameterFactory::createConstParam(Vector3()), Operand::OPS_IN);
    b.pushOperand(ParameterFactory::createConstParam(Vector3()), Operand::OPS_IN, Operand::OPM_XY);
    c.pushOperand(ParameterFactory::createConstParam(Vector3()), Operand::OPS_IN, Operand::OPM_XYZ);

    EXPECT_FALSE(b == a);
    EXPECT_TRUE(b < a);

    EXPECT_TRUE(c == a);
    EXPECT_FALSE(c < a);
}

TEST_F(RTShaderSystem, NormalMapTextureUnitParameters)
{
    struct ErrorCounter : ScriptCompilerListener
    {
        int count = 0;
        void handleError(ScriptCompiler*, uint32, const String&, int, const String&) override { count++; }
    } errors;
    ScriptCompilerManager::getSingleton().setListener(&errors);

    String script = "material NormalMapTest { technique { pass { texture_unit { rtshader_system {"
                    " normal_map parallax_occlusion height_scale 0.1 } } } } }";
    DataStreamPtr stream = std::make_shared<MemoryDataStream>("memory.material", &script[0], script.size());
    MaterialManager::getSingleton().parseScript(stream, RGN_DEFAULT);

    ScriptCompilerManager::getSingleton().setListener(NULL);
    EXPECT_EQ(errors.count, 0);
}

TEST_F(RTShaderSystem, SssProfileTableAssembly)
{
    using namespace RTShader;
    auto& settings = SubsurfaceScatteringSettings::getSingleton();
    settings.clear();

    SubsurfaceScatteringProfile skin;
    skin.materialName = "SssSkin";
    skin.scatteringRadius = Vector3(0.8f, 0.35f, 0.2f);
    skin.thicknessSource = SssThicknessSource::Uniform;
    skin.transmissionWeight = 0.7f;
    skin.thickness = 1.5f;
    settings.setProfile(skin);

    SubsurfaceScatteringProfile wax = skin;
    wax.materialName = "SssWax";
    wax.thicknessSource = SssThicknessSource::Texture;
    wax.thicknessTexture = "wax_thickness.png";
    settings.setProfile(wax);

    EXPECT_EQ(settings.getProfileCount(), 2);
    EXPECT_FALSE(settings.isAssembled());

    settings.assemble();
    EXPECT_TRUE(settings.isAssembled());
    auto revision = settings.getRevision();
    auto fingerprint = settings.getFingerprint();

    // the assembled snapshot resolves the table rows
    auto assembled = settings.getAssembledProfile("SssSkin");
    ASSERT_TRUE(assembled);
    EXPECT_EQ(assembled->transmissionWeight, 0.7f);
    EXPECT_EQ(assembled->scatteringRadius, Vector3(0.8f, 0.35f, 0.2f));
    EXPECT_EQ(assembled->thicknessSource, SssThicknessSource::Uniform);
    EXPECT_EQ(settings.getAssembledProfile("SssUnknown"), nullptr);

    // reproducible: the same table contents assembled in a different insertion
    // order produce the identical fingerprint and therefore identical GPU constants
    settings.clear();
    settings.setProfile(wax);
    settings.setProfile(skin);
    settings.assemble();
    EXPECT_EQ(settings.getFingerprint(), fingerprint);
    EXPECT_EQ(settings.getRevision(), revision + 1);

    // mutation invalidates the assembly and changes the fingerprint
    skin.transmissionWeight = 0.9f;
    settings.setProfile(skin);
    EXPECT_FALSE(settings.isAssembled());
    settings.assemble();
    EXPECT_NE(settings.getFingerprint(), fingerprint);

    settings.clear();
}

TEST_F(RTShaderSystem, SssMissingThicknessBufferFallsBack)
{
    using namespace RTShader;
    auto& settings = SubsurfaceScatteringSettings::getSingleton();
    settings.clear();

    // thickness buffer missing: a texture source without a texture degrades to
    // the uniform thickness fallback during assembly
    SubsurfaceScatteringProfile profile;
    profile.materialName = "SssNoThicknessTex";
    profile.thicknessSource = SssThicknessSource::Texture;
    profile.thicknessTexture = "";
    profile.thickness = 2.0f;
    profile.transmissionWeight = 1.0f;
    settings.setProfile(profile);
    settings.assemble();

    auto assembled = settings.getAssembledProfile("SssNoThicknessTex");
    ASSERT_TRUE(assembled);
    EXPECT_EQ(assembled->thicknessSource, SssThicknessSource::Uniform);
    EXPECT_EQ(assembled->thickness, 2.0f);
    settings.clear();

    // same at the sub render state level: no texture unit is created without a map
    DefaultTextureManager texMgr; // stands in for the render-system provided TextureManager
    auto mat = MaterialManager::getSingleton().create("SssMissingTexMat", RGN_DEFAULT);
    auto pass = mat->getTechniques()[0]->getPasses()[0];

    RenderState templateRS;
    templateRS.addTemplateSubRenderStates({"FFP_Transform", "FFP_Colour"});
    auto srs = ShaderGenerator::getSingleton().createSubRenderState(SRS_SUBSURFACE_SCATTERING);
    EXPECT_TRUE(srs->setParameter("thickness_source", "texture"));
    templateRS.addTemplateSubRenderState(srs);

    TargetRenderState targetRenderState;
    targetRenderState.link(templateRS, pass, pass);
    auto inst = static_cast<SubsurfaceScattering*>(targetRenderState.getSubRenderState(SRS_SUBSURFACE_SCATTERING));
    ASSERT_TRUE(inst);
    EXPECT_EQ(inst->getThicknessSource(), SssThicknessSource::Uniform);
    EXPECT_EQ(pass->getNumTextureUnitStates(), 0);

    // a valid thickness map keeps the texture source and adds exactly one texture unit
    EXPECT_TRUE(srs->setParameter("thickness_map", "thickness.png"));
    TargetRenderState targetRenderState2;
    targetRenderState2.link(templateRS, pass, pass);
    auto inst2 = static_cast<SubsurfaceScattering*>(targetRenderState2.getSubRenderState(SRS_SUBSURFACE_SCATTERING));
    ASSERT_TRUE(inst2);
    EXPECT_EQ(inst2->getThicknessSource(), SssThicknessSource::Texture);
    EXPECT_EQ(inst2->getThicknessMapName(), "thickness.png");
    EXPECT_EQ(pass->getNumTextureUnitStates(), 1);

    // the thickness buffer is sampled in screen space with the fragment position
    targetRenderState2.acquirePrograms(pass);
    const auto& fs = pass->getFragmentProgram()->getSource();
    EXPECT_NE(fs.find("sssThicknessMap"), String::npos);
    EXPECT_NE(fs.find("gl_FragCoord"), String::npos);
}

TEST_F(RTShaderSystem, SssTransmissionEdgeCases)
{
    using Settings = RTShader::SubsurfaceScatteringSettings;

    // thickness 0: no transmission at all
    EXPECT_EQ(Settings::computeThicknessResponse(0.0f, Vector3(1, 1, 1)), Vector3::ZERO);
    EXPECT_EQ(Settings::computeThicknessResponse(-1.0f, Vector3(1, 1, 1)), Vector3::ZERO);

    // thicker material scatters more, saturating below 1
    auto thin = Settings::computeThicknessResponse(0.1f, Vector3(1, 1, 1));
    auto thick = Settings::computeThicknessResponse(2.0f, Vector3(1, 1, 1));
    EXPECT_GT(thick.x, thin.x);
    EXPECT_LT(thick.x, 1.0f);

    // larger scattering radius lets more light through
    EXPECT_GT(Settings::computeThicknessResponse(1.0f, Vector3(4, 4, 4)).x,
              Settings::computeThicknessResponse(1.0f, Vector3(0.5f, 0.5f, 0.5f)).x);

    // backlight direction: light behind the surface transmits, front light does not
    Vector3 normal(0, 0, 1), toView(0, 0, 1);
    float back = Settings::computeTransmissionTerm(normal, Vector3(0, 0, -1), toView, 0.5f, 4.0f, 1.0f);
    float front = Settings::computeTransmissionTerm(normal, Vector3(0, 0, 1), toView, 0.5f, 4.0f, 1.0f);
    EXPECT_GT(back, 0.9f);
    EXPECT_EQ(front, 0.0f);

    // multiple lights: contributions accumulate
    float second = Settings::computeTransmissionTerm(normal, Vector3(0.3f, 0, -1).normalisedCopy(), toView, 0.5f, 4.0f, 1.0f);
    EXPECT_GT(back + second, back);
}

TEST_F(RTShaderSystem, SssPerformanceBudget)
{
    using Settings = RTShader::SubsurfaceScatteringSettings;

    // 1080p with 8 lights on a 1 TFLOP GPU must stay well within the 3 ms budget
    const uint32 pixels1080p = 1920 * 1080;
    EXPECT_LT(Settings::estimateFrameCostMs(pixels1080p, 8, 1.0e12), Settings::FRAME_BUDGET_MS);
    // a low-end 100 GFLOP GPU with 2 lights still fits the budget
    EXPECT_LT(Settings::estimateFrameCostMs(pixels1080p, 2, 1.0e11), Settings::FRAME_BUDGET_MS);
}

TEST_F(RTShaderSystem, SubsurfaceScattering)
{
    using namespace RTShader;
    auto& shaderGen = ShaderGenerator::getSingleton();

    auto& settings = SubsurfaceScatteringSettings::getSingleton();
    settings.clear();

    // the table row for the material, assembled before shading
    auto mat = MaterialManager::getSingleton().create("TestSSSMat", RGN_DEFAULT);
    SubsurfaceScatteringProfile profile;
    profile.materialName = "TestSSSMat";
    profile.scatteringRadius = Vector3(0.8f, 0.35f, 0.2f);
    profile.transmissionWeight = 0.75f;
    profile.thickness = 1.5f;
    settings.setProfile(profile);
    settings.assemble();

    // generate the shader based technique with the SSS sub render state
    shaderGen.createShaderBasedTechnique(mat->getTechniques()[0], "MyScheme");
    shaderGen.getRenderState("MyScheme")->setLightCountAutoUpdate(false);
    auto renderState = shaderGen.getRenderState("MyScheme", *mat);
    renderState->setLightCountAutoUpdate(false);
    renderState->setLightCount(2);
    renderState->addTemplateSubRenderState(shaderGen.createSubRenderState(SRS_SUBSURFACE_SCATTERING));
    shaderGen.validateMaterial("MyScheme", *mat);

    ASSERT_EQ(mat->getTechniques().size(), 2);
    auto genPass = mat->getTechniques()[1]->getPasses()[0];
    EXPECT_TRUE(genPass->hasGpuProgram(GPT_VERTEX_PROGRAM));
    EXPECT_TRUE(genPass->hasGpuProgram(GPT_FRAGMENT_PROGRAM));

    // performance: purely analytic, single pass, no extra texture units or passes
    EXPECT_EQ(mat->getTechniques()[1]->getPasses().size(), 1);
    EXPECT_EQ(genPass->getNumTextureUnitStates(), 0);

    // the generated fragment shader evaluates all lights in one pass
    const auto& fs = genPass->getFragmentProgram()->getSource();
    EXPECT_NE(fs.find("SGXLib_SubsurfaceScattering"), String::npos);
    EXPECT_NE(fs.find("SGX_SubsurfaceScattering"), String::npos);
    EXPECT_NE(fs.find("sssTransmission"), String::npos);
    // multiple lights: the light arrays are sized by the light count and passed to the
    // scattering function, so all lights are evaluated in the same single pass
    EXPECT_NE(fs.find("light_diffuse_colour_power_scaled_array[2]"), String::npos);
    EXPECT_NE(fs.find("SGX_SubsurfaceScattering(light_position_view_space_array"), String::npos);

    // serializer round-trip
    MaterialSerializer ser;
    ser.addListener(shaderGen.getMaterialSerializerListener());
    ser.queueForExport(mat);
    EXPECT_NE(ser.getQueuedAsString().find("subsurface_scattering"), String::npos);

    // the assembled table row is applied to the sub render state before shading
    auto mat2 = MaterialManager::getSingleton().create("TestSSSMat2", RGN_DEFAULT);
    auto pass2 = mat2->getTechniques()[0]->getPasses()[0];
    auto profile2 = profile;
    profile2.materialName = "TestSSSMat2";
    settings.setProfile(profile2);
    settings.assemble();

    TargetRenderState targetRenderState;
    targetRenderState.setLightCountAutoUpdate(false);
    targetRenderState.setLightCount(2);
    targetRenderState.link({"FFP_Transform", "FFP_Colour", "SubsurfaceScattering"}, pass2, pass2);

    auto srs = static_cast<SubsurfaceScattering*>(targetRenderState.getSubRenderState(SRS_SUBSURFACE_SCATTERING));
    ASSERT_TRUE(srs);
    EXPECT_EQ(srs->getTransmissionWeight(), 0.75f);
    EXPECT_EQ(srs->getScatteringRadius(), Vector3(0.8f, 0.35f, 0.2f));
    EXPECT_EQ(srs->getThicknessSource(), SssThicknessSource::Uniform);

    settings.clear();
}

TEST_F(RTShaderSystem, SssScriptParsing)
{
    struct ErrorCounter : ScriptCompilerListener
    {
        int count = 0;
        void handleError(ScriptCompiler*, uint32, const String&, int, const String&) override { count++; }
    } errors;
    ScriptCompilerManager::getSingleton().setListener(&errors);

    String script = "material SssScriptMat { technique { pass { rtshader_system {"
                    " subsurface_scattering transmission_weight 0.8 scattering_radius 0.8 0.35 0.2"
                    " thickness_source uniform thickness 1.5 distortion 0.5 power 4.0 scale 1.0 ambient 0.0"
                    " } } } }";
    DataStreamPtr stream = std::make_shared<MemoryDataStream>("memory.material", &script[0], script.size());
    MaterialManager::getSingleton().parseScript(stream, RGN_DEFAULT);

    ScriptCompilerManager::getSingleton().setListener(NULL);
    EXPECT_EQ(errors.count, 0);

    auto mat = MaterialManager::getSingleton().getByName("SssScriptMat");
    ASSERT_TRUE(mat);
    auto& shaderGen = RTShader::ShaderGenerator::getSingleton();
    ASSERT_TRUE(shaderGen.hasShaderBasedTechnique(*mat, mat->getTechniques()[0]->getSchemeName(), MSN_SHADERGEN));
    auto renderState = shaderGen.getRenderState(MSN_SHADERGEN, *mat);
    ASSERT_TRUE(renderState);
    auto srs = static_cast<RTShader::SubsurfaceScattering*>(
        renderState->getSubRenderState(RTShader::SRS_SUBSURFACE_SCATTERING));
    ASSERT_TRUE(srs);
    EXPECT_EQ(srs->getTransmissionWeight(), 0.8f);
    EXPECT_EQ(srs->getScatteringRadius(), Vector3(0.8f, 0.35f, 0.2f));
    EXPECT_EQ(srs->getThicknessSource(), RTShader::SssThicknessSource::Uniform);
    EXPECT_EQ(srs->getThickness(), 1.5f);
}
