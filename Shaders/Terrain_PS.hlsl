#include "Terrain_Common.hlsli"

Texture2D shaderTexture : register(t0);
Texture2D normalTexture : register(t1);
Texture2D alphaTexture  : register(t2);
Texture2D texture2      : register(t3);
Texture2D shadowMap     : register(t4);
SamplerState SampleType : register(s0);
SamplerComparisonState ShadowSampler : register(s1);

[earlydepthstencil]
float4 main(PixelInputType input) : SV_Target
{
    float4 textureColor;
    float4 bumpMap;
    float3 bumpNormal;
    float3 lightDir;
    float  lightIntensity;
    float4 color;
    
    if (hasTexture > 0.5f)
    {
        // Sample Base Texture (Grass) using TILED UVs
        textureColor = shaderTexture.Sample(SampleType, input.tex * textureTiling);
        
        // TEXTURE SPLATTING
        if (hasAlphaMap > 0.5f && hasTexture2 > 0.5f)
        {
            float4 alphaMap = alphaTexture.Sample(SampleType, input.tex);
            float4 tex2Color = texture2.Sample(SampleType, input.tex * textureTiling);
            textureColor = lerp(textureColor, tex2Color, alphaMap.r);
        }
    }
    else
    {
        textureColor = float4(1.0f, 1.0f, 1.0f, 1.0f); // Default white texture
    }
    
    if (hasNormalMap > 0.5f)
    {
        bumpMap = normalTexture.Sample(SampleType, input.tex * textureTiling);
        bumpMap = (bumpMap * 2.0f) - 1.0f;
        
        float3 perfectTangent = normalize(input.tangent - dot(input.tangent, input.normal) * input.normal);
        float3 perfectBinormal = cross(input.normal, perfectTangent);
        
        bumpNormal = (bumpMap.x * perfectTangent) + (bumpMap.y * perfectBinormal) + (bumpMap.z * input.normal);
        bumpNormal = normalize(bumpNormal);
    }
    else
    {
        bumpNormal = normalize(input.normal); // Fallback
    }
    
    // --- SHADOW MAPPING ---
    float shadow = 1.0f; // 1.0 = fully lit, 0.5 = shadowed
    
    // Convert shadow clip space to NDC
    float3 shadowCoords = input.shadowPos.xyz / input.shadowPos.w;
    
    // Check if position is inside the orthographic projection box
    if (shadowCoords.x >= -1.0f && shadowCoords.x <= 1.0f &&
        shadowCoords.y >= -1.0f && shadowCoords.y <= 1.0f &&
        shadowCoords.z >= 0.0f && shadowCoords.z <= 1.0f)
    {
        // Convert XY from [-1, 1] to [0, 1] for Texture UVs
        float2 shadowUV;
        shadowUV.x = shadowCoords.x * 0.5f + 0.5f;
        shadowUV.y = -shadowCoords.y * 0.5f + 0.5f; // Invert Y because V is down
        
        // Slope-scaled bias prevents surface acne on sloped terrain
        float cosTheta = saturate(dot(bumpNormal, -lightDirection));
        float bias = max(0.002f * (1.0f - cosTheta), 0.0005f);

        // Hardware PCF using SampleCmpLevelZero. 
        // This is the only 100% hardware-compliant way to read a Depth Texture without driver bugs.
        // It returns 1.0f if the depth in the texture is >= shadowCoords.z - bias (lit), and 0.0f if not (shadowed).
        float shadowPercent = shadowMap.SampleCmpLevelZero(ShadowSampler, shadowUV, shadowCoords.z - bias).r;
        
        float sampledShadow = lerp(0.5f, 1.0f, shadowPercent);

        // 3D Frustum border feathering: smoothly blend out shadow towards all 6 frustum planes (X, Y, and Z near/far)
        float edgeDistX = 1.0f - abs(shadowCoords.x);
        float edgeDistY = 1.0f - abs(shadowCoords.y);
        float edgeDistZ = min(shadowCoords.z, 1.0f - shadowCoords.z);
        float minEdge = min(min(edgeDistX, edgeDistY), edgeDistZ);
        float fadeMargin = 0.20f;
        float edgeFactor = saturate(minEdge / fadeMargin);

        shadow = lerp(1.0f, sampledShadow, edgeFactor);
    }
    
   // Invert light direction.
    lightDir = -lightDirection;
    
    lightIntensity = saturate(dot(bumpNormal, lightDir)) * shadow;
    
    // Order-1 Spherical Harmonics (L1 SH2) Indirect Lighting Probe
    float3 shIrradiance = EvaluateSH2Irradiance(bumpNormal);
    color = saturate((diffuseColor * lightIntensity) + float4(shIrradiance, 1.0f));
    
    // Force the alpha channel to 1.0f so it is fully opaque
    color = color * textureColor * input.color;

    // Accumulate active Forward Point Lights on Terrain (Optimized early rejection)
    [branch]
    if (pointLightCount > 0)
    {
        [unroll]
        for (int ptIdx = 0; ptIdx < 8; ++ptIdx)
        {
            if (ptIdx >= pointLightCount) break;

            float3 toPtLight = pointLights[ptIdx].Position - input.worldPos;
            float ptDistSq = dot(toPtLight, toPtLight);
            float ptRange = pointLights[ptIdx].Range;
            float ptRangeSq = ptRange * ptRange;

            // Immediate early rejection: skips square root, normal dot, and color math for distant terrain pixels
            if (ptDistSq >= ptRangeSq || ptRangeSq <= 0.0001f) continue;

            float ptDist = sqrt(ptDistSq);
            float ptAtten = 1.0f - (ptDist / ptRange);
            ptAtten *= ptAtten;

            float3 ptL = toPtLight / max(ptDist, 0.0001f);
            float ptDiff = saturate(dot(bumpNormal, ptL));
            float3 ptColor = pointLights[ptIdx].ColorAndIntensity.rgb;
            float ptIntensity = pointLights[ptIdx].ColorAndIntensity.a;

            color.rgb += textureColor.rgb * ptColor * ptDiff * ptIntensity * ptAtten;
        }
    }
    
    // FOG CALCULATION
    float fogFactor = saturate((input.viewZ - fogStart) / (fogEnd - fogStart));
    color = lerp(color, fogColor, fogFactor);
    
    color.a = 1.0f;
    
    return color;
}
