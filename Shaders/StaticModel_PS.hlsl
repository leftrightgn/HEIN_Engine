//--------------------------------------------------------------------------------------
// StaticModel_PS.hlsl
// Pixel Shader for Static Models with Lighting, Fog, and PCF Shadow Mapping
//--------------------------------------------------------------------------------------

#include "StaticModel_Common.hlsli"

// ==============================================================================
// TEXTURES & SAMPLERS
// ==============================================================================
Texture2D DiffuseMap : register(t0);                 // The model's diffuse texture
Texture2D ShadowMap  : register(t4);                 // The generated shadow map
SamplerState LinearSampler : register(s0);
SamplerComparisonState ShadowSampler : register(s1); // Sampler for hardware PCF comparison

// ==============================================================================
// SHADOW CALCULATION
// ==============================================================================
float CalculateShadow(float4 lightSpacePos)
{
    // Perspective Divide (Clip Space to NDC)
    float3 projCoords = lightSpacePos.xyz / lightSpacePos.w;
    
    // Convert NDC [-1, 1] to Texture UV [0, 1]
    projCoords.x = projCoords.x * 0.5f + 0.5f;
    projCoords.y = -projCoords.y * 0.5f + 0.5f;

    float shadow = 1.0f;
    // Ignore shadow if outside map bounds
    if (!(projCoords.x < 0.0f || projCoords.x > 1.0f || projCoords.y < 0.0f || projCoords.y > 1.0f))
    {
        float currentDepth = projCoords.z;
        float shadowSum = 0.0f;
        float bias = 0.0005f; // Shadow bias to prevent shadow acne
        
        // 3x3 Hardware PCF Filtering using SampleCmpLevelZero
        float2 texelSize = 1.0f / 2048.0f;
        
        for (int x = -1; x <= 1; ++x)
        {
            for (int y = -1; y <= 1; ++y)
            {
                float2 uv = projCoords.xy + float2(x, y) * texelSize;
                float pcfResult = ShadowMap.SampleCmpLevelZero(ShadowSampler, uv, currentDepth - bias).r;
                shadowSum += pcfResult;
            }
        }
        float sampledShadow = shadowSum / 9.0f;
        float edgeDistX = min(projCoords.x, 1.0f - projCoords.x);
        float edgeDistY = min(projCoords.y, 1.0f - projCoords.y);
        float edgeDistZ = min(projCoords.z, 1.0f - projCoords.z);
        float minEdge = min(min(edgeDistX, edgeDistY), edgeDistZ);
        float fadeMarginUV = 0.10f;
        float edgeFactor = saturate(minEdge / fadeMarginUV);
        shadow = lerp(1.0f, sampledShadow, edgeFactor);
    }
    
    return shadow; // Returns 0.0 for shadow, 1.0 for light
}

