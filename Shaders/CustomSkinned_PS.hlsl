//--------------------------------------------------------------------------------------
// CustomSkinned_PS.hlsl
// Pixel Shader for Skinned Models with Lighting, Fog, and Shadow Mapping
//--------------------------------------------------------------------------------------

#include "CustomSkinned_Common.hlsli"

Texture2D DiffuseMap : register(t0);
Texture2D NormalMap : register(t1);
Texture2D SpecularMap : register(t2);
Texture2D ShadowMap : register(t4);
SamplerState LinearSampler : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

// ==============================================================================
// SCREEN-SPACE COTANGENT FRAME NORMAL MAPPING (No Vertex Tangents Required)
// ==============================================================================
float3 PerturbNormalCotangent(float3 N, float3 worldPos, float2 uv, float3 sampledNormal)
{
    float3 dp1 = ddx(worldPos);
    float3 dp2 = ddy(worldPos);
    float2 duv1 = ddx(uv);
    float2 duv2 = ddy(uv);

    float3 dp2perp = cross(dp2, N);
    float3 dp1perp = cross(N, dp1);
    float3 T = dp2perp * duv1.x + dp1perp * duv2.x;
    float3 B = dp2perp * duv1.y + dp1perp * duv2.y;

    float3 result = N;
    float maxLenSq = max(dot(T, T), dot(B, B));
    if (maxLenSq > 1e-8f)
    {
        float invMax = rsqrt(maxLenSq);
        T *= invMax;
        B *= invMax;

        float2 nXY = sampledNormal.xy * 2.0f - 1.0f;
        float nZ = sqrt(saturate(1.0f - dot(nXY, nXY)));
        result = normalize(T * nXY.x + B * nXY.y + N * nZ);
    }
    return result;
}

