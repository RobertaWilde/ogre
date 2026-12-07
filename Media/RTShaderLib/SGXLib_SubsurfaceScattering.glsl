// This file is part of the OGRE project.
// It is subject to the license terms in the LICENSE file found in the top-level directory
// of this distribution and at https://www.ogre3d.org/licensing.
// SPDX-License-Identifier: MIT

//-----------------------------------------------------------------------------
// Program Name: SGXLib_SubsurfaceScattering
// Program Desc: Thickness based subsurface scattering approximation.
// Program Type: Pixel shader
// Language: GLSL
// Notes: Mirrors Ogre::RTShader::SubsurfaceScatteringSettings on the CPU.
//   Purely additive per-pixel math in the forward pass: no extra render passes,
//   no blur. Cost per pixel is O(LIGHT_COUNT) ALU plus one optional texture fetch.
//   Self-contained on purpose: this lib is meant to be combined with the lighting
//   libs, so it must not include RTSLib_Lighting.glsl (no include guards there).
//-----------------------------------------------------------------------------

//-----------------------------------------------------------------------------
// classical attenuation formula, mirrors getDistanceAttenuation in RTSLib_Lighting.glsl
float SGX_SSS_DistanceAttenuation(in vec4 params, in float dist)
{
    float atten = 1.0 / (params.y + params.z * dist + params.w * dist * dist);
    float factor = dist / params.x; // distance / range
    float factor4 = factor * factor * factor * factor;
    return atten * saturate(1.0 - factor4 * factor4);
}

//-----------------------------------------------------------------------------
// spot falloff, mirrors getAngleAttenuation in RTSLib_Lighting.glsl
float SGX_SSS_AngleAttenuation(in vec3 params, in vec3 lightDir, in vec3 toLight)
{
    float rho = dot(-lightDir, toLight);
    float spotE = saturate((rho - params.y) / (params.x - params.y));
    return pow(spotE, params.z);
}

//-----------------------------------------------------------------------------
// thickness response: 1 - exp(-thickness * radius) per channel.
// exactly 0 for thickness <= 0, so zero-thickness surfaces transmit nothing;
// a larger scattering radius lets more light through.
vec3 SGX_SSS_ThicknessResponse(in float thickness, in vec3 radius)
{
    vec3 response = vec3_splat(1.0) - exp(vec3_splat(-thickness) * radius);
    return thickness > 0.0 ? response : vec3_splat(0.0);
}

//-----------------------------------------------------------------------------
// transmission term along the light direction (back-lighting):
// strongest when the light is behind the surface (toLight ~= -toView), 0 for front lighting.
float SGX_SSS_TransmissionTerm(in vec3 normal, in vec3 toLight, in vec3 toView,
                               in float distortion, in float power, in float scale)
{
    vec3 halfVec = normalize(toLight + normal * distortion);
    float vDotH = saturate(dot(toView, -halfVec));
    return pow(vDotH, power) * scale;
}

//-----------------------------------------------------------------------------
void SGX_SubsurfaceScattering(
#ifdef SSS_THICKNESS_MAP
    in sampler2D thicknessMap,
    in vec2 fragCoord,
    in vec4 viewportSize,
#endif
#if LIGHT_COUNT > 0
    in vec4 lightPos[LIGHT_COUNT],
    in vec4 lightDiffuse[LIGHT_COUNT],
    in vec4 lightAtten[LIGHT_COUNT],
    in vec4 lightDir[LIGHT_COUNT],
    in vec4 spotParams[LIGHT_COUNT],
#endif
    in vec3 vNormal,
    in vec3 vViewPos,
    in vec4 sssShape,        // x: distortion, y: power, z: scale, w: ambient
    in vec4 sssTransmission, // x: transmission weight, y: uniform thickness, z: use thickness map
    in vec3 sssRadius,       // per-channel scattering radius
    inout vec3 vOutDiffuse)
{
    float weight = sssTransmission.x;
    float thickness = sssTransmission.y;
#ifdef SSS_THICKNESS_MAP
    // screen-space thickness; the uniform thickness is used when no buffer is bound
    if (sssTransmission.z > 0.5)
        thickness = texture2D(thicknessMap, fragCoord / viewportSize.xy).r;
#endif

    // zero thickness or zero weight: no scattering at all
    if (weight <= 0.0 || thickness <= 0.0)
        return;

    vec3 N = normalize(vNormal);
    vec3 V = -normalize(vViewPos);
    vec3 response = SGX_SSS_ThicknessResponse(thickness, sssRadius);

    vec3 accum = vec3_splat(sssShape.w); // light-independent transmission
#if LIGHT_COUNT > 0
    // contributions of multiple lights accumulate
    for (int n = 0; n < LIGHT_COUNT; ++n)
    {
        vec3 L = lightPos[n].xyz;
        float atten = 1.0;
        if (lightPos[n].w != 0.0)
        {
            vec3 toLight = L - vViewPos;
            float dist = length(toLight);
            if (dist > lightAtten[n].x)
                continue;
            L = toLight / dist;
            atten = SGX_SSS_DistanceAttenuation(lightAtten[n], dist);
        }
        else
        {
            L = normalize(L);
        }

        if (spotParams[n].w != 0.0)
            atten *= SGX_SSS_AngleAttenuation(spotParams[n].xyz, lightDir[n].xyz, L);

        accum += lightDiffuse[n].rgb *
                 (SGX_SSS_TransmissionTerm(N, L, V, sssShape.x, sssShape.y, sssShape.z) * atten);
    }
#endif

    vOutDiffuse += weight * response * accum;
}