// ==============================================================================
// PIXEL SHADER
// ==============================================================================
[earlydepthstencil]
float4 main(VSOutput input) : SV_TARGET
{
    float4 baseColor = DiffuseMap.Sample(LinearSampler, input.TexCoord);
    
    // Ghost Form Transparency & Ethereal Rim Glow
    [branch]
    if (IsGhost != 0)
    {
        // Fallback color if model has missing or black texture
        if (baseColor.a < 0.05f || dot(baseColor.rgb, baseColor.rgb) < 0.001f)
        {
            baseColor = float4(1.0f, 1.0f, 1.0f, 1.0f);
        }

        float3 norm = normalize(input.Normal);
        float3 viewDir = normalize(CameraPos - input.WorldPos);

norm = (dot(norm, viewDir) < 0.0f) ? -norm : norm;
        // Fresnel Rim calculation (edges glow, center is see-through)
        float NdotV = saturate(dot(norm, viewDir));
        float rim = pow(1.0f - NdotV, max(GhostRimPower, 0.1f));

        // Diffuse factor for subtle lighting depth
        float3 lightVector = LightPos - input.WorldPos;
        float3 L = (LightType == 0) ? normalize(-LightDir) : normalize(lightVector);
        float diff = max(dot(norm, L), 0.0f);

        // Spectral Ghost Color & Alpha
        float3 spectralColor = GhostColor.rgb;
        float baseAlpha = saturate(GhostColor.a * baseColor.a);
        float finalAlpha = saturate(baseAlpha + rim * GhostRimIntensity * 0.45f);

        // Gentle spiritual breathing pulsation
        float pulse = 0.92f + 0.08f * sin(GhostTime * 3.0f);
        finalAlpha = saturate(finalAlpha * pulse);

        // Tint texture and add glowing spectral rim outline
        float3 ghostRgb = lerp(baseColor.rgb, spectralColor, 0.65f);
        float3 finalColor = ghostRgb * (LightColor.rgb * diff * LightIntensity * 0.5f + 0.4f) + spectralColor * (rim * GhostRimIntensity);

        // Distance Fog
        float dist = length(input.WorldPos - CameraPos);
        float fogFactor = saturate((dist - FogStart) / (FogEnd - FogStart));
        finalColor = lerp(finalColor, FogColor.rgb, fogFactor);

        return float4(finalColor, finalAlpha);
    }

    // Alpha Clipping
    clip(baseColor.a - 0.05f);

    float3 norm = normalize(input.Normal);
    float3 lightVector = LightPos - input.WorldPos;
    float distanceToLight = length(lightVector);
    
    // Determine Light Direction (L)
    float3 L = (LightType == 0) ? normalize(-LightDir) : normalize(lightVector);

    // Diffuse Calculation
    float diff = max(dot(norm, L), 0.0f);
    
    // Attenuation (Point / Spot)
    float attenuation = 1.0f;
    if (LightType == 1 || LightType == 2)
    {
        attenuation = 1.0f - saturate(distanceToLight / LightRange);
        attenuation *= attenuation; // Quadratic falloff
    }

    // Spot Light Cone
    if (LightType == 2)
    {
        float theta = dot(L, normalize(-LightDir));
        float cosHalfAngle = cos(LightSpotAngle * 0.5f);
        attenuation *= smoothstep(cosHalfAngle, cosHalfAngle + 0.05f, theta);
    }

    // Shadow Mapping (Only calculate shadows for directional light if lit)
    float shadowFactor = 1.0f;
    [branch]
    if (attenuation > 0.0f && LightType == 0)
    {
        shadowFactor = CalculateShadow(input.LightSpacePos);
    }

    // View direction and Blinn-Phong specular highlight
    float3 viewDir = normalize(CameraPos - input.WorldPos);
    float3 halfVec = normalize(L + viewDir);
    float spec = pow(max(dot(norm, halfVec), 0.0f), 28.0f) * 0.28f * shadowFactor * attenuation;

    // Order-1 Spherical Harmonics (L1 SH2) Indirect Lighting Probe
    float3 shIrradiance = EvaluateSH2Irradiance(norm);
    float3 ambient = baseColor.rgb * shIrradiance;

    // Final Color Combination
    float3 finalColor = baseColor.rgb * LightColor.rgb * diff * LightIntensity * attenuation * shadowFactor;
    finalColor += LightColor.rgb * spec * LightIntensity + ambient;

    // Accumulate active Forward Point Lights (e.g. glowing LightOrb, lanterns, torches)
    [branch]
    if (PointLightCount > 0)
    {
        [unroll]
        for (int ptIdx = 0; ptIdx < 8; ++ptIdx)
        {
            if (ptIdx >= PointLightCount) break;

            float3 toPtLight = PointLights[ptIdx].Position - input.WorldPos;
            float ptDistSq = dot(toPtLight, toPtLight);
            float ptRange = PointLights[ptIdx].Range;
            float ptRangeSq = ptRange * ptRange;

            // Immediate early rejection: skips square root, specular pow, and vector math for distant meshes
            if (ptDistSq >= ptRangeSq || ptRangeSq <= 0.0001f) continue;

            float ptDist = sqrt(ptDistSq);
            float ptAtten = 1.0f - (ptDist / ptRange);
            ptAtten *= ptAtten;

            float3 ptL = toPtLight / max(ptDist, 0.0001f);
            float ptDiff = max(dot(norm, ptL), 0.0f);
            float3 ptHalf = normalize(ptL + viewDir);
            float ptSpec = pow(max(dot(norm, ptHalf), 0.0f), 28.0f) * 0.28f;

            float3 ptColor = PointLights[ptIdx].ColorAndIntensity.rgb;
            float ptIntensity = PointLights[ptIdx].ColorAndIntensity.a;

            finalColor += (baseColor.rgb * ptDiff + ptSpec) * ptColor * ptIntensity * ptAtten;
        }
    }

    // FOG CALCULATION (Distance-based linear fog)
    float dist = length(input.WorldPos - CameraPos);
    float fogFactor = saturate((dist - FogStart) / (FogEnd - FogStart));
    finalColor = lerp(finalColor, FogColor.rgb, fogFactor);

    return float4(finalColor, baseColor.a);
}

// Backwards-compatible alias for entry point PSMain
float4 PSMain(VSOutput input) : SV_TARGET
{
    return main(input);
}