// ==============================================================================
// SHADOW CALCULATION (With Slope-Scaled Bias to prevent armor shadow noise)
// ==============================================================================
float CalculateShadow(float4 lightSpacePos, float3 normal, float3 lightDir)
{
    float3 projCoords = lightSpacePos.xyz / lightSpacePos.w;
    
    projCoords.x = projCoords.x * 0.5f + 0.5f;
    projCoords.y = -projCoords.y * 0.5f + 0.5f;

    float shadow = 1.0f;
    if (!(projCoords.x < 0.0f || projCoords.x > 1.0f || projCoords.y < 0.0f || projCoords.y > 1.0f || projCoords.z > 1.0f))
    {
        float currentDepth = projCoords.z;
        
        // Slope-scaled bias prevents striped/sparkling shadow acne on curved armor and cloth
        float cosTheta = saturate(dot(normal, lightDir));
        float bias = max(0.002f * (1.0f - cosTheta), 0.0005f);
        
        float shadowSum = 0.0f;
        float2 texelSize = 1.0f / 2048.0f;
        
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            [unroll]
            for (int y = -1; y <= 1; ++y)
            {
                float2 uv = projCoords.xy + float2(x, y) * texelSize;
                shadowSum += ShadowMap.SampleCmpLevelZero(ShadowSampler, uv, currentDepth - bias).r;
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
    return shadow;
}

// ==============================================================================
// PIXEL SHADER
// ==============================================================================
float4 main(VSOutput input) : SV_TARGET
{
    float4 baseColor = DiffuseMap.Sample(LinearSampler, input.TexCoord);
    
    // Ghost Form Transparency & Ethereal Rim Glow
    [branch]
    if (IsGhost != 0)
    {
        if (baseColor.a < 0.05f || dot(baseColor.rgb, baseColor.rgb) < 0.001f)
        {
            baseColor = float4(1.0f, 1.0f, 1.0f, 1.0f);
        }

        float3 norm = normalize(input.Normal);
        float3 viewDir = normalize(CameraPos - input.WorldPos);

norm = (dot(norm, viewDir) < 0.0f) ? -norm : norm;

        float NdotV = saturate(dot(norm, viewDir));
        float rim = pow(1.0f - NdotV, max(GhostRimPower, 0.1f));

        float3 lightVector = LightPos - input.WorldPos;
        float3 L = (LightType == 0) ? normalize(-LightDir) : normalize(lightVector);
        float diff = max(dot(norm, L), 0.0f);

        float3 spectralColor = GhostColor.rgb;
        float baseAlpha = saturate(GhostColor.a * baseColor.a);
        float finalAlpha = saturate(baseAlpha + rim * GhostRimIntensity * 0.45f);

        float pulse = 0.92f + 0.08f * sin(GhostTime * 3.0f);
        finalAlpha = saturate(finalAlpha * pulse);

        float3 ghostRgb = lerp(baseColor.rgb, spectralColor, 0.65f);
        float3 finalColor = ghostRgb * (LightColor.rgb * diff * LightIntensity * 0.5f + 0.4f) + spectralColor * (rim * GhostRimIntensity);

        float dist = length(input.WorldPos - CameraPos);
        float fogFactor = saturate((dist - FogStart) / (FogEnd - FogStart));
        finalColor = lerp(finalColor, FogColor.rgb, fogFactor);

        return float4(finalColor, finalAlpha);
    }

    // Clean Alpha Cutout for tattered cape / chainmail holes
    // Discards transparent pixels so they don't write garbage to the Depth Buffer
    clip(baseColor.a - 0.35f);

    float3 norm = normalize(input.Normal);
    float3 viewDir = normalize(CameraPos - input.WorldPos);

    // Flip normal for back-faces since SkinnedModelComponent uses CullNone.
    // Without this, the inside of the cape/armor has inverted normals and flickers black/lit
    norm = (dot(norm, viewDir) < 0.0f) ? -norm : norm;
    norm = PerturbNormalCotangent(norm, input.WorldPos, input.TexCoord, NormalMap.Sample(LinearSampler, input.TexCoord).xyz);

    float4 specTex = SpecularMap.Sample(LinearSampler, input.TexCoord);
    float specStrength = dot(specTex.rgb, float3(0.3333f, 0.3333f, 0.3333f));
    float gloss = (specTex.a < 0.99f) ? saturate(specTex.a) : saturate(0.25f + specStrength * 0.6f);
    float specPower = lerp(12.0f, 96.0f, gloss);
    float specScale = lerp(0.06f, 0.95f, specStrength);
    float metalFactor = saturate((specStrength - 0.55f) * 2.2f);
    float3 specColor = lerp(float3(1.0f, 1.0f, 1.0f), max(baseColor.rgb, float3(0.25f, 0.25f, 0.25f)), metalFactor * 0.65f);
    
    float3 lightVector = LightPos - input.WorldPos;
    float distanceToLight = length(lightVector);
    float3 L = (LightType == 0) ? normalize(-LightDir) : normalize(lightVector);

    float diff = max(dot(norm, L), 0.0f);
    
    float attenuation = 1.0f;
    if (LightType == 1 || LightType == 2)
    {
        attenuation = 1.0f - saturate(distanceToLight / LightRange);
        attenuation *= attenuation;
    }

    if (LightType == 2)
    {
        float theta = dot(L, normalize(-LightDir));
        float cosHalfAngle = cos(LightSpotAngle * 0.5f);
        attenuation *= smoothstep(cosHalfAngle, cosHalfAngle + 0.05f, theta);
    }
    float shadowFactor = 1.0f;
    [branch]
    if (attenuation > 0.0f && LightType == 0)
    {
        shadowFactor = CalculateShadow(input.LightSpacePos, norm, L);
    }

    float3 halfVec = normalize(L + viewDir);
    float3 spec = specColor * (pow(max(dot(norm, halfVec), 0.0f), specPower) * specScale * shadowFactor * attenuation);
    float rim = pow(1.0f - saturate(dot(norm, viewDir)), 4.0f) * 0.12f;

    // Order-1 Spherical Harmonics (L1 SH2) Indirect Lighting Probe
    float3 shIrradiance = EvaluateSH2Irradiance(norm);
    float3 ambient = baseColor.rgb * shIrradiance;

    float3 finalColor = baseColor.rgb * LightColor.rgb * diff * LightIntensity * attenuation * shadowFactor;
    finalColor += LightColor.rgb * spec * LightIntensity + baseColor.rgb * rim + ambient;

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
            float3 ptSpec = specColor * (pow(max(dot(norm, ptHalf), 0.0f), specPower) * specScale);

            float3 ptColor = PointLights[ptIdx].ColorAndIntensity.rgb;
            float ptIntensity = PointLights[ptIdx].ColorAndIntensity.a;

            finalColor += (baseColor.rgb * ptDiff + ptSpec) * ptColor * ptIntensity * ptAtten;
        }
    }

    float dist = length(input.WorldPos - CameraPos);
    float fogFactor = saturate((dist - FogStart) / (FogEnd - FogStart));
    finalColor = lerp(finalColor, FogColor.rgb, fogFactor);

    // Damage hit flash (strength in HitFlashColor.a fades out from C++)
    finalColor = lerp(finalColor, HitFlashColor.rgb, saturate(HitFlashColor.a));

    return float4(finalColor, 1.0f);
}

float4 PSMain(VSOutput input) : SV_TARGET
{
    return main(input);
}